package app.finily;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;

import org.qtproject.qt.android.bindings.QtActivity;

public final class FinilyActivity extends QtActivity {
    private static final String PREFS = "finily_pending_intent";
    private static final String KEY_URI = "uri";
    private static final int STYLUS_BUTTON_MASK =
            MotionEvent.BUTTON_STYLUS_PRIMARY
            | MotionEvent.BUTTON_STYLUS_SECONDARY
            | MotionEvent.BUTTON_SECONDARY
            | MotionEvent.BUTTON_TERTIARY;
    private static final int MAX_PACKETS = 32;
    private static final int MAX_HISTORY = 16;

    private static final class StylusPacket {
        long eventTime = -1L;
        float finalX;
        float finalY;
        float tiltXDeg;
        float tiltYDeg;
        int historyCount;
        final float[] histX = new float[MAX_HISTORY];
        final float[] histY = new float[MAX_HISTORY];
        final float[] histP = new float[MAX_HISTORY];
        final float[] histDt = new float[MAX_HISTORY];
    }

    private static final Object LOCK = new Object();
    private static final StylusPacket[] PACKETS = new StylusPacket[MAX_PACKETS];
    private static int sPacketCursor = 0;
    private static volatile boolean sStylusButtonDown = false;
    private static volatile float sLastTiltXDeg = 0.0f;
    private static volatile float sLastTiltYDeg = 0.0f;

    static {
        for (int i = 0; i < MAX_PACKETS; ++i)
            PACKETS[i] = new StylusPacket();
    }

    @Override
    public void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        storeIntent(this, getIntent());
    }

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        storeIntent(this, intent);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        captureStylusState(ev, false);
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        captureStylusState(ev, true);
        return super.dispatchGenericMotionEvent(ev);
    }

    public static boolean isStylusBarrelDown() {
        return sStylusButtonDown;
    }

    public static float lastTiltXDeg() {
        return sLastTiltXDeg;
    }

    public static float lastTiltYDeg() {
        return sLastTiltYDeg;
    }

    // Devuelve [finalX, finalY, tiltXDeg, tiltYDeg, hx0, hy0, hp0, dt0, ...] si hay histórico;
    // null si no existe paquete para eventTime o no tenía puntos históricos.
    public static float[] takeStylusPacket(long eventTime) {
        synchronized (LOCK) {
            for (int i = 0; i < MAX_PACKETS; ++i) {
                StylusPacket p = PACKETS[i];
                if (p.eventTime == eventTime) {
                    p.eventTime = -1L;
                    if (p.historyCount <= 0)
                        return null;
                    float[] out = new float[4 + p.historyCount * 4];
                    out[0] = p.finalX;
                    out[1] = p.finalY;
                    out[2] = p.tiltXDeg;
                    out[3] = p.tiltYDeg;
                    for (int h = 0; h < p.historyCount; ++h) {
                        final int base = 4 + h * 4;
                        out[base] = p.histX[h];
                        out[base + 1] = p.histY[h];
                        out[base + 2] = p.histP[h];
                        out[base + 3] = p.histDt[h];
                    }
                    return out;
                }
            }
        }
        return null;
    }

    private void captureStylusState(MotionEvent ev, boolean hover) {
        if (ev == null || ev.getPointerCount() <= 0)
            return;
        final int tool = ev.getToolType(0);
        final int action = ev.getActionMasked();
        if (tool != MotionEvent.TOOL_TYPE_STYLUS && tool != MotionEvent.TOOL_TYPE_ERASER) {
            if (!hover && action == MotionEvent.ACTION_DOWN)
                sStylusButtonDown = false;
            return;
        }

        sStylusButtonDown = (ev.getButtonState() & STYLUS_BUTTON_MASK) != 0;

        final float tiltRad = ev.getAxisValue(MotionEvent.AXIS_TILT, 0);
        final float orientRad = ev.getAxisValue(MotionEvent.AXIS_ORIENTATION, 0);
        final float tiltDeg = (float) Math.toDegrees(tiltRad);
        final float tx = clampTilt((float) (tiltDeg * Math.sin(orientRad)));
        final float ty = clampTilt((float) (-tiltDeg * Math.cos(orientRad)));
        sLastTiltXDeg = tx;
        sLastTiltYDeg = ty;

        if (!hover && action == MotionEvent.ACTION_DOWN) {
            try {
                View decor = getWindow() != null ? getWindow().getDecorView() : null;
                if (decor != null)
                    decor.requestUnbufferedDispatch(ev);
            } catch (Throwable ignored) {
            }
        }

        if (!hover && action == MotionEvent.ACTION_MOVE) {
            final int hist = ev.getHistorySize();
            if (hist > 0) {
                synchronized (LOCK) {
                    StylusPacket p = PACKETS[sPacketCursor];
                    sPacketCursor = (sPacketCursor + 1) % MAX_PACKETS;
                    p.eventTime = ev.getEventTime();
                    p.finalX = ev.getX(0);
                    p.finalY = ev.getY(0);
                    p.tiltXDeg = tx;
                    p.tiltYDeg = ty;
                    final int startH = Math.max(0, hist - MAX_HISTORY);
                    final int count = hist - startH;
                    p.historyCount = count;
                    for (int i = 0; i < count; ++i) {
                        final int hi = startH + i;
                        p.histX[i] = ev.getHistoricalX(0, hi);
                        p.histY[i] = ev.getHistoricalY(0, hi);
                        p.histP[i] = ev.getHistoricalPressure(0, hi);
                        p.histDt[i] = (float) Math.max(0L, p.eventTime - ev.getHistoricalEventTime(hi));
                    }
                }
            }
        }
    }

    private static float clampTilt(float deg) {
        if (Float.isNaN(deg) || Float.isInfinite(deg))
            return 0.0f;
        return Math.max(-60.0f, Math.min(60.0f, deg));
    }

    public static String consume(Context context) {
        SharedPreferences preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String uri = preferences.getString(KEY_URI, null);
        if (uri != null)
            preferences.edit().remove(KEY_URI).apply();
        return uri;
    }

    private static void storeIntent(Context context, Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction()) || intent.getData() == null)
            return;
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
                .edit().putString(KEY_URI, intent.getDataString()).apply();
    }
}
