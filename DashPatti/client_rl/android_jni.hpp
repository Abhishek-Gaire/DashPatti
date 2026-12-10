// client_rl/android_jni.hpp — #30/#26: tiny JNI bridge for Android-only
// platform features. raylib's android_main() thread is not attached to the
// JVM, so every call attaches and detaches around the JNI work.
#pragma once

#ifdef PLATFORM_ANDROID

#include <android/log.h>
#include <android/native_activity.h>
#include <android/window.h>
#include <android_native_app_glue.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unistd.h>  // chdir()
#include <vector>

// Exported by raylib's Android platform (rcore_android.c).
extern "C" struct android_app* GetAndroidApp(void);

namespace dash {
namespace android {

template <typename Fn>
bool withJni(Fn fn) {
    struct android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->vm || !app->activity->clazz)
        return false;
    JavaVM* vm = app->activity->vm;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
        attached = true;
    }
    const bool ok = fn(env, app->activity->clazz);
    if (attached) vm->DetachCurrentThread();
    return ok;
}

// NativeActivity is a Context. Callers own the returned local ref and must
// delete it; pending exceptions are cleared here so they cannot leak into the
// next JNI call on an attached thread.
inline jobject systemService(JNIEnv* env, jobject activity, const char* name) {
    jclass cls = env->GetObjectClass(activity);
    jmethodID get = env->GetMethodID(cls, "getSystemService",
                                     "(Ljava/lang/String;)Ljava/lang/Object;");
    env->DeleteLocalRef(cls);
    if (!get) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return nullptr;
    }
    jstring jname = env->NewStringUTF(name);
    jobject service = env->CallObjectMethod(activity, get, jname);
    env->DeleteLocalRef(jname);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        if (service) env->DeleteLocalRef(service);
        return nullptr;
    }
    return service;
}

// NativeActivity is a framework class, so our own Java helpers must be loaded
// through the activity's classloader rather than FindClass() from an attached
// (system-classloader) thread. Callers own the returned local ref.
inline bool findAppClass(JNIEnv* env, jobject activity, const char* name, jclass& out) {
    jclass actCls = env->GetObjectClass(activity);
    jmethodID getLoader = env->GetMethodID(actCls, "getClassLoader",
                                           "()Ljava/lang/ClassLoader;");
    jobject loader = getLoader ? env->CallObjectMethod(activity, getLoader) : nullptr;
    env->DeleteLocalRef(actCls);
    if (!loader) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return false;
    }
    jclass loaderCls = env->FindClass("java/lang/ClassLoader");
    jmethodID load = env->GetMethodID(loaderCls, "loadClass",
                                      "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring jname = env->NewStringUTF(name);
    jobject cls = load ? env->CallObjectMethod(loader, load, jname) : nullptr;
    env->DeleteLocalRef(jname);
    if (loaderCls) env->DeleteLocalRef(loaderCls);
    env->DeleteLocalRef(loader);
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return false;
    }
    out = static_cast<jclass>(cls);
    return true;
}

// #31: foreground service lifecycle. The service class only owns the
// notification; the in-process host itself runs on a C++ worker thread.
inline bool startHostService() {
    return withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!findAppClass(env, activity, "com/dashpatti/game/HostService", cls))
            return false;
        jmethodID start = env->GetStaticMethodID(cls, "start",
                                                 "(Landroid/content/Context;)V");
        if (start) env->CallStaticVoidMethod(cls, start, activity);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
        return start != nullptr;
    });
}

inline void stopHostService() {
    withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!findAppClass(env, activity, "com/dashpatti/game/HostService", cls))
            return true;
        jmethodID stop = env->GetStaticMethodID(cls, "stop",
                                                "(Landroid/content/Context;)V");
        if (stop) env->CallStaticVoidMethod(cls, stop, activity);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    });
}

