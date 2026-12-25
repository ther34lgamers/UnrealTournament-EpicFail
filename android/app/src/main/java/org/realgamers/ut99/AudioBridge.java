package org.realgamers.ut99;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * Sound for the glibc engine process. The engine's ALAudio driver runs OpenAL Soft inside that process, which cannot use Android's audio APIs;
 * so OpenAL Soft's "wave" backend is pointed at a named pipe (a WAV header, then 16-bit PCM written in real time), and this class reads the pipe
 * and plays the samples through an AudioTrack. prepare() creates the pipe and the OpenAL config; the environment for the engine is in env().
 */
final class AudioBridge {
    private static final String TAG = "UTAUDIO";
    private final File dir, fifo;
    private volatile boolean running = true, muted;
    private Thread thread;

    AudioBridge(File filesDir) { dir = new File(filesDir, "audio"); fifo = new File(dir, "out.wav"); }

    /** Create the pipe and config; returns the environment variables the engine process needs. */
    java.util.Map<String, String> prepare() throws Exception {
        dir.mkdirs(); fifo.delete(); Os.mkfifo(fifo.getPath(), 0600);
        File conf = new File(dir, "alsoft.conf");
        String text = "[general]\ndrivers=wave\nfrequency=48000\nchannels=stereo\nsample-type=int16\nperiod_size=1024\nperiods=3\n[wave]\nfile=" + fifo.getPath() + "\n";
        try (FileOutputStream o = new FileOutputStream(conf)) { o.write(text.getBytes(StandardCharsets.UTF_8)); }
        java.util.Map<String, String> env = new java.util.HashMap<>();
        env.put("ALSOFT_CONF", conf.getPath()); env.put("ALSOFT_DRIVERS", "wave");
        return env;
    }

    void start() {
        thread = new Thread(this::run, "ut-audio"); thread.setDaemon(true); thread.start();
    }

    /** Muted, the samples are still read from the pipe (the engine's mixer must never block on it) but not played. */
    void setMuted(boolean m) { muted = m; }

    void stop() {
        running = false;
        new Thread(() -> { try { new FileOutputStream(fifo).close(); } catch (IOException e) { /* unblocks a reader still waiting for the engine */ } }).start();
    }

    private static int le32(byte[] b, int o) { return (b[o] & 255) | (b[o + 1] & 255) << 8 | (b[o + 2] & 255) << 16 | (b[o + 3] & 255) << 24; }
    private static int le16(byte[] b, int o) { return (b[o] & 255) | (b[o + 1] & 255) << 8; }

    private static void readFully(InputStream in, byte[] b, int n) throws IOException {
        for (int got = 0; got < n; ) { int k = in.read(b, got, n - got); if (k < 0) throw new IOException("pipe closed"); got += k; }
    }

    private void run() {
        AudioTrack track = null;
        try (InputStream in = new FileInputStream(fifo)) {                    // blocks until the engine opens its end
            byte[] h = new byte[12]; readFully(in, h, 12);
            int channels = 2, rate = 48000, bits = 16;
            for (;;) {                                                        // chunks up to "data"
                byte[] c = new byte[8]; readFully(in, c, 8); String id = new String(c, 0, 4, StandardCharsets.ISO_8859_1); int size = le32(c, 4);
                if (id.equals("data")) break;
                byte[] body = new byte[(size + 1) & ~1]; readFully(in, body, body.length);
                if (id.equals("fmt ")) { channels = le16(body, 2); rate = le32(body, 4); bits = le16(body, 14); }
            }
            Log.i(TAG, "stream " + rate + " Hz, " + channels + " ch, " + bits + " bit");
            int mask = channels == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
            int min = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT);
            track = new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate).setChannelMask(mask).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                .setBufferSizeInBytes(Math.max(min, (rate / 8) * channels * 2))   // ~125 ms, a whole number of frames
                .setTransferMode(AudioTrack.MODE_STREAM).setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY).build();
            track.play();
            byte[] buf = new byte[8192]; long total = 0, lastLog = 0; int k; boolean paused = false;
            while (running && (k = in.read(buf)) > 0) {
                if (muted != paused) { paused = muted; if (paused) { track.pause(); track.flush(); } else track.play(); Log.i(TAG, paused ? "muted" : "unmuted"); }
                if (!paused) track.write(buf, 0, k); total += k;
                if (total - lastLog > rate * channels * 2L * 10) { lastLog = total; Log.i(TAG, "played " + (total / (rate * channels * 2)) + " s, underruns " + track.getUnderrunCount()); }
            }
            Log.i(TAG, "stream ended after " + total + " bytes");
        } catch (Throwable e) {                                               // sound must never take the game down
            Log.w(TAG, "audio stopped: " + e);
        } finally {
            if (track != null) { try { track.stop(); } catch (IllegalStateException ignored) { } track.release(); }
        }
    }
}
