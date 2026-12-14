package ch.plum.fc3recomp;

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;

/**
 * Persist the small set of native graphics/runtime logcat tags while the game is running.
 * This makes diagnostics recoverable after a device freeze/reboot without ADB.
 */
final class LogcatCapture {
    private static final long MAX_BYTES = 4L * 1024L * 1024L;
    private final File output;
    private volatile boolean stopping;
    private volatile Process process;
    private Thread thread;

    LogcatCapture(File userDir) {
        output = new File(userDir, "dxvk-wsi.log");
    }

    synchronized void start() {
        if (thread != null && thread.isAlive()) return;
        stopping = false;
        thread = new Thread(this::capture, "fc3-logcat-capture");
        thread.setDaemon(true);
        thread.start();
    }

    private void capture() {
        Process p = null;
        try {
            output.getParentFile().mkdirs();
            rotateIfNeeded();
            p = new ProcessBuilder("/system/bin/logcat", "-v", "threadtime",
                    "-s", "DXVK-Android-WSI:D", "D3D9:D", "FC3Recomp:D")
                    .redirectErrorStream(true).start();
            process = p;
            try (BufferedReader reader = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                BufferedWriter writer = new BufferedWriter(new OutputStreamWriter(new FileOutputStream(output, true), StandardCharsets.UTF_8));
                try {
                    writer.write("\\n=== Logcat capture started ===\\n");
                    writer.flush();
                    String line;
                    while (!stopping && (line = reader.readLine()) != null) {
                        writer.write(line);
                        writer.newLine();
                        writer.flush();
                        if (output.length() >= MAX_BYTES) {
                            writer.close();
                            rotateCurrent();
                            writer = new BufferedWriter(new OutputStreamWriter(new FileOutputStream(output, false), StandardCharsets.UTF_8));
                            writer.write("=== capture continued after 4 MiB rotation ===\\n");
                            writer.flush();
                        }
                    }
                } finally {
                    try { writer.close(); } catch (Exception ignored) { }
                }
            }
        } catch (Throwable error) {
            android.util.Log.w("FC3Recomp", "Persistent logcat capture unavailable: " + error);
        } finally {
            process = null;
            if (p != null) p.destroy();
        }
    }

    private void rotateCurrent() {\n        File previous = new File(output.getParentFile(), "dxvk-wsi-previous.log");\n        if (previous.exists()) previous.delete();\n        if (!output.renameTo(previous)) {\n            try { new FileOutputStream(output, false).close(); } catch (Exception ignored) { }\n        }\n    }\n\n    private void rotateIfNeeded() {
        if (output.isFile() && output.length() >= MAX_BYTES) {
            File previous = new File(output.getParentFile(), "dxvk-wsi-previous.log");
            if (previous.exists()) previous.delete();
            output.renameTo(previous);
        }
    }

    synchronized void stop() {
        stopping = true;
        Process p = process;
        if (p != null) p.destroy();
        if (thread != null) {
            thread.interrupt();
            thread = null;
        }
    }
}
