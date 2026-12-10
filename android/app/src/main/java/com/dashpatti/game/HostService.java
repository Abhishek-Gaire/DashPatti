package com.dashpatti.game;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.IBinder;

/**
 * #31: foreground service for the in-process host. NativeActivity has no Java
 * class of its own to override, so the C++ side calls the static start/stop
 * helpers over JNI; the service itself only owns the notification.
 */
public final class HostService extends Service {
    private static final int NOTIFICATION_ID = 31;
    private static final String CHANNEL_ID = "dashpatti_host";

    public static void start(Context context) {
        Intent intent = new Intent(context, HostService.class);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            context.startForegroundService(intent);
        else
            context.startService(intent);
    }

    public static void stop(Context context) {
        context.stopService(new Intent(context, HostService.class));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        startForeground(NOTIFICATION_ID, notification());
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        startForeground(NOTIFICATION_ID, notification());
        // The C++ host stops us on shutdown; a restart would have no host.
        return START_NOT_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private Notification notification() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel channel = new NotificationChannel(
                    CHANNEL_ID, "DashPatti host", NotificationManager.IMPORTANCE_LOW);
            NotificationManager manager =
                    (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (manager != null) manager.createNotificationChannel(channel);
        }

        Intent launch = getPackageManager().getLaunchIntentForPackage(getPackageName());
        PendingIntent tap = null;
        if (launch != null) {
            int flags = PendingIntent.FLAG_UPDATE_CURRENT;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M)
                flags |= PendingIntent.FLAG_IMMUTABLE;
            tap = PendingIntent.getActivity(this, 0, launch, flags);
        }

        // Framework-only: no AndroidX dependency. Build.VERSION_CODES.O is
        // compile-time constant (26), so the channel-builder branch is never
        // executed on API 24/25 despite minSdk 24.
        Notification.Builder builder = Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                ? new Notification.Builder(this, CHANNEL_ID)
                : new Notification.Builder(this);
        builder.setSmallIcon(android.R.drawable.stat_notify_more)
                .setContentTitle("DashPatti")
                .setContentText("Hosting a game on this device")
                .setOngoing(true);
        if (tap != null) builder.setContentIntent(tap);
        return builder.build();
    }
}