// POST_NOTIFICATIONS is dangerous (API 33+); ask when the host service is
// about to start (hosting with friends). Older levels grant it at install time.
inline void requestNotificationPermission() {
    withJni([](JNIEnv* env, jobject activity) {
        jclass version = env->FindClass("android/os/Build$VERSION");
        jfieldID sdkField = env->GetStaticFieldID(version, "SDK_INT", "I");
        const int sdk = sdkField ? env->GetStaticIntField(version, sdkField) : 0;
        if (version) env->DeleteLocalRef(version);
        if (sdk < 33) return true;
        jclass act = env->GetObjectClass(activity);
        jstring perm = env->NewStringUTF("android.permission.POST_NOTIFICATIONS");
        jmethodID check = env->GetMethodID(act, "checkSelfPermission",
                                           "(Ljava/lang/String;)I");
        const int granted = check ? env->CallIntMethod(activity, check, perm) : 0;
        if (granted != 0) {  // PackageManager.PERMISSION_GRANTED == 0
            jmethodID request = env->GetMethodID(act, "requestPermissions",
                                                 "([Ljava/lang/String;I)V");
            jclass stringCls = env->FindClass("java/lang/String");
            jobjectArray arr = env->NewObjectArray(1, stringCls, perm);
            if (request) env->CallVoidMethod(activity, request, arr, 31);
            if (stringCls) env->DeleteLocalRef(stringCls);
            if (arr) env->DeleteLocalRef(arr);
        }
        env->DeleteLocalRef(perm);
        env->DeleteLocalRef(act);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    });
}

// raylib's Android SetClipboardText() is a stub, so copy through ClipboardManager.
inline bool setClipboardText(const std::string& text) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jobject clipboard = systemService(env, activity, "clipboard");
        if (!clipboard) return false;
        jclass managerClass = env->GetObjectClass(clipboard);
        jmethodID setPrimary = env->GetMethodID(managerClass, "setPrimaryClip",
                                                "(Landroid/content/ClipData;)V");
        jclass clipClass = env->FindClass("android/content/ClipData");
        jmethodID newPlainText = clipClass ? env->GetStaticMethodID(
            clipClass, "newPlainText",
            "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;") : nullptr;
        jstring label = env->NewStringUTF("DashPatti");
        jstring value = env->NewStringUTF(text.c_str());
        jobject clip = newPlainText ? env->CallStaticObjectMethod(clipClass, newPlainText, label, value) : nullptr;
        if (clip && setPrimary) env->CallVoidMethod(clipboard, setPrimary, clip);
        const bool ok = clip && setPrimary && !env->ExceptionCheck();
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (clip) env->DeleteLocalRef(clip);
        env->DeleteLocalRef(value);
        env->DeleteLocalRef(label);
        if (clipClass) env->DeleteLocalRef(clipClass);
        env->DeleteLocalRef(managerClass);
        env->DeleteLocalRef(clipboard);
        return ok;
    });
}

// Read the primary clipboard clip as text (for the Join screen's paste button).
// Returns false when the clipboard is empty or unavailable.
inline bool getClipboardText(std::string& out) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jobject clipboard = systemService(env, activity, "clipboard");
        if (!clipboard) return false;
        jclass managerClass = env->GetObjectClass(clipboard);
        jmethodID getPrimary = env->GetMethodID(managerClass, "getPrimaryClip",
                                                "()Landroid/content/ClipData;");
        jobject clip = getPrimary ? env->CallObjectMethod(clipboard, getPrimary) : nullptr;
        bool ok = false;
        if (clip) {
            jclass clipClass = env->GetObjectClass(clip);
            jmethodID count = env->GetMethodID(clipClass, "getItemCount", "()I");
            jmethodID itemAt = env->GetMethodID(clipClass, "getItemAt",
                                                "(I)Landroid/content/ClipData$Item;");
            const int n = count ? env->CallIntMethod(clip, count) : 0;
            if (n > 0 && itemAt) {
                jobject item = env->CallObjectMethod(clip, itemAt, 0);
                if (item) {
                    jclass itemClass = env->GetObjectClass(item);
                    jmethodID coerce = env->GetMethodID(itemClass, "coerceToText",
                                                        "(Landroid/content/Context;)Ljava/lang/CharSequence;");
                    jobject seq = coerce ? env->CallObjectMethod(item, coerce, activity) : nullptr;
                    if (seq) {
                        jclass seqClass = env->GetObjectClass(seq);
                        jmethodID toString = env->GetMethodID(seqClass, "toString",
                                                             "()Ljava/lang/String;");
                        jstring text = toString ? static_cast<jstring>(env->CallObjectMethod(seq, toString)) : nullptr;
                        if (text) {
                            const char* chars = env->GetStringUTFChars(text, nullptr);
                            if (chars) {
                                out = chars;
                                env->ReleaseStringUTFChars(text, chars);
                                ok = true;
                            }
                            env->DeleteLocalRef(text);
                        }
                        env->DeleteLocalRef(seqClass);
                        env->DeleteLocalRef(seq);
                    }
                    env->DeleteLocalRef(itemClass);
                    env->DeleteLocalRef(item);
                }
            }
            env->DeleteLocalRef(clipClass);
            env->DeleteLocalRef(clip);
        }
        if (env->ExceptionCheck()) { env->ExceptionClear(); ok = false; }
        env->DeleteLocalRef(managerClass);
        env->DeleteLocalRef(clipboard);
        return ok;
    });
}

