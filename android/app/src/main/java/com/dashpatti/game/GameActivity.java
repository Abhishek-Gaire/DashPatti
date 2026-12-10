package com.dashpatti.game;

import android.app.NativeActivity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Rect;
import android.os.Build;
import android.os.SystemClock;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;

import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;

/** Supplies Android IMEs with a real editable view for the native game's text fields. */
public final class GameActivity extends NativeActivity {
    // NativeActivity dlopens android.app.lib_name itself, but JNI method lookup
    // also needs the library associated with this Java class loader.
    static {
        System.loadLibrary("dashpatti_game");
    }

    private EditText textInput;
    private boolean suppressTextWatcher;
    private volatile int imeHeightPx = 0;
    private long lastImeMeasureRequest = 0;

    private static native void nativeTextChanged(String inserted, int deleted);
    private static native void nativeTextSubmitted();

    @Override
    public void onCreate(android.os.Bundle state) {
        super.onCreate(state);
        installTextInputView();
        offerLink(getIntent());
    }

    @Override
    protected void onNewIntent(android.content.Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        offerLink(intent);
    }

    private static void offerLink(android.content.Intent intent) {
        if (intent != null && intent.getData() != null
                && "dashpatti".equals(intent.getData().getScheme()))
            ScanHelper.offer(intent.getData().toString());
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions,
                                           int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        ScanHelper.onPermissionResult(this, requestCode, grantResults);
    }

    /** Returns the last measured IME height; measurement runs on Android's UI thread. */
    public int getImeHeight() {
        long now = SystemClock.uptimeMillis();
        if (now - lastImeMeasureRequest >= 32) {
            lastImeMeasureRequest = now;
            runOnUiThread(() -> imeHeightPx = measureIme());
        }
        return imeHeightPx;
    }

    private int measureIme() {
        View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsets insets = decor.getRootWindowInsets();
            if (insets != null && insets.isVisible(WindowInsets.Type.ime()))
                return insets.getInsets(WindowInsets.Type.ime()).bottom;
            return 0;
        }
        Rect visible = new Rect();
        decor.getWindowVisibleDisplayFrame(visible);
        int full = decor.getRootView().getHeight();
        int height = full - visible.bottom;
        return height > full / 5 ? height : 0;
    }

    private void installTextInputView() {
        View decor = getWindow().getDecorView();
        if (!(decor instanceof ViewGroup)) return;

        textInput = new EditText(this);
        textInput.setSingleLine(true);
        textInput.setTextColor(Color.TRANSPARENT);
        textInput.setBackgroundColor(Color.TRANSPARENT);
        textInput.setAlpha(0.01f);
        textInput.setCursorVisible(false);
        textInput.setFocusable(true);
        textInput.setFocusableInTouchMode(true);
        textInput.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        textInput.setImeOptions(EditorInfo.IME_ACTION_DONE
                | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        textInput.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        textInput.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start,
                                                   int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start,
                                                int before, int count) {
                if (suppressTextWatcher) return;
                String inserted = s.subSequence(start, start + count).toString();
                nativeTextChanged(inserted, before);
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        textInput.setOnEditorActionListener((view, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE
                    || actionId == EditorInfo.IME_ACTION_GO
                    || (event != null && event.getKeyCode() == android.view.KeyEvent.KEYCODE_ENTER)) {
                nativeTextSubmitted();
                return true;
            }
            return false;
        });

        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(
                1, 1, Gravity.TOP | Gravity.START);
        ((ViewGroup) decor).addView(textInput, params);
    }

    /** Called from C++ when a Join or player-name field gains or loses focus. */
    public void setNativeTextInput(final boolean show, final boolean address) {
        runOnUiThread(() -> {
            if (textInput == null) return;
            if (!show) {
                InputMethodManager imm = (InputMethodManager)
                        getSystemService(Context.INPUT_METHOD_SERVICE);
                if (imm != null)
                    imm.hideSoftInputFromWindow(textInput.getWindowToken(), 0);
                suppressTextWatcher = true;
                textInput.setText("");
                suppressTextWatcher = false;
                textInput.clearFocus();
                return;
            }

            int type = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            if (address) type |= InputType.TYPE_TEXT_VARIATION_URI;
            textInput.setInputType(type);
            suppressTextWatcher = true;
            textInput.setText("");
            suppressTextWatcher = false;
            textInput.requestFocus();

            textInput.post(() -> {
                InputMethodManager imm = (InputMethodManager)
                        getSystemService(Context.INPUT_METHOD_SERVICE);
                if (imm != null) imm.showSoftInput(textInput,
                        InputMethodManager.SHOW_IMPLICIT);
            });
        });
    }
}
