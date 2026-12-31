package app.finily;

import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Rect;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.MediaStore;
import android.view.Display;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsAnimation;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import androidx.core.content.FileProvider;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

import org.qtproject.qt.android.bindings.QtActivity;

/**
 * El lápiz va directo a Finily. Qt solo entrega la última posición de cada paquete (las curvas
 * rápidas saldrían con esquinas), no pasa la inclinación y toma un toque cancelado como si
 * siguiera apoyado. Los dedos y el ratón siguen el camino normal de Qt.
 */
public class FinilyActivity extends QtActivity {
    static final int PEN_HOVER = 0, PEN_DOWN = 1, PEN_MOVE = 2, PEN_UP = 3, PEN_CANCEL = 4, PEN_AWAY = 5;

    // Algunos Samsung mandan estos códigos propios cuando el botón del S Pen está pulsado.
    private static final int SPEN_DOWN = 211, SPEN_UP = 212, SPEN_MOVE = 213, SPEN_CANCEL = 214;

    private static final int LOWER = 1, UPPER = 2;

    private static final int PICK_LIBRARY = 0xF1;
    private static final int TAKE_PHOTO = 0xF2;
    private static final int REQ_RECORD_AUDIO = 0xF3;
    private static final int RECOVERY_STARTED = 0, RECOVERY_WRONG_FOLDER = 1, RECOVERY_DONE = 2;
    private static final String STORAGE = "com.android.externalstorage.documents";
    private static final String LIBRARY_ID = "primary:Documents/Finily";

    private final Handler m_handler = new Handler(Looper.getMainLooper());
    private final int[] m_origin = new int[2];
    private View m_contentView;
    private boolean m_penReady = false;
    private boolean m_penDown = false;
    private boolean m_touchForwarded = false;
    private boolean m_swallowUntilUp = false;
    private boolean m_recovering = false;
    private boolean m_immersiveBars = false;
    private boolean m_streamRefreshCap = false;
    private volatile int m_imeBottomInsetPx = 0;
    private int m_lastNotifiedImePx = -1;
    private boolean m_imeVisibleBeforeAnim = false;
    private org.qtproject.qt.android.FinilyImeBridge m_imeBridge;
    private File m_library;
    private File m_pendingPhoto;
    private String m_arrived; // archivo que otra app pidió abrir, hasta que la app esté lista
    // Al apoyar la punta, Android avisa antes de que «salió» del aire: se espera un poco.
    private final Runnable m_away = () -> {
        refreshOrigin();
        sendRaw(PEN_AWAY, false, 0, 0, 0f, 0f, 0f, 0f, 0f);
    };

    static native boolean penReady();
    static native void penEvent(int phase, boolean eraser, int buttons, long time,
                                float x, float y, float pressure, float tilt, float orientation);
    static native void recovery(int phase, int notebooks, int failed);
    static native void photoTaken(String path);
    static native void imeInsetChanged(int bottomPx);
    static native void fileArrived(String uri);

    @Override
    public void onCreate(Bundle state) {
        // Qt no puede recuperar una actividad destruida: se abre de cero y Finily carga lo guardado.
        super.onCreate(null);
        m_imeBridge = org.qtproject.qt.android.FinilyImeBridge.install(this);
        useFastestScreen();
        installImeInsetTracker();
        m_handler.post(this::updateGestureExclusion);
        receiveFile(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        receiveFile(intent);
    }

    // «Abrir con» y «Compartir» desde otra app.
    private void receiveFile(Intent intent) {
        if (intent == null || (intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) != 0)
            return;
        final Uri uri = Intent.ACTION_VIEW.equals(intent.getAction()) ? intent.getData()
                : Intent.ACTION_SEND.equals(intent.getAction()) ? (Uri) intent.getParcelableExtra(Intent.EXTRA_STREAM)
                : null;
        if (uri == null || !ContentResolver.SCHEME_CONTENT.equals(uri.getScheme()))
            return;
        m_arrived = uri.toString();
        setIntent(new Intent(Intent.ACTION_MAIN)); // que no vuelva a entrar si Android rehace la pantalla
        deliverFile();
    }

    private void deliverFile() {
        if (m_arrived == null || isDestroyed())
            return;
        if (!ready()) {
            m_handler.postDelayed(this::deliverFile, 200);
            return;
        }
        fileArrived(m_arrived);
        m_arrived = null;
    }

    public void setImmersiveBars(boolean enabled) {
        m_immersiveBars = enabled;
        m_handler.post(this::applyImmersiveBars);
    }

    public void setScreenPinned(boolean pinned) {
        m_handler.post(() -> {
            try {
                if (pinned)
                    startLockTask();
                else
                    stopLockTask();
            } catch (Throwable ignored) {
            }
        });
    }

    // Oculta las barras del sistema solo cuando el usuario lo activa en Ajustes.
    private void applyImmersiveBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            final WindowInsetsController ctrl = getWindow().getInsetsController();
            if (ctrl != null) {
                if (m_immersiveBars) {
                    ctrl.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                    ctrl.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                } else {
                    ctrl.show(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                }
            }
        }
    }