// #32: getifaddrs() can list a cellular or virtual interface first on Android.
// WifiManager reports the actual Wi-Fi/hotspot address friends can reach, so
// prefer it for the Home QR when it is a private LAN address.
inline bool wifiAddress(std::string& ip) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jobject wm = systemService(env, activity, "wifi");
        if (!wm) return false;
        jclass wmCls = env->GetObjectClass(wm);
        jmethodID getInfo = env->GetMethodID(wmCls, "getConnectionInfo",
                                             "()Landroid/net/wifi/WifiInfo;");
        jobject info = getInfo ? env->CallObjectMethod(wm, getInfo) : nullptr;
        env->DeleteLocalRef(wmCls);
        env->DeleteLocalRef(wm);
        if (!info) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            return false;
        }
        jclass infoCls = env->GetObjectClass(info);
        jmethodID getIp = env->GetMethodID(infoCls, "getIpAddress", "()I");
        const jint raw = getIp ? env->CallIntMethod(info, getIp) : 0;
        env->DeleteLocalRef(infoCls);
        env->DeleteLocalRef(info);
        if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }

        // WifiInfo encodes IPv4 in host order (low byte first). Never advertise
        // 0.0.0.0, loopback or a cellular IP — friends reach us over Wi-Fi only.
        const uint32_t v = static_cast<uint32_t>(raw);
        const unsigned a = v & 0xff, b = (v >> 8) & 0xff;
        if (!(a == 10 || (a == 172 && b >= 16 && b <= 31) ||
              (a == 192 && b == 168))) return false;
        char buf[16];
        std::snprintf(buf, sizeof buf, "%u.%u.%u.%u", a, b,
                      (v >> 16) & 0xff, (v >> 24) & 0xff);
        ip = buf;
        return true;
    });
}

// #32: Android filters multicast datagrams unless a MulticastLock is held.
// The lock must be a global ref: withJni() detaches the thread after each call,
// which invalidates local refs.
inline jobject& multicastLock() {
    static jobject lock = nullptr;
    return lock;
}

inline bool setMulticastLock(bool on) {
    if (on == (multicastLock() != nullptr)) return true;
    return withJni([on](JNIEnv* env, jobject activity) {
        if (!on) {
            if (multicastLock()) {
                jclass cls = env->GetObjectClass(multicastLock());
                jmethodID release = env->GetMethodID(cls, "release", "()V");
                if (release) env->CallVoidMethod(multicastLock(), release);
                env->DeleteLocalRef(cls);
                env->DeleteGlobalRef(multicastLock());
                multicastLock() = nullptr;
                if (env->ExceptionCheck()) env->ExceptionClear();
            }
            return true;
        }
        jobject wm = systemService(env, activity, "wifi");
        if (!wm) return false;
        jclass wmCls = env->FindClass("android/net/wifi/WifiManager");
        jmethodID create = wmCls ? env->GetMethodID(
            wmCls, "createMulticastLock",
            "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;") : nullptr;
        jstring tag = create ? env->NewStringUTF("DashPatti") : nullptr;
        jobject local = create ? env->CallObjectMethod(wm, create, tag) : nullptr;
        if (tag) env->DeleteLocalRef(tag);
        if (wmCls) env->DeleteLocalRef(wmCls);
        env->DeleteLocalRef(wm);
        if (!local) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            return false;
        }
        jobject global = env->NewGlobalRef(local);
        env->DeleteLocalRef(local);
        jclass lockCls = env->FindClass("android/net/wifi/WifiManager$MulticastLock");
        jmethodID acquire = lockCls ? env->GetMethodID(lockCls, "acquire", "()V") : nullptr;
        if (acquire) env->CallVoidMethod(global, acquire);
        if (lockCls) env->DeleteLocalRef(lockCls);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            env->DeleteGlobalRef(global);
            return false;
        }
        multicastLock() = global;
        return true;
    });
}

