package org.hy320f.linuxswitch;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.KeyEvent;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.concurrent.TimeUnit;

/**
 * Makes Linux (A/B slot b) the next start through Android's boot HAL
 * ({@link BootHal}), then restarts.
 *
 * <p>Linux, once up, keeps its slot; its launcher's Power panel switches back
 * (hy320f-mainline tools/hy320f-bootslot). If the restart is refused, the
 * screen says to switch the projector off and on: the next start is Linux
 * either way. Back cancels before the switch.
 */
public final class SwitchActivity extends Activity {
    /** How long the message shows before the switch: time for Back. */
    private static final long DELAY_MS = 3000;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private TextView text;
    private boolean cancelled;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        text = new TextView(this);
        text.setTextSize(32);
        text.setGravity(Gravity.CENTER);
        text.setPadding(96, 96, 96, 96);
        text.setText("Starting Linux…\n\nBack to stay in Android.");
        setContentView(text);
        handler.postDelayed(this::switchToLinux, DELAY_MS);
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_BACK && !cancelled) {
            cancelled = true;
            handler.removeCallbacksAndMessages(null);
            finish();
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }

    private void switchToLinux() {
        if (cancelled) {
            return;
        }
        // This Android has no bootctl program; BootHal talks to the boot HAL
        // in its own runtime, where hidden platform APIs are allowed.
        Result set = run("/system/bin/app_process",
                "-Djava.class.path=" + getApplicationInfo().sourceDir, "/system/bin",
                BootHal.class.getName(), "set-active", "1");
        if (set.code != 0) {
            text.setText("Couldn't switch to Linux.\n\n" + set.output);
            return;
        }
        text.setText("Linux starts next. Restarting…");
        handler.postDelayed(this::restart, 1000);
    }

    private void restart() {
        // init restarts when sys.powerctl is set; without the right to set it
        // nothing happens, and the message stays.
        Result reboot = run("/system/bin/setprop", "sys.powerctl", "reboot");
        handler.postDelayed(
                () -> text.setText("Linux starts next.\n\nSwitch the projector off and on."
                        + (reboot.code == 0 ? "" : "\n\n" + reboot.output)),
                5000);
    }

    /** A program's exit code and its output and errors. */
    private static final class Result {
        final int code;
        final String output;

        Result(int code, String output) {
            this.code = code;
            this.output = output;
        }
    }

    private static Result run(String... argv) {
        try {
            Process process = new ProcessBuilder(argv).redirectErrorStream(true).start();
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            try (InputStream in = process.getInputStream()) {
                byte[] buffer = new byte[4096];
                for (int n; (n = in.read(buffer)) > 0; ) {
                    bytes.write(buffer, 0, n);
                }
            }
            if (!process.waitFor(10, TimeUnit.SECONDS)) {
                process.destroy();
                return new Result(-1, argv[0] + ": timed out\n");
            }
            return new Result(process.exitValue(), bytes.toString("UTF-8"));
        } catch (Exception error) {
            return new Result(-1, argv[0] + ": " + error + "\n");
        }
    }
}
