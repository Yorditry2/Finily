package app.finily;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.pdf.PdfRenderer;
import android.net.Uri;
import android.os.ParcelFileDescriptor;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;

public final class PdfBridge {
    public static final class Page {
        public final double widthPoints;
        public final double heightPoints;
        public final byte[] png;

        Page(double widthPoints, double heightPoints, byte[] png) {
            this.widthPoints = widthPoints;
            this.heightPoints = heightPoints;
            this.png = png;
        }
    }

    private PdfBridge() {}

    public static Page[] render(Context context, String source, double worldWidth, long pixelBudget)
            throws IOException {
        if (context == null || source == null || !(worldWidth > 0.0) || pixelBudget <= 0L)
            throw new IOException("Invalid PDF import parameters");

        Uri uri = source.startsWith("content://") ? Uri.parse(source) : Uri.fromFile(new File(source));
        try (ParcelFileDescriptor descriptor = context.getContentResolver().openFileDescriptor(uri, "r");
             PdfRenderer renderer = new PdfRenderer(descriptor)) {
            final int count = renderer.getPageCount();
            // shortcut: cap Android imports at 1000 pages to bound native renderer memory.
            if (count <= 0 || count > 1000)
                throw new IOException("Unsupported PDF page count");

            Page[] pages = new Page[count];
            final long pageBudget = Math.max(1L, pixelBudget / count);
            for (int index = 0; index < count; ++index) {
                try (PdfRenderer.Page page = renderer.openPage(index)) {
                    final double width = page.getWidth();
                    final double height = page.getHeight();
                    if (width <= 0.0 || height <= 0.0 || Double.isNaN(width) || Double.isNaN(height)
                            || Double.isInfinite(width) || Double.isInfinite(height)) {
                        throw new IOException("Invalid PDF page size");
                    }
                    final double scale = Math.min(
                            2.0 * worldWidth / width,
                            Math.min(2000.0 / Math.max(width, height),
                                    Math.sqrt(pageBudget / (4.0 * width * height))));
                    final int pixelWidth = Math.max(1, (int) Math.ceil(width * scale));
                    final int pixelHeight = Math.max(1, (int) Math.ceil(height * scale));
                    final Bitmap bitmap = Bitmap.createBitmap(pixelWidth, pixelHeight, Bitmap.Config.ARGB_8888);
                    try {
                        bitmap.eraseColor(Color.WHITE);
                        page.render(bitmap, null, null, PdfRenderer.Page.RENDER_MODE_FOR_PRINT);
                        ByteArrayOutputStream output = new ByteArrayOutputStream();
                        if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, output))
                            throw new IOException("Could not encode PDF page");
                        pages[index] = new Page(width, height, output.toByteArray());
                    } finally {
                        bitmap.recycle();
                    }
                }
            }
            return pages;
        }
    }
}