// #11: short vibration on your turn / a captured ten. getSystemService()
// returns the deprecated-but-supported Vibrator on every supported API level,
// so no Java helper class (and no classloader dance) is needed here.
inline void vibrate(jlong ms) {
    withJni([ms](JNIEnv* env, jobject activity) {
        jobject vib = systemService(env, activity, "vibrator");
        if (!vib) return true;
        jclass cls = env->GetObjectClass(vib);
        jmethodID buzz = env->GetMethodID(cls, "vibrate", "(J)V");
        if (buzz) env->CallVoidMethod(vib, buzz, ms);
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(vib);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    });
}

// Real display size in pixels, needed before InitWindow fixes the screen
// aspect (#22). Display.getWidth()/getHeight() are deprecated but work on all
// supported API levels (24+).
inline bool displaySize(int& width, int& height) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jclass cls = env->GetObjectClass(activity);
        jmethodID getWm = env->GetMethodID(cls, "getWindowManager",
                                           "()Landroid/view/WindowManager;");
        if (!getWm) { env->DeleteLocalRef(cls); return false; }
        jobject wm = env->CallObjectMethod(activity, getWm);
        env->DeleteLocalRef(cls);
        if (!wm) return false;
        jclass wmClass = env->FindClass("android/view/WindowManager");
        jmethodID getDisplay = env->GetMethodID(wmClass, "getDefaultDisplay",
                                                "()Landroid/view/Display;");
        jobject display = env->CallObjectMethod(wm, getDisplay);
        env->DeleteLocalRef(wm);
        env->DeleteLocalRef(wmClass);
        if (!display) return false;
        jclass displayClass = env->FindClass("android/view/Display");
        jmethodID getWidth = env->GetMethodID(displayClass, "getWidth", "()I");
        jmethodID getHeight = env->GetMethodID(displayClass, "getHeight", "()I");
        const int w = env->CallIntMethod(display, getWidth);
        const int h = env->CallIntMethod(display, getHeight);
        env->DeleteLocalRef(display);
        env->DeleteLocalRef(displayClass);
        if (w <= 0 || h <= 0) return false;
        width = w;
        height = h;
        return true;
    });
}

// #22: safe-area insets in pixels (system/gesture bars + display cutout).
// SafeInsets.java caches them from a UI-thread insets listener, so this is a
// cheap read. Returns false (and leaves the outputs alone) if the call fails.
inline bool safeInsets(int& left, int& top, int& right, int& bottom) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!findAppClass(env, activity, "com/dashpatti/game/SafeInsets", cls))
            return false;
        jmethodID get = env->GetStaticMethodID(cls, "get",
                                               "(Landroid/app/Activity;)[I");
        jintArray arr = get ? static_cast<jintArray>(
            env->CallStaticObjectMethod(cls, get, activity)) : nullptr;
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
        if (!arr) return false;
        bool ok = false;
        if (env->GetArrayLength(arr) >= 4) {
            jint v[4];
            env->GetIntArrayRegion(arr, 0, 4, v);
            left = v[0]; top = v[1]; right = v[2]; bottom = v[3];
            ok = true;
        }
        env->DeleteLocalRef(arr);
        return ok;
    });
}

// #26: keep the screen awake while a round is in progress.
// ANativeActivity_setWindowFlags posts to the UI thread for us; calling
// Window.addFlags() directly off the main thread throws
// CalledFromWrongThreadException.
inline void keepScreenOn(bool on) {
    struct android_app* app = GetAndroidApp();
    if (!app || !app->activity) return;
    ANativeActivity_setWindowFlags(app->activity,
                                   on ? AWINDOW_FLAG_KEEP_SCREEN_ON : 0,
                                   on ? 0 : AWINDOW_FLAG_KEEP_SCREEN_ON);
}

// What the app wants (true only during gameplay). The lifecycle hook re-applies
// it on resume; the render loop only touches it when the scene changes.
inline bool& desiredWake() {
    static bool value = false;
    return value;
}

inline void setKeepScreenOn(bool on) {
    if (desiredWake() == on) return;  // render loop calls this every frame
    desiredWake() = on;
    keepScreenOn(on);
}

