package org.qtproject.qt.android;

import android.app.Activity;
import android.content.Context;
import android.os.Build;
import android.os.SystemClock;
import android.util.Log;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.inputmethod.InputMethodManager;

import java.lang.reflect.Field;

/**
 * Replaces Qt 6.10's QtInputInterface backend on Android 11+ (API >= 30) to avoid
 * QtInputDelegate.showKeyboard() calling controlWindowInsetsAnimation() right before
 * WindowInsetsController.show(ime()), which leaves requestedVisibleTypes stuck or toggling
 * on Android 16/17 (Samsung One UI).
 */
public final class FinilyImeBridge implements QtInputInterface {
    private static final String TAG = "FinilyImeBridge";
    private static final long HIDE_GUARD_MS = 600L;

    private final QtInputDelegate m_delegate;
    private final QtNative.AppStateDetailsListener m_stateListener;
    private Runnable m_pendingShow;
    private View m_pendingShowView;
    private long m_lastShowMs = 0L;
    private boolean m_uninstalled = false;

    private FinilyImeBridge(QtInputDelegate delegate) {
        m_delegate = delegate;
        m_stateListener = new QtNative.AppStateDetailsListener() {
            @Override
            public void onAppStateDetailsChanged(QtNative.ApplicationStateDetails details) {
                if (!m_uninstalled && details != null && details.isStarted)
                    register();
            }
        };
    }

    public static FinilyImeBridge install(Activity activity) {
        if (Build.VERSION.SDK_INT < 30 || !(activity instanceof QtActivityBase))
            return null;
        final QtInputDelegate delegate = extractDelegate(activity);
        if (delegate == null)
            return null;
        final FinilyImeBridge bridge = new FinilyImeBridge(delegate);
        QtNative.registerAppStateListener(bridge.m_stateListener);
        final QtNative.ApplicationStateDetails state = QtNative.getStateDetails();
        if (state != null && state.isStarted)
            bridge.register();
        return bridge;
    }

    private static QtInputDelegate extractDelegate(Activity activity) {
        try {
            final Field field = QtActivityBase.class.getDeclaredField("m_delegate");
            field.setAccessible(true);
            final Object value = field.get(activity);
            if (value instanceof QtActivityDelegateBase) {
                final QtInputDelegate delegate = ((QtActivityDelegateBase) value).getInputDelegate();
                if (delegate != null)
                    return delegate;
            }
            Log.w(TAG, "QtActivityBase.m_delegate did not expose a QtInputDelegate");
        } catch (ReflectiveOperationException e) {
            Log.w(TAG, "Failed to access QtInputDelegate", e);
        }
        return null;
    }

    private void register() {
        if (m_uninstalled || BackendRegister.isNull())
            return;
        BackendRegister.unregisterBackend(QtInputInterface.class);
        BackendRegister.registerBackend(QtInputInterface.class, this);
        Log.i(TAG, "Installed Android 11+ IME bridge");
    }

    public void uninstall() {
        m_uninstalled = true;
        QtNative.unregisterAppStateListener(m_stateListener);
        QtNative.runAction(this::cancelPendingShow);
    }

    private void cancelPendingShow() {
        if (m_pendingShow != null && m_pendingShowView != null)
            m_pendingShowView.removeCallbacks(m_pendingShow);
        m_pendingShow = null;
        m_pendingShowView = null;
    }

    @Override
    public void updateSelection(int selStart, int selEnd, int candidatesStart, int candidatesEnd) {
        m_delegate.updateSelection(selStart, selEnd, candidatesStart, candidatesEnd);
    }

    @Override
    public void showSoftwareKeyboard(final Activity activity, final int x, final int y,
                                     final int width, final int height,
                                     final int inputHints, final int enterKeyType) {
        if (Build.VERSION.SDK_INT < 30) {
            m_delegate.showSoftwareKeyboard(activity, x, y, width, height, inputHints, enterKeyType);
            return;
        }
        if (activity == null)
            return;
        QtNative.runAction(() -> {
            if (m_uninstalled || activity.isFinishing() || activity.isDestroyed())
                return;
            final QtEditText editText = m_delegate.getCurrentQtEditText();
            final InputMethodManager imm =
                    (InputMethodManager) activity.getSystemService(Context.INPUT_METHOD_SERVICE);
            if (editText == null || imm == null)
                return;
            cancelPendingShow();
            editText.setEditTextOptions(enterKeyType, inputHints);
            editText.setLayoutParams(new QtLayout.LayoutParams(width, height, x, y));
            if (!editText.hasFocus())
                editText.requestFocus();
            final Runnable task = () -> {
                m_pendingShow = null;
                m_pendingShowView = null;
                if (m_uninstalled || activity.isFinishing() || activity.isDestroyed())
                    return;
                final QtEditText cur = m_delegate.getCurrentQtEditText();
                if (cur == null)
                    return;
                if (!cur.hasFocus())
                    cur.requestFocus();
                if (cur.m_optionsChanged) {
                    imm.restartInput(cur);
                    cur.m_optionsChanged = false;
                }
                final Window window = activity.getWindow();
                final View decor = window != null ? window.getDecorView() : null;
                final WindowInsets rootInsets = decor != null ? decor.getRootWindowInsets() : null;
                final boolean alreadyVisible = rootInsets != null
                        && rootInsets.isVisible(WindowInsets.Type.ime());
                if (!alreadyVisible) {
                    m_lastShowMs = SystemClock.uptimeMillis();
                    final WindowInsetsController ctrl = window != null ? window.getInsetsController() : null;
                    if (ctrl != null)
                        ctrl.show(WindowInsets.Type.ime());
                    else
                        imm.showSoftInput(cur, 0);
                }
                QtNativeInputConnection.updateCursorPosition();
            };
            m_pendingShow = task;
            m_pendingShowView = editText;
            editText.postDelayed(task, 15L);
        });
    }

    @Override
    public void resetSoftwareKeyboard() {
        m_delegate.resetSoftwareKeyboard();
    }

    @Override
    public void hideSoftwareKeyboard() {
        if (Build.VERSION.SDK_INT < 30) {
            m_delegate.hideSoftwareKeyboard();
            return;
        }
        QtNative.runAction(() -> {
            cancelPendingShow();
            final Activity activity = QtNative.activity();
            final Window window = activity != null ? activity.getWindow() : null;
            final View decor = window != null ? window.getDecorView() : null;
            final WindowInsets rootInsets = decor != null ? decor.getRootWindowInsets() : null;
            final boolean imeVisible = (rootInsets != null && rootInsets.isVisible(WindowInsets.Type.ime()))
                    || m_delegate.isKeyboardVisible();
            final boolean recentlyRequestedShow = m_lastShowMs != 0L
                    && (SystemClock.uptimeMillis() - m_lastShowMs) < HIDE_GUARD_MS;
            if (imeVisible || recentlyRequestedShow) {
                m_lastShowMs = 0L;
                m_delegate.hideSoftwareKeyboard();
            }
        });
    }

    @Override
    public boolean isSoftwareKeyboardVisible() {
        return m_delegate.isSoftwareKeyboardVisible();
    }

    @Override
    public int getSelectionHandleWidth() {
        return m_delegate.getSelectionHandleWidth();
    }

    @Override
    public void updateHandles(int mode, int editX, int editY, int editButtons,
                              int x1, int y1, int x2, int y2, boolean rtl) {
        m_delegate.updateHandles(mode, editX, editY, editButtons, x1, y1, x2, y2, rtl);
    }

    @Override
    public QtInputConnection.QtInputConnectionListener getInputConnectionListener() {
        return m_delegate.getInputConnectionListener();
    }
}
