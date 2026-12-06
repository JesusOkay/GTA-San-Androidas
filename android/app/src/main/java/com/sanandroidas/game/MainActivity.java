package com.sanandroidas.game;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.widget.TextView;

/**
 * Minimal native/Java activity. Loads libma_android_runtime.so and runs the
 * three-state probe (STATE1_ELF / STATE2_LOADED / STATE3_EXECUTED) against
 * the app's own native library directory. Results go to logcat (tag
 * "SanAndroidas") and to the on-screen text.
 */
public class MainActivity extends Activity {
    private static final String TAG = "SanAndroidas";
    private static String sLoadStatus;

    static {
        String status;
        try {
            System.loadLibrary("ma_android_runtime");
            status = "runtime load: OK";
        } catch (UnsatisfiedLinkError e) {
            status = "runtime load: FAIL " + e.getMessage();
        }
        sLoadStatus = status;
        Log.i(TAG, "MA_ANDROID_RUNTIME status=" + status);
    }

    private native String runProbe(String nativeLibraryDir);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        TextView view = new TextView(this);
        view.setTextSize(14);
        String dir = getApplicationInfo().nativeLibraryDir;
        String result;
        try {
            result = runProbe(dir);
        } catch (UnsatisfiedLinkError e) {
            result = "probe: PENDING runtime not loaded: " + e.getMessage();
            Log.i(TAG, "MA_ANDROID_STATE3_EXECUTED status=PENDING runtime missing");
        }
        String text = sLoadStatus + "\nnativeDir=" + dir + "\n" + result;
        view.setText(text);
        setContentView(view);
        Log.i(TAG, "MA_ANDROID_ACTIVITY text=" + text.replace('\n', '|'));
    }
}
