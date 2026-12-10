package com.dashpatti.game;

import android.Manifest;
import android.app.Activity;
import android.app.Dialog;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.graphics.Matrix;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.display.DisplayManager;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.TextureView;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;

import com.google.zxing.BinaryBitmap;
import com.google.zxing.PlanarYUVLuminanceSource;
import com.google.zxing.common.HybridBinarizer;
import com.google.zxing.qrcode.QRCodeReader;

import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.Collections;

/**
 * Join screen QR scan using the phone's own camera (Camera2). A full-screen
 * preview is overlaid on the game; frames are decoded with the ZXing QR reader.
 * C++ polls takeResult().
 */
public final class ScanHelper {
    private static final int REQ_CAMERA = 36;
    private static volatile String result;

    // Everything below is touched on the UI thread, except the reader callback.
    // The overlay lives in its own Dialog window: GameActivity is a NativeActivity that
    // owns its window surface (takeSurface), so that window is never hardware accelerated
    // and a TextureView placed in it never receives a SurfaceTexture.
    private static Dialog dialog;
    private static FrameLayout overlay;
    private static TextureView preview;
    private static CameraDevice camera;
    private static CameraCaptureSession session;
    private static ImageReader reader;
    private static HandlerThread thread;
    private static Handler handler;
    private static volatile boolean busy;

    // Preview geometry, used to map the camera buffer onto the view (UI thread only).
    private static int sensorOrientation, bufW, bufH;
    private static DisplayManager.DisplayListener displayListener;
    /** true: crop to fill the screen; false: letterbox so everything the decoder sees is visible. */
    private static final boolean FILL = false;

    private ScanHelper() {}

