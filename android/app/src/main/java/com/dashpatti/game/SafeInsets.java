package com.dashpatti.game;

import android.app.Activity;
import android.graphics.Insets;
import android.os.Build;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.View;
import android.view.WindowInsets;

/**
 * #22: safe-area insets (system / gesture bars + display cutout) for the
 * native renderer. NativeActivity has no Java class of its own, so C++ calls
 * the static get() over JNI. The values are cached from an insets listener
 * that runs on the UI thread, so the render thread never touches a View.
 */
public final class SafeInsets {
    // left, top, right, bottom in physical pixels.
    private static volatile int[] cached = new int[] {0, 0, 0, 0};
    private static volatile boolean installed = false;
    private static boolean loggedInsets = false;

    /** Returns {left, top, right, bottom} in pixels; zeros until the first insets pass. */
    public static int[] get(final Activity activity) {
        if (!installed) {
            installed = true;
            activity.runOnUiThread(new Runnable() {
                @Override public void run() { install(activity); }
            });
        }
        return cached.clone();
    }

    private static void install(Activity activity) {
        final View decor = activity.getWindow().getDecorView();
        decor.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                updateCache(insets);
                return v.onApplyWindowInsets(insets);   // keep the default handling
            }
        });
        WindowInsets current = decor.getRootWindowInsets();
        if (current != null) updateCache(current);
        decor.requestApplyInsets();
    }

    private static void updateCache(WindowInsets insets) {
        int[] next = compute(insets);
        int[] previous = cached;
        cached = next;
        if (!loggedInsets || previous[0] != next[0] || previous[1] != next[1]
                || previous[2] != next[2] || previous[3] != next[3]) {
            loggedInsets = true;
            Log.i("SafeInsets", "physical px left=" + next[0] + " top=" + next[1]
                    + " right=" + next[2] + " bottom=" + next[3]);
        }
    }

    @SuppressWarnings("deprecation")
    private static int[] compute(WindowInsets insets) {
        if (Build.VERSION.SDK_INT >= 30) {
            // mandatorySystemGestures covers the gesture-navigation home bar even
            // while the bars are hidden by the fullscreen theme.
            Insets i = insets.getInsets(WindowInsets.Type.systemBars()
                    | WindowInsets.Type.displayCutout()
                    | WindowInsets.Type.mandatorySystemGestures());
            return new int[] {i.left, i.top, i.right, i.bottom};
        }
        int l = insets.getSystemWindowInsetLeft();
        int t = insets.getSystemWindowInsetTop();
        int r = insets.getSystemWindowInsetRight();
        int b = insets.getSystemWindowInsetBottom();
        if (Build.VERSION.SDK_INT >= 28) {
            DisplayCutout cut = insets.getDisplayCutout();
            if (cut != null) {
                l = Math.max(l, cut.getSafeInsetLeft());
                t = Math.max(t, cut.getSafeInsetTop());
                r = Math.max(r, cut.getSafeInsetRight());
                b = Math.max(b, cut.getSafeInsetBottom());
            }
        }
        return new int[] {l, t, r, b};
    }

    private SafeInsets() {}
}
