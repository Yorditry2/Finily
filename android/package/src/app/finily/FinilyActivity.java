package app.finily;

import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

import androidx.core.content.FileProvider;

import java.io.File;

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

    private final Handler m_handler = new Handler(Looper.getMainLooper());
    private final int[] m_origin = new int[2];
    private boolean m_penDown = false;
    // Al apoyar la punta, Android avisa antes de que «salió» del aire: se espera un poco.
    private final Runnable m_away = () -> send(PEN_AWAY, false, 0, 0, 0f, 0f, 0f, 0f, 0f);

    static native boolean penReady();
    static native void penEvent(int phase, boolean eraser, int buttons, long time,
                                float x, float y, float pressure, float tilt, float orientation);

    @Override
    public void onCreate(Bundle state) {
        // Qt no puede recuperar una actividad destruida: se abre de cero y Finily carga lo guardado.
        super.onCreate(null);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent e) {
        final int index = penIndex(e);
        if ((index >= 0 || m_penDown) && ready()) {
            handlePen(e, Math.max(index, 0));
            return true;
        }
        return super.dispatchTouchEvent(e);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        final boolean hover = action == MotionEvent.ACTION_HOVER_ENTER
                || action == MotionEvent.ACTION_HOVER_MOVE || action == MotionEvent.ACTION_HOVER_EXIT;
        if (hover && penIndex(e) >= 0 && ready()) {
            if (m_penDown)
                return true;
            m_handler.removeCallbacks(m_away);
            if (action == MotionEvent.ACTION_HOVER_EXIT)
                m_handler.postDelayed(m_away, 150);
            else
                sample(PEN_HOVER, e, 0, -1);
            return true;
        }
        return super.dispatchGenericMotionEvent(e);
    }

    private void handlePen(MotionEvent e, int i) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case SPEN_DOWN:
                m_handler.removeCallbacks(m_away);
                // Cada muestra al llegar, sin esperar al siguiente cuadro de pantalla.
                getWindow().getDecorView().requestUnbufferedDispatch(e);
                m_penDown = true;
                sample(PEN_DOWN, e, i, -1);
                break;
            case MotionEvent.ACTION_MOVE:
            case SPEN_MOVE:
                if (!m_penDown)
                    break;
                for (int h = 0; h < e.getHistorySize(); ++h)
                    sample(PEN_MOVE, e, i, h);
                sample(PEN_MOVE, e, i, -1);
                break;
            case MotionEvent.ACTION_POINTER_UP:
                if (e.getActionIndex() != i)
                    break; // se levantó un dedo, no el lápiz
            case MotionEvent.ACTION_UP:
            case SPEN_UP:
                finish(PEN_UP, e, i);
                break;
            case MotionEvent.ACTION_CANCEL:
            case SPEN_CANCEL:
                finish(PEN_CANCEL, e, i);
                break;
            default:
                break;
        }
    }

    private void finish(int phase, MotionEvent e, int i) {
        if (!m_penDown)
            return;
        m_penDown = false;
        sample(phase, e, i, -1);
        m_handler.removeCallbacks(m_away);
        m_handler.postDelayed(m_away, 400); // si el lápiz sigue cerca, el siguiente aviso lo anula
    }

    private static int penIndex(MotionEvent e) {
        for (int i = 0; i < e.getPointerCount(); ++i) {
            final int type = e.getToolType(i);
            if (type == MotionEvent.TOOL_TYPE_STYLUS || type == MotionEvent.TOOL_TYPE_ERASER)
                return i;
        }
        return -1;
    }

    private void sample(int phase, MotionEvent e, int i, int h) {
        final boolean now = h < 0;
        final int state = e.getButtonState();
        int buttons = 0;
        if ((state & (MotionEvent.BUTTON_STYLUS_PRIMARY | MotionEvent.BUTTON_SECONDARY)) != 0)
            buttons |= LOWER;
        if ((state & (MotionEvent.BUTTON_STYLUS_SECONDARY | MotionEvent.BUTTON_TERTIARY)) != 0)
            buttons |= UPPER;
        send(phase, e.getToolType(i) == MotionEvent.TOOL_TYPE_ERASER, buttons,
             now ? e.getEventTime() : e.getHistoricalEventTime(h),
             now ? e.getX(i) : e.getHistoricalX(i, h),
             now ? e.getY(i) : e.getHistoricalY(i, h),
             now ? e.getPressure(i) : e.getHistoricalPressure(i, h),
             now ? e.getAxisValue(MotionEvent.AXIS_TILT, i) : e.getHistoricalAxisValue(MotionEvent.AXIS_TILT, i, h),
             now ? e.getOrientation(i) : e.getHistoricalOrientation(i, h));
    }

    private void send(int phase, boolean eraser, int buttons, long time,
                      float x, float y, float pressure, float tilt, float orientation) {
        final View content = findViewById(android.R.id.content);
        if (content != null)
            content.getLocationInWindow(m_origin);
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

    private static boolean ready() {
        try {
            return penReady();
        } catch (UnsatisfiedLinkError e) {
            return false; // la biblioteca aún se está cargando
        }
    }
}