    /** Opens the scanner (asking for camera permission first); false if impossible. */
    public static boolean start(final Activity activity) {
        if (!activity.getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY))
            return false;
        if (activity.checkSelfPermission(Manifest.permission.CAMERA)
                != PackageManager.PERMISSION_GRANTED) {
            activity.requestPermissions(new String[] { Manifest.permission.CAMERA }, REQ_CAMERA);
            return true;   // GameActivity forwards the answer to onPermissionResult()
        }
        activity.runOnUiThread(() -> show(activity));
        return true;
    }

    /** Called from GameActivity.onRequestPermissionsResult(). */
    public static void onPermissionResult(Activity activity, int code, int[] grants) {
        if (code != REQ_CAMERA) return;
        if (grants.length > 0 && grants[0] == PackageManager.PERMISSION_GRANTED)
            activity.runOnUiThread(() -> show(activity));
    }

    /** A dashpatti://join link opened from outside (phone Scanner app) joins like a scan. */
    public static void offer(String text) {
        if (text != null) result = text;
    }

    /** Returns the scanned text once, then null until the next scan. */
    public static String takeResult() {
        String r = result;
        result = null;
        return r;
    }

    // ── UI ──────────────────────────────────────────────────────────────
    private static void show(Activity activity) {
        if (dialog != null || activity.isFinishing()) return;
        overlay = new FrameLayout(activity);
        overlay.setBackgroundColor(0xFF000000);
        overlay.setClickable(true);   // swallow touches meant for the game underneath

        preview = new TextureView(activity);
        overlay.addView(preview, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        Button cancel = new Button(activity);
        cancel.setText(android.R.string.cancel);
        cancel.setOnClickListener(v -> stop(activity));
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.START);
        lp.setMargins(32, 32, 0, 0);
        overlay.addView(cancel, lp);

        dialog = new Dialog(activity, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setContentView(overlay, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        dialog.setOnCancelListener(d -> stop(activity));   // system Back
        Window w = dialog.getWindow();
        if (w != null) {
            // Explicitly request GPU rendering for this window; required by TextureView.
            w.setFlags(WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                       WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED);
            w.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        }
        dialog.show();

        // Landscape <-> reverse landscape keeps the view size, so only a display callback sees it.
        displayListener = new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int id) {}
            @Override public void onDisplayRemoved(int id) {}
            @Override public void onDisplayChanged(int id) {
                if (preview != null)
                    configureTransform(activity, preview.getWidth(), preview.getHeight());
            }
        };
        ((DisplayManager) activity.getSystemService(Activity.DISPLAY_SERVICE))
                .registerDisplayListener(displayListener, null);

        thread = new HandlerThread("qr-scan");
        thread.start();
        handler = new Handler(thread.getLooper());
        busy = false;

        if (preview.isAvailable()) openCamera(activity);
        else preview.setSurfaceTextureListener(new TextureView.SurfaceTextureListener() {
            @Override public void onSurfaceTextureAvailable(SurfaceTexture s, int w, int h) {
                openCamera(activity);
            }
            @Override public void onSurfaceTextureSizeChanged(SurfaceTexture s, int w, int h) {
                configureTransform(activity, w, h);
            }
            @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture s) { return true; }
            @Override public void onSurfaceTextureUpdated(SurfaceTexture s) {}
        });
    }

    private static void stop(Activity activity) {
        activity.runOnUiThread(() -> {
            if (session != null) { session.close(); session = null; }
            if (camera != null) { camera.close(); camera = null; }
            if (reader != null) { reader.close(); reader = null; }
            if (thread != null) { thread.quitSafely(); thread = null; handler = null; }
            if (displayListener != null) {
                ((DisplayManager) activity.getSystemService(Activity.DISPLAY_SERVICE))
                        .unregisterDisplayListener(displayListener);
                displayListener = null;
            }
            bufW = bufH = 0;
            if (dialog != null) {
                dialog.setOnCancelListener(null);
                dialog.dismiss();
                dialog = null;
            }
            overlay = null;
            preview = null;
        });
    }

    // ── Camera2 ─────────────────────────────────────────────────────────
    private static Size pick(Size[] sizes, int w, int h) {
        Size best = sizes[0];
        long bestScore = Long.MAX_VALUE;
        for (Size s : sizes) {
            long score = Math.abs((long) s.getWidth() * s.getHeight() - (long) w * h)
                    + Math.abs(s.getWidth() * h - s.getHeight() * w) * 100L;   // prefer same aspect
            if (score < bestScore) { bestScore = score; best = s; }
        }
        return best;
    }

    /**
     * TextureView stretches the camera buffer over the whole view. Undo that, rotate the buffer
     * upright for the current display rotation, then fit (or fill) it into the view.
     * Rotation needed (clockwise) for a back camera = sensorOrientation - displayRotation.
     */
    private static void configureTransform(Activity activity, int vw, int vh) {
        if (preview == null || bufW == 0 || vw == 0 || vh == 0) return;
        int deg;
        switch (activity.getWindowManager().getDefaultDisplay().getRotation()) {
            case Surface.ROTATION_90:  deg = 90;  break;
            case Surface.ROTATION_180: deg = 180; break;
            case Surface.ROTATION_270: deg = 270; break;
            default:                   deg = 0;
        }
        // Texture-space rotation is 90° less than the camera-pipeline orientation;
        // calibrated on device: rot=90, sensor=90 → rel=270 shows the preview upright.
        int rel = (sensorOrientation - deg - 90 + 720) % 360;
        Log.i("ScanHelper", "transform vw=" + vw + " vh=" + vh + " rot=" + deg
                + " rel=" + rel + " buf=" + bufW + "x" + bufH + " sensor=" + sensorOrientation);
        boolean swap = rel == 90 || rel == 270;
        float dw = swap ? bufH : bufW, dh = swap ? bufW : bufH;   // buffer size once upright
        float cx = vw / 2f, cy = vh / 2f;
        Matrix m = new Matrix();
        m.postScale(bufW / (float) vw, bufH / (float) vh, cx, cy);   // undo the stretch
        m.postRotate(rel, cx, cy);
        float sx = vw / dw, sy = vh / dh;
        float s = FILL ? Math.max(sx, sy) : Math.min(sx, sy);
        m.postScale(s, s, cx, cy);
        preview.setTransform(m);
    }

    private static void openCamera(final Activity activity) {
        try {
            CameraManager mgr = (CameraManager) activity.getSystemService(Activity.CAMERA_SERVICE);
            String id = null;
            CameraCharacteristics cc = null;
            for (String cid : mgr.getCameraIdList()) {
                CameraCharacteristics c = mgr.getCameraCharacteristics(cid);
                Integer facing = c.get(CameraCharacteristics.LENS_FACING);
                if (facing != null && facing == CameraCharacteristics.LENS_FACING_BACK) {
                    id = cid; cc = c; break;
                }
            }
            if (id == null) { stop(activity); return; }
            StreamConfigurationMap map = cc.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            final Size size = pick(map.getOutputSizes(SurfaceTexture.class), 1280, 720);
            Size rs = pick(map.getOutputSizes(ImageFormat.YUV_420_888), size.getWidth(), size.getHeight());
            reader = ImageReader.newInstance(rs.getWidth(), rs.getHeight(), ImageFormat.YUV_420_888, 2);
            reader.setOnImageAvailableListener(r -> decode(activity, r), handler);

            Integer so = cc.get(CameraCharacteristics.SENSOR_ORIENTATION);
            sensorOrientation = so != null ? so : 90;
            bufW = size.getWidth();
            bufH = size.getHeight();
            configureTransform(activity, preview.getWidth(), preview.getHeight());

            mgr.openCamera(id, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice cam) {
                    camera = cam;
                    startSession(activity, cam, size);
                }
                @Override public void onDisconnected(CameraDevice cam) { stop(activity); }
                @Override public void onError(CameraDevice cam, int err) { stop(activity); }
            }, handler);
        } catch (CameraAccessException | SecurityException | NullPointerException e) {
            stop(activity);
        }
    }

    private static void startSession(final Activity activity, CameraDevice cam, Size size) {
        try {
            SurfaceTexture tex = preview.getSurfaceTexture();
            tex.setDefaultBufferSize(size.getWidth(), size.getHeight());
            final Surface previewSurface = new Surface(tex);
            final Surface readerSurface = reader.getSurface();
            final CaptureRequest.Builder req = cam.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            req.addTarget(previewSurface);
            req.addTarget(readerSurface);
            req.set(CaptureRequest.CONTROL_AF_MODE,
                    CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
            cam.createCaptureSession(Arrays.asList(previewSurface, readerSurface),
                    new CameraCaptureSession.StateCallback() {
                        @Override public void onConfigured(CameraCaptureSession s) {
                            session = s;
                            try { s.setRepeatingRequest(req.build(), null, handler); }
                            catch (CameraAccessException | IllegalStateException e) { stop(activity); }
                        }
                        @Override public void onConfigureFailed(CameraCaptureSession s) { stop(activity); }
                    }, handler);
        } catch (CameraAccessException | IllegalStateException e) {
            stop(activity);
        }
    }

    // ── Decode (background thread) ──────────────────────────────────────
    private static void decode(Activity activity, ImageReader r) {
        Image img = r.acquireLatestImage();
        if (img == null) return;
        try {
            if (busy || result != null) return;
            busy = true;
            Image.Plane y = img.getPlanes()[0];   // luminance is all a QR code needs
            ByteBuffer buf = y.getBuffer();
            int rowStride = y.getRowStride(), w = img.getWidth(), h = img.getHeight();
            byte[] data = new byte[buf.remaining()];
            buf.get(data);
            PlanarYUVLuminanceSource src = new PlanarYUVLuminanceSource(
                    data, rowStride, Math.min(h, data.length / rowStride), 0, 0, w,
                    Math.min(h, data.length / rowStride), false);
            try {
                String text = new QRCodeReader()
                        .decode(new BinaryBitmap(new HybridBinarizer(src))).getText();
                result = text;
                stop(activity);
            } catch (Exception notFound) {
                // no QR in this frame; keep scanning
            }
        } finally {
            busy = false;
            img.close();
        }
    }
}
