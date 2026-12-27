package io.github.victorhmrod.mediasuite;

import android.app.PendingIntent;
import android.app.PictureInPictureParams;
import android.app.RemoteAction;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.drawable.Icon;
import android.os.Build;
import android.os.Bundle;
import android.util.Rational;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;

import org.qtproject.qt.android.QtRootLayout;
import org.qtproject.qt.android.bindings.QtActivity;

import java.util.Collections;

/** Adds shared links, picture in picture and correct touches in menus to Qt's activity. */
public class MediaSuiteActivity extends QtActivity {
    private static final String TOGGLE_PLAYBACK = "io.github.victorhmrod.mediasuite.TOGGLE_PLAYBACK";

    private static String sharedText = "";

    private final BroadcastReceiver playbackButton = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            togglePlayback();
        }
    };

    // Implemented in suite/src/AndroidSupport.cpp, which registers them before it can enter picture in picture.
    private static native void pictureInPictureChanged(boolean active);
    private static native void togglePlayback();

    @Override
    public void onCreate(Bundle savedInstanceState) {
        // A restored activity still carries the intent it was first opened with.
        if (savedInstanceState == null) remember(getIntent());
        super.onCreate(savedInstanceState);
        IntentFilter filter = new IntentFilter(TOGGLE_PLAYBACK);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(playbackButton, filter, Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(playbackButton, filter);
    }

    @Override
    protected void onDestroy() {
        unregisterReceiver(playbackButton);
        super.onDestroy();
    }

    public boolean supportsPictureInPicture() {
        return getPackageManager().hasSystemFeature(PackageManager.FEATURE_PICTURE_IN_PICTURE);
    }

    private PictureInPictureParams pictureInPictureParams(double aspect, boolean playing) {
        PendingIntent toggle = PendingIntent.getBroadcast(this, 0, new Intent(TOGGLE_PLAYBACK).setPackage(getPackageName()), PendingIntent.FLAG_IMMUTABLE);
        String name = playing ? "Pause" : "Play";
        Icon icon = Icon.createWithResource(this, playing ? android.R.drawable.ic_media_pause : android.R.drawable.ic_media_play);
        // Android accepts shapes from 1:2.39 to 2.39:1.
        int width = (int) Math.round(Math.max(0.42, Math.min(2.38, aspect)) * 1000);
        return new PictureInPictureParams.Builder().setAspectRatio(new Rational(width, 1000))
                .setActions(Collections.singletonList(new RemoteAction(icon, name, name, toggle))).build();
    }

    public void showPictureInPicture(double aspect, boolean playing) {
        runOnUiThread(() -> {
            try {
                enterPictureInPictureMode(pictureInPictureParams(aspect, playing));
            } catch (IllegalStateException turnedOff) {
                android.util.Log.w("MediaSuite", "Picture in picture: " + turnedOff);
            }
        });
    }

    public void updatePictureInPicture(double aspect, boolean playing) {
        runOnUiThread(() -> setPictureInPictureParams(pictureInPictureParams(aspect, playing)));
    }

    @Override
    public void onPictureInPictureModeChanged(boolean active, Configuration configuration) {
        super.onPictureInPictureModeChanged(active, configuration);
        pictureInPictureChanged(active);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        remember(intent);
    }

    private static synchronized void remember(Intent intent) {
        if (intent == null || !Intent.ACTION_SEND.equals(intent.getAction())) return;
        String text = intent.getStringExtra(Intent.EXTRA_TEXT);
        if (text != null) sharedText = text;
    }

    public static synchronized String takeSharedText() {
        String text = sharedText;
        sharedText = "";
        return text;
    }

    /**
     * Makes menus and lists get touches where they are drawn. Qt 6.7 adds a window's position to a touch
     * twice, the second time in logical units, so everything but the main window, at 0,0, is off.
     */
    public void correctPopupTouches(float pixelRatio) {
        runOnUiThread(() -> {
            QtRootLayout root = findRoot(getWindow().getDecorView());
            if (root == null) return;
            root.setOnHierarchyChangeListener(new ViewGroup.OnHierarchyChangeListener() {
                @Override
                public void onChildViewAdded(View parent, View child) {
                    child.setOnTouchListener((view, event) -> {
                        MotionEvent moved = MotionEvent.obtain(event);
                        moved.offsetLocation(-view.getX() / pixelRatio, -view.getY() / pixelRatio);
                        boolean handled = view.onTouchEvent(moved);
                        moved.recycle();
                        return handled;
                    });
                }

                @Override
                public void onChildViewRemoved(View parent, View child) {}
            });
        });
    }

    private static QtRootLayout findRoot(View view) {
        if (view instanceof QtRootLayout) return (QtRootLayout) view;
        if (!(view instanceof ViewGroup)) return null;
        ViewGroup group = (ViewGroup) view;
        for (int i = 0; i < group.getChildCount(); i++) {
            QtRootLayout found = findRoot(group.getChildAt(i));
            if (found != null) return found;
        }
        return null;
    }
}
