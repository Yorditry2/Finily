package app.finily;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.media.MediaPlayer;
import android.media.MediaRecorder;
import android.media.PlaybackParams;
import android.os.Build;
import android.os.IBinder;
import android.os.SystemClock;
import android.util.Log;

import java.io.File;

// Servicio ligero en primer plano para grabar únicamente voz (64 kbps AAC mono, ~28 MB/h),
// manteniéndose activo aunque se apague la pantalla de la tableta.
public class FinilyAudioService extends Service {
    private static final String TAG = "FinilyAudio";
    private static final String CHANNEL_ID = "finily_audio";
    private static final int NOTIF_ID = 0x41F1;

    private static MediaRecorder s_recorder;
    private static MediaPlayer s_player;
    private static boolean s_recording = false;
    private static boolean s_paused = false;
    private static boolean s_shouldRun = false;
    private static long s_activeMs = 0L;
    private static long s_resumeTickMs = 0L;
    private static float s_speed = 1.0f;
    private static FinilyAudioService s_instance;

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public void onCreate() {
        super.onCreate();
        s_instance = this;
        ensureChannel();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        final Notification notif = buildNotification();
        try {
            if (Build.VERSION.SDK_INT >= 30) {
                startForeground(NOTIF_ID, notif, ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
            } else {
                startForeground(NOTIF_ID, notif);
            }
        } catch (Throwable t) {
            Log.e(TAG, "No se pudo iniciar primer plano de audio", t);
        }
        synchronized (FinilyAudioService.class) {
            if (!s_recording && !s_shouldRun) {
                try {
                    stopForeground(Service.STOP_FOREGROUND_REMOVE);
                } catch (Throwable ignored) {
                }
                stopSelf();
                return START_NOT_STICKY;
            }
        }
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        if (s_instance == this)
            s_instance = null;
        super.onDestroy();
    }

    private void ensureChannel() {
        if (Build.VERSION.SDK_INT >= 26) {
            final NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (nm != null && nm.getNotificationChannel(CHANNEL_ID) == null) {
                final NotificationChannel ch = new NotificationChannel(
                    CHANNEL_ID, "Grabación de clase", NotificationManager.IMPORTANCE_LOW);
                ch.setDescription("Mantiene la grabación de voz activa con la pantalla apagada");
                nm.createNotificationChannel(ch);
            }
        }
    }

    private Notification buildNotification() {
        final Notification.Builder b = Build.VERSION.SDK_INT >= 26
            ? new Notification.Builder(this, CHANNEL_ID)
            : new Notification.Builder(this);
        b.setContentTitle("Finily")
         .setContentText("Grabando clase en segundo plano")
         .setSmallIcon(android.R.drawable.ic_btn_speak_now)
         .setOngoing(true);
        return b.build();
    }

    public static boolean hasRecordPermission(Context ctx) {
        if (ctx == null)
            return false;
        return ctx.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    public static synchronized boolean startRecording(Context ctx, String outputPath) {
        if (ctx == null || outputPath == null || outputPath.isEmpty())
            return false;
        if (!hasRecordPermission(ctx))
            return false;
        stopRecording();
        try {
            final File parent = new File(outputPath).getParentFile();
            if (parent != null && !parent.exists())
                parent.mkdirs();

            final Intent svc = new Intent(ctx, FinilyAudioService.class);
            s_shouldRun = true;
            if (Build.VERSION.SDK_INT >= 26)
                ctx.startForegroundService(svc);
            else
                ctx.startService(svc);

            final MediaRecorder rec = Build.VERSION.SDK_INT >= 31
                ? new MediaRecorder(ctx)
                : new MediaRecorder();
            rec.setAudioSource(MediaRecorder.AudioSource.MIC);
            rec.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4);
            rec.setAudioEncoder(MediaRecorder.AudioEncoder.AAC);
            rec.setAudioChannels(1);
            rec.setAudioSamplingRate(44100);
            rec.setAudioEncodingBitRate(64000);
            rec.setOutputFile(outputPath);
            rec.prepare();
            rec.start();

            s_recorder = rec;
            s_recording = true;
            s_paused = false;
            s_activeMs = 0L;
            s_resumeTickMs = SystemClock.elapsedRealtime();
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "Error iniciando grabación", t);
            stopRecording();
            return false;
        }
    }