// Settings/stats are plain files (std::fstream) in the working directory.
// Raylib's fopen() wrapper already redirects fopen() to internal storage,
// but std::fstream does not — chdir there so every relative path lands in
// the app's private data dir. Call before any store loads.
inline bool chdirToInternalData() {
    struct android_app* app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->internalDataPath) return false;
    return ::chdir(app->activity->internalDataPath) == 0;
}

// #26: raylib stops polling (and therefore stops our update loop) while the
// Activity is paused, so the wake flag must be cleared from the native app
// callback. Chain it with raylib's handler instead of replacing it.
inline void installLifecycleHooks() {
    struct android_app* app = GetAndroidApp();
    if (!app || !app->onAppCmd) return;
    static void (*previous)(struct android_app*, int32_t) = nullptr;
    if (previous) return;  // already chained
    previous = app->onAppCmd;
    app->onAppCmd = [](struct android_app* a, int32_t cmd) {
        if (previous) previous(a, cmd);
        // While paused raylib blocks the render loop, so the wake flag must be
        // cleared from here; on resume restore the state the app last wanted.
        if (cmd == APP_CMD_PAUSE || cmd == APP_CMD_LOST_FOCUS ||
            cmd == APP_CMD_TERM_WINDOW) keepScreenOn(false);
        else if (cmd == APP_CMD_GAINED_FOCUS || cmd == APP_CMD_RESUME)
            keepScreenOn(desiredWake());
    };
}

// The Java NativeActivity owns a hidden EditText so Android IMEs have a real
// InputConnection. Its TextWatcher feeds the same character queue as raylib.
inline std::vector<int>& typedQueue() {
    static std::vector<int> queue;
    return queue;
}

inline std::mutex& typedQueueMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::atomic<bool>& textInputEnabled() {
    static std::atomic<bool> enabled{false};
    return enabled;
}

inline int popTypedChar() {
    std::lock_guard<std::mutex> lock(typedQueueMutex());
    auto& queue = typedQueue();
    if (queue.empty()) return 0;
    const int ch = queue.front();
    queue.erase(queue.begin());
    return ch;
}

inline void enqueueTypedText(const char* inserted, int deleted) {
    if (!textInputEnabled()) return;
    std::lock_guard<std::mutex> lock(typedQueueMutex());
    auto& queue = typedQueue();
    for (int i = 0; i < deleted && queue.size() < 128; ++i)
        queue.push_back('\b');
    if (!inserted) return;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(inserted);
         *p && queue.size() < 128; ++p)
        queue.push_back(static_cast<int>(*p));
}

inline void enqueueTypedSubmit() {
    if (!textInputEnabled()) return;
    std::lock_guard<std::mutex> lock(typedQueueMutex());
    if (typedQueue().size() < 128) typedQueue().push_back('\n');
}

inline int imeHeight() {
    int height = 0;
    withJni([&height](JNIEnv* env, jobject activity) {
        jclass cls = env->GetObjectClass(activity);
        jmethodID method = env->GetMethodID(cls, "getImeHeight", "()I");
        if (method) height = env->CallIntMethod(activity, method);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return false;
        }
        return method != nullptr;
    });
    return height;
}

inline void showSoftKeyboard(bool show, bool address = false) {
    textInputEnabled() = show;
    if (!show) {
        std::lock_guard<std::mutex> lock(typedQueueMutex());
        typedQueue().clear();
    }
    withJni([show, address](JNIEnv* env, jobject activity) {
        jclass cls = env->GetObjectClass(activity);
        jmethodID method = env->GetMethodID(cls, "setNativeTextInput", "(ZZ)V");
        if (method) env->CallVoidMethod(activity, method,
                                        static_cast<jboolean>(show),
                                        static_cast<jboolean>(address));
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return false;
        }
        return method != nullptr;
    });
}

// ── Join screen: camera QR scan (phone camera, see ScanHelper.java) ──
inline bool startQrScan() {
    return withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!findAppClass(env, activity, "com/dashpatti/game/ScanHelper", cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "start", "(Landroid/app/Activity;)Z");
        const bool ok = m && env->CallStaticBooleanMethod(cls, m, activity);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
        return ok;
    });
}

