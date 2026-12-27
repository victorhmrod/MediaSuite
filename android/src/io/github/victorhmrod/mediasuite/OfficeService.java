package io.github.victorhmrod.mediasuite;

import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.Uri;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Process;
import android.util.Log;

import org.json.JSONObject;
import org.libreoffice.kit.Document;
import org.libreoffice.kit.LibreOfficeKit;
import org.libreoffice.kit.Office;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * LibreOffice, in a process of its own: it cannot be unloaded, and a document that crashes it must not take
 * the application along. The `soffice` command of suite/android_tools.py asks for one conversion per
 * connection: {"input", "output", "format"} on a line, answered with {"error"}, empty when it worked.
 */
public class OfficeService extends Service {
    private static final long IDLE_MS = 60_000;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private int lastStart;
    private int working;
    private Office office;

    /** Called before each conversion. Starting a running service only postpones its end. */
    public static void start(Context context) {
        context.startService(new Intent(context, OfficeService.class));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        Thread server = new Thread(null, this::serve, "office", 16L << 20);  // layout of nested tables recurses deeply
        server.start();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        lastStart = startId;
        endWhenIdle();
        return START_NOT_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public void onDestroy() {
        super.onDestroy();
        Process.killProcess(Process.myPid());
    }

    private void endWhenIdle() {
        handler.removeCallbacksAndMessages(null);
        // stopSelf does nothing when another conversion was announced meanwhile.
        if (working == 0) handler.postDelayed(() -> stopSelf(lastStart), IDLE_MS);
    }

    private void setWorking(int change) {
        handler.post(() -> {
            working += change;
            endWhenIdle();
        });
    }

    private void serve() {
        try {
            // Other applications can reach the name too; the user id tells them apart.
            LocalServerSocket server = new LocalServerSocket(getPackageName() + ".office");
            while (true) {
                try (LocalSocket client = server.accept()) {
                    if (client.getPeerCredentials().getUid() != Process.myUid()) continue;
                    setWorking(1);
                    try {
                        answer(client);
                    } finally {
                        setWorking(-1);
                    }
                } catch (IOException gone) {
                    Log.w("MediaSuite", "Office client: " + gone);
                }
            }
        } catch (IOException error) {
            Log.e("MediaSuite", "Office service", error);
            Process.killProcess(Process.myPid());
        }
    }

    private void answer(LocalSocket client) throws IOException {
        String line = new BufferedReader(new InputStreamReader(client.getInputStream(), StandardCharsets.UTF_8)).readLine();
        if (line == null) return;
        String problem;
        try {
            JSONObject request = new JSONObject(line);
            problem = convert(request.getString("input"), request.getString("output"), request.getString("format"));
        } catch (Exception | LinkageError error) {
            problem = error.toString();
        }
        String reply = "{\"error\":" + JSONObject.quote(problem) + "}\n";
        client.getOutputStream().write(reply.getBytes(StandardCharsets.UTF_8));
    }

    private String convert(String input, String output, String format) throws IOException {
        if (office == null) {
            File data = new File(getFilesDir(), "office");
            File cache = new File(getCacheDir(), "office");
            new File(data, "cache").mkdirs();
            cache.mkdirs();
            // Left by earlier runs, which end by killing the process.
            File[] leftovers = cache.listFiles((folder, name) -> name.startsWith("lu") && name.endsWith(".tmp"));
            if (leftovers != null) for (File leftover : leftovers) delete(leftover);
            unpack("unpack", data);
            useOwnFontCache(new File(data, "etc/fonts/fonts.conf"), cache);
            office = LibreOfficeKit.start(data.getPath(), cache.getPath(), getPackageResourcePath(), getAssets());
            if (office == null) return "LibreOffice could not start.";
        }
        Document document = office.documentLoad(Uri.fromFile(new File(input)).toString());
        if (document == null) return message("The document could not be opened.");
        try {
            return document.saveAs(Uri.fromFile(new File(output)).toString(), format, "") != 0 ? "" : message("The document could not be saved.");
        } finally {
            document.destroy();
        }
    }

    private String message(String fallback) {
        String error = office.getError();
        return error == null || error.isEmpty() ? fallback : error;
    }

    private static void delete(File file) {
        File[] children = file.listFiles();
        if (children != null) for (File child : children) delete(child);
        file.delete();
    }

    private void unpack(String asset, File target) throws IOException {
        String[] children = getAssets().list(asset);
        if (children != null && children.length > 0) {
            if (!target.isDirectory() && !target.mkdirs()) throw new IOException("Cannot create " + target);
            for (String child : children) unpack(asset + "/" + child, new File(target, child));
            return;
        }
        try (InputStream in = getAssets().open(asset)) {
            write(target, readAll(in));
        }
    }

    // The file LibreOffice ships names the folder of its own application.
    private static void useOwnFontCache(File configuration, File cache) throws IOException {
        String text;
        try (InputStream in = new java.io.FileInputStream(configuration)) {
            text = new String(readAll(in), StandardCharsets.UTF_8);
        }
        write(configuration, text.replaceAll("<cachedir>[^<]*</cachedir>", "<cachedir>" + cache + "/fontconfig</cachedir>").getBytes(StandardCharsets.UTF_8));
    }

    private static byte[] readAll(InputStream in) throws IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        byte[] buffer = new byte[1 << 16];
        for (int read; (read = in.read(buffer)) > 0; ) out.write(buffer, 0, read);
        return out.toByteArray();
    }

    private static void write(File file, byte[] data) throws IOException {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(data);
        }
    }
}
