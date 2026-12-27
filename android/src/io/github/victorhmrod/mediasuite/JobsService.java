package io.github.victorhmrod.mediasuite;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import android.util.Log;

/** Keeps the application and its FFmpeg and Python processes running while it is not on screen. */
public class JobsService extends Service {
    private static final String CHANNEL = "jobs";
    private static final String TEXT = "text";

    private PowerManager.WakeLock wakeLock;

    /** An empty text ends the service. */
    public static void update(Context context, String text) {
        Intent intent = new Intent(context, JobsService.class).putExtra(TEXT, text);
        try {
            if (text.isEmpty()) context.stopService(intent);
            else if (Build.VERSION.SDK_INT >= 26) context.startForegroundService(intent);
        } catch (IllegalStateException notAllowed) {
            // Android refuses it to an application already in the background; the work goes on without it.
            Log.w("MediaSuite", "Background service: " + notAllowed);
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, "Downloads and conversions", NotificationManager.IMPORTANCE_LOW));
        wakeLock = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MediaSuite:jobs");
        wakeLock.setReferenceCounted(false);
        wakeLock.acquire();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, MediaSuiteActivity.class).setAction(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), PendingIntent.FLAG_IMMUTABLE);
        Notification notification = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle("Media Suite")
                .setContentText(intent == null ? "" : intent.getStringExtra(TEXT))
                .setContentIntent(open)
                .setOngoing(true)
                .build();
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        else startForeground(1, notification);
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        stopSelf();
    }

    @Override
    public void onDestroy() {
        wakeLock.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
