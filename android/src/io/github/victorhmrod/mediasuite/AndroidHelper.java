package io.github.victorhmrod.mediasuite;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;
import android.view.WindowManager;
import android.webkit.MimeTypeMap;

import androidx.core.content.FileProvider;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Android services used by suite/src/AndroidSupport.cpp. */
public final class AndroidHelper {
    private AndroidHelper() {}

    /** Unpacks an asset into a folder. Returns an empty string, or the error. */
    public static String unpackAsset(Context context, String asset, String target) {
        File root = new File(target);
        try (InputStream raw = context.getAssets().open(asset); ZipInputStream zip = new ZipInputStream(raw)) {
            String prefix = root.getCanonicalPath() + File.separator;
            byte[] buffer = new byte[1 << 16];
            for (ZipEntry entry; (entry = zip.getNextEntry()) != null; ) {
                File file = new File(root, entry.getName());
                if (!file.getCanonicalPath().startsWith(prefix)) throw new IOException("Unexpected path " + entry.getName());
                if (entry.isDirectory()) continue;
                File parent = file.getParentFile();
                if (!parent.isDirectory() && !parent.mkdirs()) throw new IOException("Cannot create " + parent);
                try (OutputStream out = new BufferedOutputStream(new FileOutputStream(file))) {
                    for (int read; (read = zip.read(buffer)) > 0; ) out.write(buffer, 0, read);
                }
            }
            return "";
        } catch (IOException error) {
            return String.valueOf(error.getMessage());
        }
    }

    public static String storageRoot() {
        return Environment.getExternalStorageDirectory().getAbsolutePath();
    }

    public static boolean hasStorageAccess(Context context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) return Environment.isExternalStorageManager();
        return context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    public static void requestStorageAccess(Activity activity) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            activity.requestPermissions(new String[] {Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE}, 1);
            return;
        }
        try {
            activity.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + activity.getPackageName())));
        } catch (RuntimeException error) {
            activity.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    public static void setKeepAwake(final Activity activity, final boolean on) {
        activity.runOnUiThread(() -> {
            if (on) activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            else activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        });
    }

    /** Opens a file in another app, or offers to share it. */
    public static boolean sendFile(Activity activity, String path, boolean share) {
        try {
            File file = new File(path);
            Uri uri = FileProvider.getUriForFile(activity, activity.getPackageName() + ".files", file);
            String name = file.getName();
            String type = MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substring(name.lastIndexOf('.') + 1).toLowerCase(java.util.Locale.ROOT));
            if (type == null) type = "*/*";
            Intent intent = new Intent(share ? Intent.ACTION_SEND : Intent.ACTION_VIEW);
            if (share) intent.setType(type).putExtra(Intent.EXTRA_STREAM, uri);
            else intent.setDataAndType(uri, type);
            intent.setClipData(android.content.ClipData.newRawUri(name, uri));
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            activity.startActivity(Intent.createChooser(intent, name));
            return true;
        } catch (RuntimeException error) {
            return false;
        }
    }

    /** Android 13 shows the notification of running jobs only with permission; the jobs run without it too. */
    public static void requestNotifications(Activity activity) {
        if (Build.VERSION.SDK_INT >= 33 && activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            activity.requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 2);
    }

    /** Opens Android's installer, which asks the user and checks the signature against the installed version. */
    public static boolean installPackage(Activity activity, String path) {
        try {
            Uri uri = FileProvider.getUriForFile(activity, activity.getPackageName() + ".files", new File(path));
            activity.startActivity(new Intent(Intent.ACTION_VIEW).setDataAndType(uri, "application/vnd.android.package-archive")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            return true;
        } catch (RuntimeException error) {
            android.util.Log.w("MediaSuite", "Installer: " + error);
            return false;
        }
    }
}
