package io.github.victorhmrod.mediasuite;

import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.pdf.PdfRenderer;
import android.os.ParcelFileDescriptor;

import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;

/**
 * Stands in for pdftoppm with Android's own PDF renderer. suite/android_tools.py runs it with
 * app_process, so the converter starts it like the desktop tool: [-png|-jpeg] [-singlefile] -r dpi
 * [-f first] [-l last] input prefix. Without -singlefile it writes prefix-<page>.png for each page, like the desktop tool.
 */
public final class PdfToImage {
    private PdfToImage() {}

    public static void main(String[] args) {
        int status = 1;
        try {
            render(args);
            status = 0;
        } catch (Throwable error) {
            System.err.println("Could not render the PDF page: " + error);
        }
        System.err.flush();
        System.exit(status);
    }

    private static void render(String[] args) throws Exception {
        boolean jpeg = false;
        int dpi = 150;
        boolean single = false;
        int first = 1;
        int last = Integer.MAX_VALUE;
        String input = null;
        String prefix = null;
        for (int i = 0; i < args.length; ++i) {
            switch (args[i]) {
                case "-jpeg": jpeg = true; break;
                case "-png": break;
                case "-singlefile": single = true; break;
                case "-r": dpi = Integer.parseInt(args[++i]); break;
                case "-f": first = Integer.parseInt(args[++i]); break;
                case "-l": last = Integer.parseInt(args[++i]); break;
                default:
                    if (input == null) input = args[i];
                    else prefix = args[i];
            }
        }
        if (input == null || prefix == null) throw new IllegalArgumentException("missing file names");
        try (ParcelFileDescriptor file = ParcelFileDescriptor.open(new File(input), ParcelFileDescriptor.MODE_READ_ONLY);
             PdfRenderer renderer = new PdfRenderer(file)) {
            int count = renderer.getPageCount();
            String number = "-%0" + String.valueOf(count).length() + "d";
            last = single ? first : Math.min(last, count);
            for (int page = first; page <= last; ++page) {
                renderPage(renderer, page, dpi, jpeg, prefix + (single ? "" : String.format(java.util.Locale.ROOT, number, page)));
            }
        }
    }

    private static void renderPage(PdfRenderer renderer, int page, int dpi, boolean jpeg, String target) throws Exception {
        try (PdfRenderer.Page source = renderer.openPage(page - 1)) {
            float scale = dpi / 72f;
            Bitmap bitmap = Bitmap.createBitmap(Math.max(1, Math.round(source.getWidth() * scale)),
                    Math.max(1, Math.round(source.getHeight() * scale)), Bitmap.Config.ARGB_8888);
            bitmap.eraseColor(Color.WHITE);
            Matrix matrix = new Matrix();
            matrix.setScale(scale, scale);
            source.render(bitmap, null, matrix, PdfRenderer.Page.RENDER_MODE_FOR_PRINT);
            try (OutputStream out = new FileOutputStream(target + (jpeg ? ".jpg" : ".png"))) {
                bitmap.compress(jpeg ? Bitmap.CompressFormat.JPEG : Bitmap.CompressFormat.PNG, 90, out);
            }
            bitmap.recycle();
        }
    }
}