    // Evita que arrastrar barras pegadas a los bordes dispare el gesto Atrás de Android.
    private void updateGestureExclusion() {
        if (Build.VERSION.SDK_INT < 29)
            return;
        final View decor = getWindow().getDecorView();
        final int w = decor.getWidth();
        final int h = decor.getHeight();
        if (w <= 0 || h <= 0)
            return;
        final float d = getResources().getDisplayMetrics().density;
        final int edgeW = Math.round(48f * d);
        final int maxH = Math.min(h, Math.round(200f * d));
        final int top = Math.max(0, (h - maxH) / 2);
        final List<Rect> rects = new ArrayList<>();
        rects.add(new Rect(0, top, edgeW, top + maxH));
        rects.add(new Rect(Math.max(0, w - edgeW), top, w, top + maxH));
        decor.setSystemGestureExclusionRects(rects);
    }

    public void requestRecordAudioPermission() {
        m_handler.post(() -> {
            final List<String> perms = new ArrayList<>();
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                    != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                perms.add(android.Manifest.permission.RECORD_AUDIO);
            }
            if (Build.VERSION.SDK_INT >= 33
                    && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                    != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                perms.add(android.Manifest.permission.POST_NOTIFICATIONS);
            }
            if (!perms.isEmpty()) {
                requestPermissions(perms.toArray(new String[0]), REQ_RECORD_AUDIO);
            }
        });
    }

    private void notifyImeInset(int bottomPx) {
        final int clamped = Math.max(0, bottomPx);
        m_imeBottomInsetPx = clamped;
        if (ready() && clamped != m_lastNotifiedImePx) {
            m_lastNotifiedImePx = clamped;
            imeInsetChanged(clamped);
        }
    }

    private void installImeInsetTracker() {
        if (Build.VERSION.SDK_INT < 30)
            return;
        final View decor = getWindow().getDecorView();
        decor.setWindowInsetsAnimationCallback(
                new WindowInsetsAnimation.Callback(WindowInsetsAnimation.Callback.DISPATCH_MODE_CONTINUE_ON_SUBTREE) {
                    @Override
                    public void onPrepare(WindowInsetsAnimation animation) {
                        if ((animation.getTypeMask() & WindowInsets.Type.ime()) != 0) {
                            final WindowInsets root = decor.getRootWindowInsets();
                            m_imeVisibleBeforeAnim = root != null && root.isVisible(WindowInsets.Type.ime());
                        }
                    }

                    @Override
                    public WindowInsetsAnimation.Bounds onStart(
                            WindowInsetsAnimation animation, WindowInsetsAnimation.Bounds bounds) {
                        if ((animation.getTypeMask() & WindowInsets.Type.ime()) != 0 && !m_imeVisibleBeforeAnim)
                            notifyImeInset(bounds.getUpperBound().bottom);
                        return bounds;
                    }

                    @Override
                    public WindowInsets onProgress(WindowInsets insets, List<WindowInsetsAnimation> running) {
                        m_imeBottomInsetPx = insets.isVisible(WindowInsets.Type.ime())
                                ? Math.max(0, insets.getInsets(WindowInsets.Type.ime()).bottom)
                                : 0;
                        return insets;
                    }

                    @Override
                    public void onEnd(WindowInsetsAnimation animation) {
                        updateImeInsetOnUiThread();
                        if (m_immersiveBars && m_imeBottomInsetPx == 0)
                            applyImmersiveBars();
                    }
                });
    }

    private void updateImeInsetOnUiThread() {
        final View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) {
            final WindowInsets root = decor.getRootWindowInsets();
            if (root != null) {
                notifyImeInset(root.isVisible(WindowInsets.Type.ime())
                        ? Math.max(0, root.getInsets(WindowInsets.Type.ime()).bottom)
                        : 0);
                return;
            }
        }
        final Rect visible = new Rect();
        decor.getWindowVisibleDisplayFrame(visible);
        final int rootH = decor.getHeight();
        final int diff = rootH - visible.bottom;
        notifyImeInset((rootH > 0 && diff > rootH * 0.15f) ? diff : 0);
    }

    public void refreshImeInset() {
        m_handler.post(this::updateImeInsetOnUiThread);
    }

    public int imeBottomInsetPx() {
        final int current = m_imeBottomInsetPx;
        if (current == 0)
            refreshImeInset();
        return current;
    }

    private void cancelForwardedTouch(MotionEvent e) {
        if (!m_touchForwarded)
            return;
        final MotionEvent cancel = MotionEvent.obtain(
                e.getDownTime(), e.getEventTime(), MotionEvent.ACTION_CANCEL, e.getX(), e.getY(), 0);
        super.dispatchTouchEvent(cancel);
        cancel.recycle();
        m_touchForwarded = false;
    }

    // Muchas tabletas (Xiaomi, Samsung) dejan las apps a 60 Hz si no piden más: mover la hoja se vería a saltos.
    // En modo transmisión (Meet/Zoom) se pide ~60 Hz para cadencia exacta 2:1 con capturas a 30 FPS.
    public void setStreamRefreshCap(boolean cap60) {
        m_streamRefreshCap = cap60;
        m_handler.post(this::applyDisplayRefreshMode);
    }

    private void useFastestScreen() {
        applyDisplayRefreshMode();
    }

    private void applyDisplayRefreshMode() {
        final Display display = getWindowManager().getDefaultDisplay();
        if (display == null)
            return;
        final Display.Mode now = display.getMode();
        Display.Mode best = now;
        for (Display.Mode mode : display.getSupportedModes()) {
            if (mode.getPhysicalWidth() != now.getPhysicalWidth()
                || mode.getPhysicalHeight() != now.getPhysicalHeight())
                continue;
            if (m_streamRefreshCap) {
                final float bestDiff = Math.abs(best.getRefreshRate() - 60.0f);
                final float candDiff = Math.abs(mode.getRefreshRate() - 60.0f);
                if (candDiff < bestDiff - 0.1f
                    || (Math.abs(candDiff - bestDiff) <= 0.1f
                        && mode.getRefreshRate() < best.getRefreshRate())) {
                    best = mode;
                }
            } else if (mode.getRefreshRate() > best.getRefreshRate()) {
                best = mode;
            }
        }
        final WindowManager.LayoutParams params = getWindow().getAttributes();
        if (params.preferredDisplayModeId != best.getModeId()) {
            params.preferredDisplayModeId = best.getModeId();
            getWindow().setAttributes(params);
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        final int index = penIndex(e);
        if (index < 0 && action == MotionEvent.ACTION_DOWN) {
            m_swallowUntilUp = false;
            m_penDown = false;
        }
        if ((index >= 0 || m_penDown) && ready()) {
            m_swallowUntilUp = false;
            cancelForwardedTouch(e);
            handlePen(e, Math.max(index, 0));
            return true;
        }
        if (m_swallowUntilUp) {
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL)
                m_swallowUntilUp = false;
            return true;
        }
        m_touchForwarded = (action != MotionEvent.ACTION_UP && action != MotionEvent.ACTION_CANCEL);
        return super.dispatchTouchEvent(e);
    }

    @Override
    protected void onPause() {
        m_swallowUntilUp = false;
        m_touchForwarded = false;
        notifyImeInset(0);
        if (m_penDown) {
            m_penDown = false;
            m_handler.removeCallbacks(m_away);
            if (m_penReady) {
                refreshOrigin();
                sendRaw(PEN_CANCEL, false, 0, 0, 0f, 0f, 0f, 0f, 0f);
                sendRaw(PEN_AWAY, false, 0, 0, 0f, 0f, 0f, 0f, 0f);
            }
        }
        super.onPause();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) {
            m_swallowUntilUp = false;
            m_touchForwarded = false;
        } else {
            refreshImeInset();
            applyImmersiveBars();
            updateGestureExclusion();
        }
    }

    @Override
    protected void onDestroy() {
        if (m_imeBridge != null) {
            m_imeBridge.uninstall();
            m_imeBridge = null;
        }
        m_penReady = false;
        m_contentView = null;
        super.onDestroy();
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        final boolean hover = action == MotionEvent.ACTION_HOVER_ENTER
                || action == MotionEvent.ACTION_HOVER_MOVE || action == MotionEvent.ACTION_HOVER_EXIT;
        final int idx = hover ? penIndex(e) : -1;
        if (idx >= 0 && ready()) {
            if (m_penDown)
                return true;
            m_handler.removeCallbacks(m_away);
            if (action == MotionEvent.ACTION_HOVER_EXIT) {
                m_handler.postDelayed(m_away, 150);
            } else {
                refreshOrigin();
                final boolean eraser = e.getToolType(idx) == MotionEvent.TOOL_TYPE_ERASER;
                final int buttons = penButtons(e);
                sendSample(PEN_HOVER, eraser, buttons, e, idx, -1);
            }
            return true;
        }
        return super.dispatchGenericMotionEvent(e);
    }

    private void handlePen(MotionEvent e, int i) {
        final boolean eraser = e.getToolType(i) == MotionEvent.TOOL_TYPE_ERASER;
        final int buttons = penButtons(e);
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_POINTER_DOWN:
                if (e.getActionIndex() != i)
                    break;
            case MotionEvent.ACTION_DOWN:
            case SPEN_DOWN:
                m_handler.removeCallbacks(m_away);
                // Cada muestra al llegar, sin esperar al siguiente cuadro de pantalla.
                getWindow().getDecorView().requestUnbufferedDispatch(e);
                m_penDown = true;
                refreshOrigin();
                sendSample(PEN_DOWN, eraser, buttons, e, i, -1);
                break;
            case MotionEvent.ACTION_MOVE:
            case SPEN_MOVE:
                if (!m_penDown)
                    break;
                refreshOrigin();
                final int historySize = e.getHistorySize();
                for (int h = 0; h < historySize; ++h)
                    sendSample(PEN_MOVE, eraser, buttons, e, i, h);
                sendSample(PEN_MOVE, eraser, buttons, e, i, -1);
                break;
            case MotionEvent.ACTION_POINTER_UP:
                if (e.getActionIndex() != i)
                    break; // se levantó un dedo, no el lápiz
                finish(PEN_UP, eraser, buttons, e, i);
                if (e.getPointerCount() > 1)
                    m_swallowUntilUp = true;
                break;
            case MotionEvent.ACTION_UP:
            case SPEN_UP:
                finish(PEN_UP, eraser, buttons, e, i);
                break;
            case MotionEvent.ACTION_CANCEL:
            case SPEN_CANCEL:
                finish(PEN_CANCEL, eraser, buttons, e, i);
                break;
            default:
                break;
        }
    }

    private void finish(int phase, boolean eraser, int buttons, MotionEvent e, int i) {
        if (!m_penDown)
            return;
        m_penDown = false;
        refreshOrigin();
        sendSample(phase, eraser, buttons, e, i, -1);
        m_handler.removeCallbacks(m_away);
        m_handler.postDelayed(m_away, 300); // si el lápiz sigue cerca, el siguiente aviso lo anula
    }

    private static int penButtons(MotionEvent e) {
        final int state = e.getButtonState();
        int buttons = 0;
        if ((state & (MotionEvent.BUTTON_STYLUS_PRIMARY | MotionEvent.BUTTON_SECONDARY)) != 0)
            buttons |= LOWER;
        if ((state & (MotionEvent.BUTTON_STYLUS_SECONDARY | MotionEvent.BUTTON_TERTIARY)) != 0)
            buttons |= UPPER;
        return buttons;
    }

    private void refreshOrigin() {
        if (m_contentView == null || !m_contentView.isAttachedToWindow())
            m_contentView = findViewById(android.R.id.content);
        if (m_contentView != null)
            m_contentView.getLocationInWindow(m_origin);
    }

    private static int penIndex(MotionEvent e) {
        for (int i = 0; i < e.getPointerCount(); ++i) {
            final int type = e.getToolType(i);
            if (type == MotionEvent.TOOL_TYPE_STYLUS || type == MotionEvent.TOOL_TYPE_ERASER)
                return i;
        }
        return -1;
    }

    private void sendSample(int phase, boolean eraser, int buttons, MotionEvent e, int i, int h) {
        final boolean now = h < 0;
        sendRaw(phase, eraser, buttons,
                now ? e.getEventTime() : e.getHistoricalEventTime(h),
                now ? e.getX(i) : e.getHistoricalX(i, h),
                now ? e.getY(i) : e.getHistoricalY(i, h),
                now ? e.getPressure(i) : e.getHistoricalPressure(i, h),
                now ? e.getAxisValue(MotionEvent.AXIS_TILT, i) : e.getHistoricalAxisValue(MotionEvent.AXIS_TILT, i, h),
                now ? e.getOrientation(i) : e.getHistoricalOrientation(i, h));
    }

    private void sendRaw(int phase, boolean eraser, int buttons, long time,
                         float x, float y, float pressure, float tilt, float orientation) {
        penEvent(phase, eraser, buttons, time != 0 ? time : android.os.SystemClock.uptimeMillis(),
                 x - m_origin[0], y - m_origin[1], pressure, tilt, orientation);
    }

    // La firma y la versión las comprueba Android; antes de abrirlo, el usuario confirma.
    public boolean installPackage(String path) {
        try {
            final Uri apk = FileProvider.getUriForFile(this, getPackageName() + ".qtprovider", new File(path));
            startActivity(new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(apk, "application/vnd.android.package-archive")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            return true;
        } catch (ActivityNotFoundException | IllegalArgumentException e) {
            return false;
        }
    }

    // Tras reinstalar, Android ya no deja que la app lea sus archivos de antes: con el permiso sobre la carpeta
    // se rehace cada uno, que así vuelve a ser suyo.
    public void recoverLibrary(String library) {
        if (m_recovering)
            return;
        m_library = new File(library);
        final Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                .putExtra(DocumentsContract.EXTRA_INITIAL_URI, DocumentsContract.buildDocumentUri(STORAGE, LIBRARY_ID));
        try {
            startActivityForResult(pick, PICK_LIBRARY);
        } catch (ActivityNotFoundException e) {
            recovery(RECOVERY_WRONG_FOLDER, 0, 0);
        }
    }

    // Abre la cámara del sistema y guarda la foto en caché externa para insertarla en la hoja.
    public boolean takePhoto() {
        File base = getExternalCacheDir();
        if (base == null)
            base = getFilesDir();
        final File dir = new File(base, "camera");
        dir.mkdirs();
        final File out = new File(dir, "photo_" + System.currentTimeMillis() + ".jpg");
        try {
            final Uri uri = FileProvider.getUriForFile(this, getPackageName() + ".qtprovider", out);
            final Intent cam = new Intent(MediaStore.ACTION_IMAGE_CAPTURE);
            cam.putExtra(MediaStore.EXTRA_OUTPUT, uri);
            cam.setClipData(ClipData.newRawUri("", uri));
            cam.addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION | Intent.FLAG_GRANT_READ_URI_PERMISSION);
            m_pendingPhoto = out;
            startActivityForResult(cam, TAKE_PHOTO);
            return true;
        } catch (ActivityNotFoundException | IllegalArgumentException | SecurityException e) {
            m_pendingPhoto = null;
            return false;
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (request == TAKE_PHOTO) {
            final File taken = m_pendingPhoto;
            m_pendingPhoto = null;
            if (result == RESULT_OK && taken != null && taken.exists() && taken.length() > 0)
                photoTaken(taken.getAbsolutePath());
            else if (taken != null)
                taken.delete();
            return;
        }
        if (request != PICK_LIBRARY) {
            super.onActivityResult(request, result, data);
            return;
        }
        if (result != RESULT_OK || data == null || data.getData() == null || m_library == null)
            return;
        final Uri tree = data.getData();
        final String picked = DocumentsContract.getTreeDocumentId(tree);
        if (!STORAGE.equals(tree.getAuthority())
                || !(LIBRARY_ID.equals(picked) || LIBRARY_ID.startsWith(picked + "/"))) {
            recovery(RECOVERY_WRONG_FOLDER, 0, 0);
            return;
        }
        m_recovering = true;
        recovery(RECOVERY_STARTED, 0, 0);
        new Thread(() -> {
            final int[] counts = new int[2];
            recoverFolder(tree, LIBRARY_ID, m_library, true, counts);
            m_handler.post(() -> {
                m_recovering = false;
                recovery(RECOVERY_DONE, counts[0], counts[1]);
            });
        }).start();
    }

    private static final class Item {
        String id, name;
        boolean folder;
        long modified;
    }

    private void recoverFolder(Uri tree, String id, File dir, boolean count, int[] result) {
        final List<Item> items = new ArrayList<>();
        final String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
                                  Document.COLUMN_MIME_TYPE, Document.COLUMN_LAST_MODIFIED};
        try (Cursor c = getContentResolver().query(
                DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), columns, null, null, null)) {
            while (c != null && c.moveToNext()) {
                final Item item = new Item();
                item.id = c.getString(0);
                item.name = c.getString(1);
                item.folder = Document.MIME_TYPE_DIR.equals(c.getString(2));
                item.modified = c.getLong(3);
                items.add(item);
            }
        } catch (RuntimeException e) {
            result[1]++;
            return;
        }
        for (Item item : items) {
            final File target = new File(dir, item.name);
            if (item.folder) {
                target.mkdirs();
                recoverFolder(tree, item.id, target, count && !item.name.startsWith("."), result);
            } else if ((item.name.endsWith(".finily") || item.name.startsWith(".finily-")) && !readable(target)) {
                if (!recoverFile(DocumentsContract.buildDocumentUriUsingTree(tree, item.id), target, item.modified))
                    result[1]++;
                else if (count && !item.name.startsWith("."))
                    result[0]++;
            }
        }
    }

    // El original solo se borra con la copia ya completa en el disco; si algo se corta después, la copia queda a la vista.
    private boolean recoverFile(Uri source, File target, long modified) {
        final ContentResolver resolver = getContentResolver();
        final String name = target.getName();
        final String base = name.endsWith(".finily") ? name.substring(0, name.length() - 7) : name;
        File copy = new File(target.getParentFile(), base + " (recuperado).finily");
        for (int n = 2; copy.exists(); ++n)
            copy = new File(target.getParentFile(), base + " (recuperado " + n + ").finily");
        try (ParcelFileDescriptor from = resolver.openFileDescriptor(source, "r");
             FileInputStream in = new FileInputStream(from.getFileDescriptor());
             FileOutputStream out = new FileOutputStream(copy)) {
            final byte[] block = new byte[1 << 16];
            long total = 0;
            for (int n; (n = in.read(block)) > 0; total += n)
                out.write(block, 0, n);
            out.getFD().sync();
            if (total != from.getStatSize())
                throw new IOException("copia incompleta");
        } catch (IOException | RuntimeException e) {
            copy.delete();
            return false;
        }
        copy.setLastModified(modified);
        try {
            return DocumentsContract.deleteDocument(resolver, source) && copy.renameTo(target);
        } catch (IOException | RuntimeException e) {
            return false;
        }
    }

    private static boolean readable(File file) {
        try (FileInputStream in = new FileInputStream(file)) {
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private boolean ready() {
        if (m_penReady)
            return true;
        try {
            m_penReady = penReady();
            return m_penReady;
        } catch (UnsatisfiedLinkError e) {
            return false; // la biblioteca aún se está cargando
        }
    }
}
