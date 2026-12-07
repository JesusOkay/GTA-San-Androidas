package com.sanandroidas.game;

import android.app.Activity;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;
import android.view.InputDevice;

/**
 * RUMBLE: phone + gamepad vibration driven by the game's pad shakes.
 *
 * The host consumes CPad::ShakeDur/ShakeFreq every present (rumble_tick) and
 * publishes one packed event per shake through GameActivity.nativeRumble():
 * 0 is no event yet, otherwise [seq:8][duration_ms:16][amplitude:8]. This
 * loop polls it and vibrates once per new seq, so short shakes are never
 * spammed and repeats re-fire. A connected gamepad's motors win when the
 * device reports vibrators (InputDevice.getVibratorManager, API 31+);
 * otherwise the phone vibrates.
 */
public final class Rumble implements Runnable {
    private static final String TAG = "SanAndroidas";
    private static final long POLL_MS = 100;
    private static final Rumble INSTANCE = new Rumble();

    private Activity activity;
    private Handler handler;
    private Vibrator phone;
    private int lastSeq;

    private Rumble() {
    }

    public static void attach(Activity activity) {
        INSTANCE.activity = activity;
        INSTANCE.phone = phoneVibrator(activity);
        // Swallow the state already published: only shakes issued after the
        // (re)created activity starts polling may vibrate.
        INSTANCE.lastSeq = (GameActivity.nativeRumble() >>> 24) & 0xff;
        if (INSTANCE.handler == null) {
            INSTANCE.handler = new Handler(Looper.getMainLooper());
        }
        INSTANCE.handler.removeCallbacks(INSTANCE);
        INSTANCE.handler.post(INSTANCE);
    }

    public static void detach(Activity activity) {
        // Rotation/fold recreates the activity while the game thread runs:
        // only the instance that owns the loop may stop it, so a stale
        // onDestroy never kills the new instance's polling.
        if (INSTANCE.activity != activity) {
            return;
        }
        INSTANCE.handler.removeCallbacks(INSTANCE);
        hush();
        INSTANCE.activity = null;
        INSTANCE.handler = null;
        INSTANCE.phone = null;
    }

    // Silence any in-flight one-shot without stopping the poll loop (pause).
    public static void hush() {
        try {
            if (INSTANCE.phone != null) {
                INSTANCE.phone.cancel();
            }
        } catch (Exception ignored) {
            // Vibrator gone with the activity; nothing to cancel.
        }
        cancelPadVibrators();
    }

    @Override
    public void run() {
        // Everything here runs on the main looper (attach/detach/run), so
        // no atomics: a null activity means detached, stop the loop.
        if (activity == null) {
            return;
        }
        Handler h = handler;
        if (h == null) {
            return;
        }
        int packed = GameActivity.nativeRumble();
        int seq = (packed >>> 24) & 0xff;
        if (seq != lastSeq) {
            lastSeq = seq;
            int ms = (packed >>> 8) & 0xffff;
            int amp = packed & 0xff;
            if (ms > 0 && amp > 0) {
                fire(ms, amp);
            }
        }
        h.postDelayed(this, POLL_MS);
    }

    private void fire(int ms, int amp) {
        int cappedMs = Math.max(1, Math.min(1000, ms));
        int a = Math.max(1, Math.min(255, amp));
        VibrationEffect fx;
        if (phone != null && phone.hasAmplitudeControl()) {
            fx = VibrationEffect.createOneShot(cappedMs, a);
        } else {
            fx = VibrationEffect.createOneShot(cappedMs, VibrationEffect.DEFAULT_AMPLITUDE);
        }
        // A connected gamepad's own motors win; one event drives every
        // device vibrator (left + right), as PC pads have a single strength.
        boolean onPad = Build.VERSION.SDK_INT >= 31 && firePad(fx);
        if (!onPad && phone != null) {
            try {
                phone.vibrate(fx);
            } catch (Exception ignored) {
                // Vibrator service died mid-call; the next shake retries.
            }
        }
        Log.i(TAG, "[RUMBLE] vibrate " + cappedMs + "ms amp=" + a + (onPad ? " (gamepad)" : " (phone)"));
    }

    // First gamepad/joystick vibrator manager that reports vibrators
    // (official controller-haptics path: InputDevice.getVibratorManager,
    // API 31+). Null means fall back to the phone.
    private static VibratorManager padVibratorManager() {
        if (Build.VERSION.SDK_INT < 31) {
            return null;
        }
        int[] ids = InputDevice.getDeviceIds();
        if (ids == null) {
            return null;
        }
        for (int id : ids) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null) {
                continue;
            }
            int s = d.getSources();
            if ((s & (InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK)) == 0) {
                continue;
            }
            try {
                VibratorManager vm = d.getVibratorManager();
                int[] vids = vm.getVibratorIds();
                if (vids != null && vids.length > 0) {
                    return vm;
                }
            } catch (Exception ignored) {
                // Device vanished mid-enumeration; try the next one.
            }
        }
        return null;
    }

    private static boolean firePad(VibrationEffect fx) {
        VibratorManager vm = padVibratorManager();
        if (vm == null) {
            return false;
        }
        try {
            for (int vid : vm.getVibratorIds()) {
                Vibrator v = vm.getVibrator(vid);
                if (v != null) {
                    v.vibrate(fx);
                }
            }
        } catch (Exception ignored) {
            // Device vanished mid-vibration; the next shake retries.
            return false;
        }
        return true;
    }

    private static void cancelPadVibrators() {
        VibratorManager vm = padVibratorManager();
        if (vm == null) {
            return;
        }
        try {
            for (int vid : vm.getVibratorIds()) {
                Vibrator v = vm.getVibrator(vid);
                if (v != null) {
                    v.cancel();
                }
            }
        } catch (Exception ignored) {
            // Device already gone; nothing to cancel.
        }
    }

    private static Vibrator phoneVibrator(Activity activity) {
        if (Build.VERSION.SDK_INT >= 31) {
            VibratorManager vm =
                    (VibratorManager) activity.getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
            if (vm != null) {
                return vm.getDefaultVibrator();
            }
        }
        return (Vibrator) activity.getSystemService(Context.VIBRATOR_SERVICE);
    }
}