    public static synchronized boolean pauseRecording() {
        if (!s_recording || s_paused || s_recorder == null)
            return false;
        try {
            s_recorder.pause();
            s_activeMs += Math.max(0L, SystemClock.elapsedRealtime() - s_resumeTickMs);
            s_paused = true;
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "Error pausando grabación", t);
            return false;
        }
    }

    public static synchronized boolean resumeRecording() {
        if (!s_recording || !s_paused || s_recorder == null)
            return false;
        try {
            s_recorder.resume();
            s_resumeTickMs = SystemClock.elapsedRealtime();
            s_paused = false;
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "Error reanudando grabación", t);
            return false;
        }
    }

    public static synchronized long stopRecording() {
        long duration = elapsedMs();
        if (s_recorder != null) {
            try {
                s_recorder.stop();
            } catch (Throwable ignored) {
            }
            try {
                s_recorder.release();
            } catch (Throwable ignored) {
            }
            s_recorder = null;
        }
        s_recording = false;
        s_paused = false;
        s_shouldRun = false;
        s_activeMs = 0L;
        s_resumeTickMs = 0L;
        if (s_instance != null) {
            try {
                s_instance.stopForeground(Service.STOP_FOREGROUND_REMOVE);
                s_instance.stopSelf();
            } catch (Throwable ignored) {
            }
        }
        return duration;
    }

    public static synchronized boolean isRecording() {
        return s_recording;
    }

    public static synchronized boolean isPaused() {
        return s_recording && s_paused;
    }

    public static synchronized long elapsedMs() {
        if (!s_recording)
            return 0L;
        if (s_paused)
            return s_activeMs;
        return s_activeMs + Math.max(0L, SystemClock.elapsedRealtime() - s_resumeTickMs);
    }

    // ---- Reproducción ligera ----

    public static synchronized boolean startPlayback(String path) {
        stopPlayback();
        try {
            final MediaPlayer mp = new MediaPlayer();
            mp.setDataSource(path);
            mp.prepare();
            if (Build.VERSION.SDK_INT >= 23 && Math.abs(s_speed - 1.0f) > 0.01f) {
                final PlaybackParams pp = mp.getPlaybackParams();
                pp.setSpeed(s_speed);
                mp.setPlaybackParams(pp);
            }
            mp.start();
            s_player = mp;
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "Error reproduciendo audio", t);
            stopPlayback();
            return false;
        }
    }

    public static synchronized void pausePlayback() {
        if (s_player != null && s_player.isPlaying())
            s_player.pause();
    }

    public static synchronized void resumePlayback() {
        if (s_player != null && !s_player.isPlaying())
            s_player.start();
    }

    public static synchronized void seekPlayback(int ms) {
        if (s_player != null)
            s_player.seekTo(Math.max(0, ms));
    }

    public static synchronized void setPlaybackSpeed(float speed) {
        s_speed = Math.max(0.5f, Math.min(2.5f, speed));
        if (s_player != null && Build.VERSION.SDK_INT >= 23) {
            try {
                final PlaybackParams pp = s_player.getPlaybackParams();
                pp.setSpeed(s_speed);
                s_player.setPlaybackParams(pp);
            } catch (Throwable ignored) {
            }
        }
    }

    public static synchronized void stopPlayback() {
        if (s_player != null) {
            try {
                s_player.stop();
            } catch (Throwable ignored) {
            }
            try {
                s_player.release();
            } catch (Throwable ignored) {
            }
            s_player = null;
        }
    }

    public static synchronized boolean isPlaying() {
        try {
            return s_player != null && s_player.isPlaying();
        } catch (Throwable t) {
            return false;
        }
    }

    public static synchronized int playbackPositionMs() {
        try {
            return s_player != null ? s_player.getCurrentPosition() : 0;
        } catch (Throwable t) {
            return 0;
        }
    }

    public static synchronized int playbackDurationMs() {
        try {
            return s_player != null ? s_player.getDuration() : 0;
        } catch (Throwable t) {
            return 0;
        }
    }
}