// True once, when a scan finished with text; `out` receives the QR contents.
inline bool takeQrScanResult(std::string& out) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!findAppClass(env, activity, "com/dashpatti/game/ScanHelper", cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "takeResult", "()Ljava/lang/String;");
        jstring s = m ? static_cast<jstring>(env->CallStaticObjectMethod(cls, m)) : nullptr;
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) { env->ExceptionClear(); return false; }
        if (!s) return false;
        const char* chars = env->GetStringUTFChars(s, nullptr);
        if (chars) out = chars;
        env->ReleaseStringUTFChars(s, chars);
        env->DeleteLocalRef(s);
        return chars != nullptr;
    });
}

// ── #35: Bluetooth Classic (RFCOMM) ────────────────────────────────────
// BtHelper owns the sockets; these calls only start/stop it and shuttle bytes.
// The Java -> C++ callbacks live in android_bluetooth.cpp.
inline bool btClass(JNIEnv* env, jobject activity, jclass& out) {
    return findAppClass(env, activity, "com/dashpatti/game/BtHelper", out);
}

inline bool bluetoothAvailable() {
    return withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "available",
                                             "(Landroid/app/Activity;)Z");
        const bool ok = m && env->CallStaticBooleanMethod(cls, m, activity);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return ok;
    });
}

inline bool bluetoothPermissionsGranted() {
    return withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "hasPermissions",
                                             "(Landroid/app/Activity;)Z");
        const bool ok = m && env->CallStaticBooleanMethod(cls, m, activity);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return ok;
    });
}

inline void requestBluetoothPermissions() {
    withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return true;
        jmethodID m = env->GetStaticMethodID(cls, "requestPermissions",
                                             "(Landroid/app/Activity;)V");
        if (m) env->CallStaticVoidMethod(cls, m, activity);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    });
}

inline std::vector<std::string> pairedBluetoothDevices() {
    std::vector<std::string> out;
    withJni([&](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return true;
        jmethodID m = env->GetStaticMethodID(
            cls, "pairedDevices", "(Landroid/app/Activity;)[Ljava/lang/String;");
        jobjectArray arr = m ? static_cast<jobjectArray>(
            env->CallStaticObjectMethod(cls, m, activity)) : nullptr;
        if (arr) {
            const jsize n = env->GetArrayLength(arr);
            for (jsize i = 0; i < n; ++i) {
                jstring s = static_cast<jstring>(env->GetObjectArrayElement(arr, i));
                if (!s) continue;
                const char* chars = env->GetStringUTFChars(s, nullptr);
                if (chars) out.push_back(chars);
                env->ReleaseStringUTFChars(s, chars);
                env->DeleteLocalRef(s);
            }
            env->DeleteLocalRef(arr);
        }
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    });
    return out;
}

inline bool bluetoothStartServer() {
    return withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "startServer", "()Z");
        const bool ok = m && env->CallStaticBooleanMethod(cls, m);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return ok;
    });
}

inline bool bluetoothConnect(const std::string& address) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "connect", "(Ljava/lang/String;)Z");
        jstring arg = m ? env->NewStringUTF(address.c_str()) : nullptr;
        const bool ok = arg && env->CallStaticBooleanMethod(cls, m, arg);
        if (arg) env->DeleteLocalRef(arg);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return ok;
    });
}

inline bool bluetoothSend(int javaId, const std::string& bytes) {
    return withJni([&](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return false;
        jmethodID m = env->GetStaticMethodID(cls, "send", "(I[B)Z");
        if (!m) { env->DeleteLocalRef(cls); return false; }
        jbyteArray arr = env->NewByteArray(static_cast<jsize>(bytes.size()));
        if (!bytes.empty())
            env->SetByteArrayRegion(arr, 0, static_cast<jsize>(bytes.size()),
                                    reinterpret_cast<const jbyte*>(bytes.data()));
        const bool ok = env->CallStaticBooleanMethod(cls, m, javaId, arr);
        env->DeleteLocalRef(arr);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return ok;
    });
}

inline void bluetoothStop() {
    withJni([](JNIEnv* env, jobject activity) {
        jclass cls;
        if (!btClass(env, activity, cls)) return true;
        jmethodID m = env->GetStaticMethodID(cls, "stop", "()V");
        if (m) env->CallStaticVoidMethod(cls, m);
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    });
}

}  // namespace android
}  // namespace dash

#endif  // PLATFORM_ANDROID
