package com.sanandroidas.game;

import android.app.Activity;
import android.content.res.AssetManager;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowMetrics;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Runs the recompiled game: libma_host.so (sa-host built for Android) plus
 * the user's own libgta_sa_native.so, both packaged in this personal APK.
 *
 * Game data is never packaged: tools/android/import-game.sh streams the
 * user's verified PC 1.0 US folder into files/game. Every precondition that
 * fails is reported on screen and in logcat (tag SanAndroidas, MA_GAME lines)
 * instead of starting a host that cannot run.
 */
public class GameActivity extends Activity implements SurfaceHolder.Callback, Runnable {
    private static final String TAG = "SanAndroidas";
    private static final long GAME_THREAD_STACK = 64L << 20;  // host/src/win32/sync.cpp kHostThreadStack

    // PadButton bit order (host/src/input/input_state.hpp).
    private static final int PAD_SOUTH = 0, PAD_EAST = 1, PAD_WEST = 2, PAD_NORTH = 3, PAD_LB = 4, PAD_RB = 5,
            PAD_LT = 6, PAD_RT = 7, PAD_BACK = 8, PAD_START = 9, PAD_LS = 10, PAD_RS = 11, PAD_UP = 12,
            PAD_DOWN = 13, PAD_LEFT = 14, PAD_RIGHT = 15;

    private static native void nativeSetDisplay(int width, int height, float density);
    private static native void nativeSetSurface(Object surface, int width, int height);
    private static native void nativeSetFocus(boolean focused);
    private static native void nativeKey(int keycode, boolean down, boolean repeat);
    private static native void nativeMouseMove(int x, int y);
    private static native void nativeMouseButton(int button, boolean down);
    private static native void nativeMouseWheel(int delta);
    private static native void nativePad(boolean connected, int buttons, float lx, float ly, float rx, float ry);
    // MENU-M0: the Diagnostics submenu persists toggles to this file, and the
    // FPS overlay visibility follows the diagnostics.fps_counter setting.
    private static native void nativeSetSettingsPath(String path);
    private static native boolean nativeFpsCounter();
    // Touch overlay: game thread publishes world-interactive in graphics_tick.
    private static native boolean nativeTouchUi();
    private static native int nativeTouchContext();
    private static native int nativeTouchNpc();
    private static native void nativeSetTouchLayout(boolean active, int width, int height);
    static native int nativeRun(String[] args);
    private static native float nativeFps();
    private static native String nativeRendererLabel();
    private static native int nativeTakeUiRequest();
    // RUMBLE: latest consumed CPad shake (0 = none yet); polled by Rumble.
    static native int nativeRumble();
    private static final int UI_REQUEST_IMPORT_DRIVER = 1;
    private static final int REQUEST_IMPORT_DRIVER = 0x4d41;
    static final int REQUEST_IMPORT_GAME = 0x4d42;
    private int goodFrames;
    private final long createdAtMs = android.os.SystemClock.elapsedRealtime();

    @Override
    protected void onActivityResult(int requestCode, int resultCode, android.content.Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_IMPORT_DRIVER && resultCode == RESULT_OK && data != null && data.getData() != null) {
            String err = DriverManager.importZip(this, data.getData());
            Log.i(TAG, err == null ? "[VKDRIVER] import ok (select it in MODERN > VULKAN DRIVERS; applies at next start)"
                                   : "[VKDRIVER] import rejected: " + err);
            android.widget.Toast.makeText(this, err == null ? "Driver imported. Select it, then restart the game."
                                                            : "Driver rejected: " + err,
                    android.widget.Toast.LENGTH_LONG).show();
        }
        if (requestCode == REQUEST_IMPORT_GAME && resultCode == RESULT_OK && data != null && data.getData() != null) {
            android.net.Uri uri = data.getData();
            try {
                getContentResolver().takePersistableUriPermission(uri,
                        android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (Exception ignored) {
                // One-shot read grant is enough; the worker starts now.
            }
            new Thread(null, new GameImportRunner(this, uri), "sa-game-import").start();
            android.widget.Toast.makeText(this, "Importing game, this takes minutes...", android.widget.Toast.LENGTH_LONG)
                    .show();
        }
    }

    private static Thread sGameThread;
    private int panelW, panelH;

    // Android classic defaults. GTA San Androidas enables SilentPatch, Project2DFX,
    // the widescreen fixes and the trainer by default. The corrupted frames
    // once blamed on them were Adreno's native GLES driver (fixed by ANGLE);
    // optional effects stay off for the classic look and frame time, except
    // the widescreen aspect/FOV and HUD so a 16:9 screen is not a stretched
    // 4:3 picture (round radar, unstretched text).
    // --es args "--set key=value" is appended last, so it can re-enable any.
    private static final String[] CLASSIC_DEFAULTS = {
        "--set", "silentpatch.coloured_zone_names=false",
        "--set", "silentpatch.directional_from_sun=false",
        "--set", "silentpatch.true_invincibility=false",
        "--set", "silentpatch.minimal_hud=false",
        "--set", "silentpatch.sliding_mission_title=false",
        "--set", "silentpatch.sliding_odd_job_text=false",
        // 60 fps default (MODERN drives the in-game Frame Limiter pref from
        // this value: 30/60 switch it on, uncapped switches it off and
        // disables host pacing), with the high-fps physics fixes on.
        "--set", "silentpatch.frame_limit=60",
        "--set", "highfps.wheel_friction=true",
        "--set", "highfps.swimming=true",
        "--set", "widescreen.aspect_fov=true",
        "--set", "widescreen.cutscene_borders=off",
        "--set", "widescreen.cutscene_border_animation=false",
        "--set", "widescreen.hud=true",
        "--set", "widescreen.fullscreen_map=false",
        "--set", "project2dfx.distant_lights=false",
        "--set", "project2dfx.distant_light_shadows=false",
        "--set", "project2dfx.searchlights=false",
        "--set", "project2dfx.shadow_distance=1",
        "--set", "project2dfx.view_distance=0",
        "--set", "project2dfx.draw_distance=1",
        "--set", "project2dfx.detail_distance=1",
        "--set", "project2dfx.distant_traffic=off",
        "--set", "trainer.enabled=false",
    };

    private int padButtons;
    private int padAxisButtons;
    private float lx, ly, rx, ry;

    // TOUCH (on-screen controls): a TouchControls state machine plus a
    // draw-only overlay view in the same root FrameLayout as the fps overlay,
    // so the game/HUD renderers are untouched. The snapshot merges into the
    // same nativePad() path a physical gamepad uses.
    private static final int TOUCH_AUTO = 0, TOUCH_ON = 1, TOUCH_OFF = 2;
    private static final long PAD_HIDE_MS = 5000; // auto hides this long after pad input
    private final TouchControls touch = new TouchControls();
    private TouchOverlayView touchView;
    private int touchMode = TOUCH_AUTO;
    private float touchOpacity = 0.70f;
    private float touchSize = 1.0f;
    private long lastPadMs = 0;
    private boolean touchUiMirror = false;
    private boolean skipHeld = false;
    private boolean menuLeftHeld = false, menuRightHeld = false;
    private boolean touchShown = false;
    private long touchSettingsMtime = -1;
    private int lastTouchLog = -1;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // Load the host before checking game data, so a host that cannot load
        // in an app process (linker namespaces, missing system libraries) is
        // reported even on a phone without an imported game.
        String problem = null;
        if (!new File(getApplicationInfo().nativeLibraryDir, "libma_host.so").isFile()) {
            problem = "HOST_LIB_MISSING (build the APK with MA_ANDROID_HOST_LIB)";
        } else {
            try {
                System.loadLibrary("ma_host");
                Log.i(TAG, "MA_GAME status=HOST_LOADED");
            } catch (UnsatisfiedLinkError e) {
                problem = "HOST_LOAD_FAILED " + e.getMessage();
            }
        }
        if (problem == null) {
            problem = preflight();
        }
        if (problem != null) {
            Log.e(TAG, "MA_GAME status=" + problem);
            android.widget.LinearLayout layout = new android.widget.LinearLayout(this);
            layout.setOrientation(android.widget.LinearLayout.VERTICAL);
            layout.setPadding(48, 48, 48, 48);
            TextView view = new TextView(this);
            view.setTextSize(14);
            view.setText("GTA San Androidas cannot start the game:\n" + problem
                    + "\n\nPick the game .zip on this phone (no PC needed).");
            layout.addView(view);
            if (problem.startsWith("GAME_DATA_MISSING")) {
                android.widget.Button importBtn = new android.widget.Button(this);
                importBtn.setText("Import game ZIP");
                importBtn.setOnClickListener(new GameImportClickListener(this));
                layout.addView(importBtn);
                TextView hint = new TextView(this);
                hint.setTextSize(12);
                hint.setText("Zip your PC 1.0 US game folder, copy the .zip to Downloads, then pick it. It is copied to private storage and verified.");
                layout.addView(hint);
            }
            setContentView(layout);
            return;
        }
        WindowMetrics metrics = getWindowManager().getMaximumWindowMetrics();
        nativeSetDisplay(metrics.getBounds().width(), metrics.getBounds().height(),
                getResources().getDisplayMetrics().density);
        // The game is landscape: its native mode is the panel's long x short side.
        panelW = Math.max(metrics.getBounds().width(), metrics.getBounds().height());
        panelH = Math.min(metrics.getBounds().width(), metrics.getBounds().height());
        SurfaceView surface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        surface.setFocusable(true);
        surface.setFocusableInTouchMode(true);
        FrameLayout root = new FrameLayout(this);
        root.addView(surface);
        root.addView(fpsOverlay(), new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.START));
        // TOUCH: draw-only overlay on top (never clickable: it must not eat
        // the menu taps the mouse bridge handles while it is hidden).
        touchView = new TouchOverlayView(this, touch, fpsView);
        touchView.setVisibility(android.view.View.GONE);
        root.addView(touchView, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));
        setContentView(root);
        surface.requestFocus();
        hideSystemBars();
        // Custom Vulkan driver selection + crash-loop guard (docs/modern DRV):
        // sets MA_VK_DRIVER* env for the native loader before the game starts.
        DriverManager.earlyInit(this);
        // RUMBLE: poll the host shake mirror; independent of the FPS overlay
        // loop so short shakes are caught (100 ms, fires once per new seq).
        Rumble.attach(this);
        startGame();
    }

    // On-screen FPS counter: presented frames per second measured by the
    // renderer, refreshed twice a second. `--es MA_FPS 0` hides it.
    private TextView fpsOverlay() {
        TextView fps = new TextView(this);
        fps.setTextColor(Color.YELLOW);
        fps.setShadowLayer(3f, 1f, 1f, Color.BLACK);
        fps.setTextSize(14);
        fps.setPadding(12, 6, 12, 6);
        fps.setFocusable(false);
        String flag = getIntent().getStringExtra("MA_FPS");
        if ("0".equals(flag)) {
            fps.setVisibility(android.view.View.GONE);
            return fps;
        }
        fpsView = fps;
        fpsHandler.post(this);
        return fps;
    }

    private TextView fpsView;
    private final Handler fpsHandler = new Handler(Looper.getMainLooper());
    private final Runnable touchTicker = new TouchTicker(this);
    private boolean touchTickScheduled = false;

    // Horn hold / siren pulse timing on the stick (TouchControls.tick).
    private void scheduleTouchTick() {
        if (!touchTickScheduled && touch.needsTick(android.os.SystemClock.uptimeMillis())) {
            touchTickScheduled = true;
            fpsHandler.postDelayed(touchTicker, 40);
        }
    }

    void touchTick() {
        touchTickScheduled = false;
        long now = android.os.SystemClock.uptimeMillis();
        if (touch.tick(now)) {
            sendPad();
        }
        scheduleTouchTick();
    }

    @Override
    protected void onDestroy() {
        // MENU-M0: the overlay poll chain holds this activity; drop it so a
        // recreated activity (rotation, fold) does not poll twice or touch a
        // detached view. The game thread keeps running (sGameThread stays).
        fpsHandler.removeCallbacks(this);
        fpsView = null;
        // RUMBLE: stop the shake poll loop (the game thread keeps running).
        Rumble.detach(this);
        super.onDestroy();
    }

    @Override
    public void run() {
        // MENU-M0: the overlay visibility follows diagnostics.fps_counter
        // (game thread writes it, this loop polls it twice a second).
        // MA_FPS=0 (debug/test hook) wins over the menu: the loop never starts.
        if (fpsView == null) {
            return;
        }
        boolean on = nativeFpsCounter();
        fpsView.setVisibility(on ? android.view.View.VISIBLE : android.view.View.GONE);
        float v = nativeFps();
        String api = on && v > 0 ? nativeRendererLabel() : "";
        fpsView.setText(on && v > 0
                ? String.format(java.util.Locale.ROOT, api.isEmpty() ? "%.0f FPS" : "%.0f FPS · %s", v, api)
                : "");
        if (v > 0) {
            goodFrames += (int) (v / 2);  // ~frames presented in this 500 ms tick
            DriverManager.noteGoodFrames(this, goodFrames);
        } else if (android.os.SystemClock.elapsedRealtime() - createdAtMs > 20000) {
            // The fps counter is fed by the GLES renderer only; with the native
            // Vulkan backend surviving 20 s after the driver loaded also proves
            // the custom driver did not crash-loop.
            DriverManager.noteGoodFrames(this, Integer.MAX_VALUE);
        }
        // Native menu requests (e.g. VULKAN DRIVERS -> IMPORT DRIVER).
        if (nativeTakeUiRequest() == UI_REQUEST_IMPORT_DRIVER) {
            DriverManager.openImportPicker(this, REQUEST_IMPORT_DRIVER);
        }
        // TOUCH: poll the host world-interactive mirror (+ settings mtime) on
        // the same tick; the overlay appears/disappears within ~0.5 s of menu
        // transitions.
        touchUiMirror = nativeTouchUi();
        if (touch.setContext(nativeTouchContext())) {
            sendPad();  // context switch drops only controls inactive in the new context
            if (touchView != null) {
                touchView.refresh();
            }
        }
        // TOUCH NPC answers: YES/NO + RECRUIT/DISBAND appear only while the
        // game says an answer applies (graphics_tick mirror).
        if (touch.setNpc(nativeTouchNpc())) {
            sendPad();  // a vanished answer releases its d-pad bit
            if (touchView != null) {
                touchView.refresh();
            }
        }
        updateTouchVisibility();
        fpsHandler.postDelayed(this, 500);
    }

    // TOUCH settings (input.touch_controls/size/opacity) are read live from
    // the same mod-settings.yaml the MODERN menu writes, so menu changes
    // apply without a restart. Missing file/keys = schema defaults.
    private void loadTouchSettings() {
        File f = new File(getFilesDir(), "mod-settings.yaml");
        long mtime = f.isFile() ? f.lastModified() : -1;
        if (mtime == touchSettingsMtime) {
            return;
        }
        touchSettingsMtime = mtime;
        touchMode = TOUCH_AUTO;
        touchSize = 1.0f;
        touchOpacity = 0.70f;
        if (f.isFile()) {
            try (BufferedReader r = new BufferedReader(new FileReader(f))) {
                String line;
                while ((line = r.readLine()) != null) {
                    int eq = line.indexOf('=');
                    if (eq <= 0) {
                        continue;
                    }
                    String key = line.substring(0, eq).trim();
                    String val = line.substring(eq + 1).trim();
                    if (key.equals("input.touch_controls")) {
                        if (val.equals("on")) {
                            touchMode = TOUCH_ON;
                        } else if (val.equals("off")) {
                            touchMode = TOUCH_OFF;
                        }
                    } else if (key.equals("input.touch_size")) {
                        try {
                            float v = Float.parseFloat(val);
                            touchSize = v < 0.75f ? 0.75f : (v > 1.5f ? 1.5f : v);
                        } catch (NumberFormatException ignored) {
                        }
                    } else if (key.equals("input.touch_opacity")) {
                        try {
                            float v = Float.parseFloat(val);
                            touchOpacity = v < 0.25f ? 0.25f : (v > 1.0f ? 1.0f : v);
                        } catch (NumberFormatException ignored) {
                        }
                    }
                }
            } catch (IOException ignored) {
                // unreadable file: keep the defaults for this boot
            }
        }
        touch.configure(Math.max(panelW, 1), Math.max(panelH, 1), touchSize);
        if (touchView != null) {
            touchView.setOpacity(touchOpacity);
        }
    }

    // Whether the overlay is up right now. Hidden when the setting says off,
    // when the world is not interactive (menu/loading, per the host mirror),
    // and in auto mode shortly after physical-gamepad input.
    private boolean updateTouchVisibility() {
        loadTouchSettings();
        int w = touchView != null ? touchView.getWidth() : 0;
        int h = touchView != null ? touchView.getHeight() : 0;
        if (w > 0 && h > 0) {
            touch.configure(w, h, touchSize);
        }
        // Shown in menus too (pad navigation: stick + the buttons the menu
        // reads); hidden on loading screens (boot, save load), where nothing
        // reads the pad (host context bit 6, graphics_tick).
        if (touch.setMenu(!touchUiMirror)) {
            sendPad();  // buttons hidden in menus release their bits
            if (touchView != null) {
                touchView.refresh();
            }
        }
        boolean show = sGameThread != null && touchMode != TOUCH_OFF && !touch.loading()
                && (touchMode == TOUCH_ON || android.os.SystemClock.uptimeMillis() - lastPadMs > PAD_HIDE_MS);
        if (show != touchShown) {
            touchShown = show;
            Log.i(TAG, "[INPUT] touch overlay " + (show ? "shown" : "hidden") + " mode=" + touchMode + " ui="
                    + touchUiMirror);
            if (touchView != null) {
                touchView.setVisibility(show ? android.view.View.VISIBLE : android.view.View.GONE);
            }
            if (!show) {
                // Quest item 4: the FPS counter returns to top-left when the
                // overlay goes away (menu taps, loading screens, pad users).
                if (touchView != null) {
                    touchView.unparkFps();
                }
                touch.reset();
                sendPad();
            } else if (touchView != null) {
                touchView.refresh();
            }
        }
        // Radar placement (host widescreen_hud.cpp): only while the overlay
        // is actually up over gameplay.
        nativeSetTouchLayout(touchShown && touchUiMirror, w, h);
        return touchShown;
    }

    private File gameDir() { return new File(getFilesDir(), "game"); }
    private File dataDir() { return new File(getFilesDir(), "sanandroidas"); }
    private File nativeLib() { return new File(getApplicationInfo().nativeLibraryDir, "libgta_sa_native.so"); }

    private String preflight() {
        if (!nativeLib().isFile()) {
            return "GAME_LIB_MISSING (build the APK with MA_ANDROID_GAME_LIB from your own gta_sa.exe)";
        }
        if (!new File(gameDir(), "gta_sa.exe").isFile()) {
            return "GAME_DATA_MISSING " + gameDir() + " (run tools/android/import-game.sh <your game folder>)";
        }
        try {
            extractAssets("sanandroidas", dataDir());
        } catch (IOException e) {
            return "ASSET_EXTRACT_FAILED " + e.getMessage();
        }
        return null;
    }

    // Copies the GTA San Androidas manifest and mod-settings schema (project files,
    // not game data) from the APK to files/sanandroidas so the host reads them
    // with plain file I/O. Overwritten on every start to follow APK updates.
    private void extractAssets(String path, File target) throws IOException {
        AssetManager assets = getAssets();
        String[] children = assets.list(path);
        if (children == null || children.length == 0) {
            try (InputStream in = assets.open(path); OutputStream out = new FileOutputStream(target)) {
                byte[] buffer = new byte[65536];
                int n;
                while ((n = in.read(buffer)) > 0) {
                    out.write(buffer, 0, n);
                }
            }
            return;
        }
        if (!target.isDirectory() && !target.mkdirs()) {
            throw new IOException("cannot create " + target);
        }
        for (String child : children) {
            extractAssets(path + "/" + child, new File(target, child));
        }
    }

    private void startGame() {
        if (sGameThread != null) {
            return;  // Activity recreated (rotation, fold): the game keeps running.
        }
        List<String> args = new ArrayList<>();
        args.add("--game");
        args.add(gameDir().getPath());
        args.add("--native");
        args.add(nativeLib().getPath());
        // Defaults for the Android build: straight to the game's own loading
        // screen (no logo/title movies). The frame limit comes from
        // CLASSIC_DEFAULTS (60, with the high-fps physics fixes on and an
        // auto-clamp to 30 in schools/minigames; docs/modern/OPTIONS.md).
        args.add("--skip-intro");
        args.add("--set");
        args.add("native.skip_logos=true");
        // Boot at the live panel size (docs/modern RES). This also pins the
        // Display > Resolution list: the game stores its choice as an index
        // into that list in gta_sa.set and re-applies it at boot, so the
        // list must be identical on every launch. The saved choice wins over
        // this default without a restart; `--es args "--resolution WxH"`
        // (appended later) overrides it for one boot.
        if (panelW > 0 && panelH > 0) {
            args.add("--resolution");
            args.add(panelW + "x" + panelH);
        }
        // CLASSIC_DEFAULTS are FIRST-BOOT defaults, not overrides: the host
        // applies every --set after loading mod-settings.yaml (mod_settings.cpp),
        // so injecting them on every launch silently overwrote saved choices
        // (reported by the user for project2dfx.draw_distance). Only inject the
        // keys the saved file does not contain; anything the user saved wins.
        // Explicit --es args "--set k=v" is appended below and still wins.
        File userSettings = new File(getFilesDir(), "mod-settings.yaml");
        Set<String> savedKeys = new HashSet<>();
        if (userSettings.isFile()) {
            try (BufferedReader r = new BufferedReader(new FileReader(userSettings))) {
                String line;
                while ((line = r.readLine()) != null) {
                    int eq = line.indexOf('=');
                    if (eq > 0) savedKeys.add(line.substring(0, eq).trim());
                }
            } catch (IOException ignored) {
                // unreadable file: keep the classic defaults for this boot
            }
        }
        for (int i = 0; i < CLASSIC_DEFAULTS.length; i += 2) {
            String kv = CLASSIC_DEFAULTS[i + 1];
            String key = kv.substring(0, kv.indexOf('='));
            if (savedKeys.contains(key)) continue;
            args.add(CLASSIC_DEFAULTS[i]);
            args.add(kv);
        }
        File manifest = new File(dataDir(), "manifest");
        if (manifest.isDirectory()) {
            args.add("--manifest");
            args.add(manifest.getPath());
        }
        File schema = new File(dataDir(), "mods/settings.yaml");
        if (schema.isFile()) {
            args.add("--settings-schema");
            args.add(schema.getPath());
            args.add("--settings");
            args.add(new File(getFilesDir(), "mod-settings.yaml").getPath());
        }
        // MENU-M0: registers the same file for the in-game menu saver, which
        // persists Diagnostics toggles without going through argv.
        nativeSetSettingsPath(new File(getFilesDir(), "mod-settings.yaml").getPath());
        // Debug/test hook: adb shell am start ... --es args "--capture-frames 1,60 ..."
        // appends sa-host options (split on spaces) without rebuilding the APK.
        String extra = getIntent().getStringExtra("args");
        if (extra != null && !extra.trim().isEmpty()) {
            for (String a : extra.trim().split("\\s+")) {
                args.add(a.replace("@files", getFilesDir().getPath()));
            }
        }
        try {
            // Linked GL program binaries (renderer_gles.cpp), kept across runs.
            android.system.Os.setenv("MA_SHADER_CACHE", new File(getFilesDir(), "shadercache").getPath(), true);
            // adb shell run-as com.sanandroidas.game touch files/trace_now
            android.system.Os.setenv("MA_TRACE_TRIGGER", new File(getFilesDir(), "trace_now").getPath(), true);
            // Runtime self-diagnostic: the host writes [GLITCH]/[DIAG] lines to
            // logcat while the game runs (docs/selfdiag.md). MA_GLITCH_PROBE=0
            // disables it; MA_GLITCH_EVERY=N changes the sampling period (6).
            android.system.Os.setenv("MA_GLITCH_PROBE", "0", true);  // diagnostic only: costs fps and writes PNGs
            android.system.Os.setenv("MA_GLITCH_EVERY", "6", true);
            // Optional A/B overrides, e.g. `am start ... --es MA_GLITCH_EVERY 1`.
            // The intent extra uses the same name as the host env var.
            String[] abKeys = {"MA_GLITCH_PROBE", "MA_GLITCH_EVERY", "MA_RENDERER", "MA_VK_VALIDATION", "MA_UPSCALE_DIAG"};
            for (String key : abKeys) {
                String v = getIntent().getStringExtra(key);
                if (v != null && !v.isEmpty()) {
                    android.system.Os.setenv(key, v, true);
                }
            }
        } catch (android.system.ErrnoException e) {
            Log.w(TAG, "MA_SHADER_CACHE not set: " + e.getMessage());
        }
        final String[] argv = args.toArray(new String[0]);
        Log.i(TAG, "MA_GAME status=STARTING args=" + String.join(" ", argv));
        // Top-level helper classes, not lambdas or inner classes: the APK is
        // built with javac against android.jar (no LambdaMetafactory) and the
        // pinned d8 (build-tools 34) fails on JDK 27 inner-class metadata.
        sGameThread = new Thread(null, new GameRunner(this, argv), "sa-game", GAME_THREAD_STACK);
        sGameThread.start();
    }

    private void hideSystemBars() {
        // Draw over the camera cutout too, so the surface is the whole panel
        // and matches the native mode (2400x1080 instead of 2313x1080 on the
        // V2244). HUD elements avoid the hole through hud.safe_margin.
        android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        getWindow().setAttributes(lp);
        getWindow().setDecorFitsSystemWindows(false);
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller != null) {
            controller.hide(WindowInsets.Type.systemBars());
            controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {}

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        nativeSetSurface(holder.getSurface(), width, height);
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        nativeSetSurface(null, 0, 0);
    }

    @Override
    protected void onResume() {
        super.onResume();
        touchSettingsMtime = -1; // re-read: the MODERN menu may have saved while paused
        if (sGameThread != null) {
            nativeSetFocus(true);
        }
    }

    @Override
    protected void onPause() {
        if (sGameThread != null) {
            nativeSetFocus(false);
            // MENU-M0: a pause while a touch is held delivers no UP, so the
            // host would keep the button down; release it explicitly.
            nativeMouseButton(0, false);
            // TOUCH: same for overlay presses (stick/buttons recentre/release).
            touch.reset();
            sendPad();
            // RUMBLE: silence any in-flight one-shot; the poll loop keeps
            // running and the next new shake vibrates again on resume.
            Rumble.hush();
        }
        super.onPause();
    }

    private static boolean isPad(InputDevice device) {
        if (device == null) {
            return false;
        }
        int s = device.getSources();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static int padBit(int keycode) {
        switch (keycode) {
            case KeyEvent.KEYCODE_BUTTON_A: return PAD_SOUTH;
            case KeyEvent.KEYCODE_BUTTON_B: return PAD_EAST;
            case KeyEvent.KEYCODE_BUTTON_X: return PAD_WEST;
            case KeyEvent.KEYCODE_BUTTON_Y: return PAD_NORTH;
            case KeyEvent.KEYCODE_BUTTON_L1: return PAD_LB;
            case KeyEvent.KEYCODE_BUTTON_R1: return PAD_RB;
            case KeyEvent.KEYCODE_BUTTON_L2: return PAD_LT;
            case KeyEvent.KEYCODE_BUTTON_R2: return PAD_RT;
            case KeyEvent.KEYCODE_BUTTON_SELECT: return PAD_BACK;
            case KeyEvent.KEYCODE_BUTTON_START: return PAD_START;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return PAD_LS;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return PAD_RS;
            case KeyEvent.KEYCODE_DPAD_UP: return PAD_UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return PAD_DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return PAD_LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return PAD_RIGHT;
            default: return -1;
        }
    }

    private void sendPad() {
        // TOUCH merges here: overlay stick/buttons OR into the physical pad
        // snapshot, so touch and gamepad share set_device_pad() and the game
        // cannot tell them apart (same contextual on-foot/vehicle behaviour).
        int buttons = padButtons | padAxisButtons | touch.padButtons();
        float slx = touch.hasStick() ? touch.stickX() : lx;
        float sly = touch.hasStick() ? touch.stickY() : ly;
        float srx = touch.hasCam() ? touch.camX() : rx;
        float sry = touch.hasCam() ? touch.camY() : ry;
        nativePad(true, buttons, slx, sly, srx, sry);
        // SKIP (cutscenes): a left click, which CCutsceneMgr accepts as skip.
        boolean skip = touch.skipDown();
        if (skip != skipHeld) {
            skipHeld = skip;
            nativeMouseButton(0, skip);
        }
        // Menu arrows: Left/Right keys adjust the highlighted option.
        boolean ml = touch.menuLeftDown(), mr = touch.menuRightDown();
        if (ml != menuLeftHeld) {
            menuLeftHeld = ml;
            nativeKey(KeyEvent.KEYCODE_DPAD_LEFT, ml, false);
        }
        if (mr != menuRightHeld) {
            menuRightHeld = mr;
            nativeKey(KeyEvent.KEYCODE_DPAD_RIGHT, mr, false);
        }
        // Proves pad state from touch: logged only when the touch
        // contribution changes (press/release, stick engage/disengage), not
        // per analog move and never for physical-pad-only changes.
        int touchSig =
                touch.padButtons() | (touch.hasStick() ? 0x10000 : 0) | (touch.hasCam() ? 0x20000 : 0);
        if (touchSig != lastTouchLog) {
            lastTouchLog = touchSig;
            Log.i(TAG, "[INPUT] touch pad buttons=0x" + Integer.toHexString(buttons) + " lx=" + slx + " ly="
                    + sly + " rx=" + srx + " ry=" + sry);
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (sGameThread == null) {
            return super.dispatchKeyEvent(event);
        }
        boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        if (event.getAction() != KeyEvent.ACTION_DOWN && event.getAction() != KeyEvent.ACTION_UP) {
            return super.dispatchKeyEvent(event);
        }
        if (isPad(event.getDevice())) {
            lastPadMs = android.os.SystemClock.uptimeMillis();
            int bit = padBit(event.getKeyCode());
            if (bit >= 0) {
                padButtons = down ? (padButtons | (1 << bit)) : (padButtons & ~(1 << bit));
                sendPad();
                return true;
            }
        }
        int code = event.getKeyCode();
        if (code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN) {
            return super.dispatchKeyEvent(event);
        }
        nativeKey(code, down, event.getRepeatCount() > 0);
        return true;
    }

    private static float deadzone(float v) { return Math.abs(v) < 0.08f ? 0f : v; }

    // TOUCH routing + MENU-M0 touch bridge: the game (including its menus)
    // only understands a mouse, so while the overlay is hidden every touch
    // feeds the existing nativeMouseMove/nativeMouseButton path. This keeps
    // vanilla menu navigation on the touch-only V2244; the gamepad and
    // keyboard paths are untouched. While the overlay is up, claimed touches
    // (stick, camera drag, buttons) feed nativePad() instead; anything the
    // overlay does not claim still falls through to the mouse bridge.
    @Override
    public boolean dispatchTouchEvent(MotionEvent e) {
        if (sGameThread == null) {
            return super.dispatchTouchEvent(e);
        }
        if (updateTouchVisibility()) {
            boolean handled = false;
            int action = e.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                int i = e.getActionIndex();
                handled = touch.onDown(e.getPointerId(i), e.getX(i), e.getY(i),
                        android.os.SystemClock.uptimeMillis());
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP
                    || action == MotionEvent.ACTION_CANCEL) {
                int i = e.getActionIndex();
                handled = touch.onUp(e.getPointerId(i));
                if (action == MotionEvent.ACTION_CANCEL) {
                    touch.reset();
                }
            } else if (action == MotionEvent.ACTION_MOVE) {
                for (int i = 0; i < e.getPointerCount(); i++) {
                    if (touch.onMove(e.getPointerId(i), e.getX(i), e.getY(i))) {
                        handled = true;
                    }
                }
            }
            if (handled) {
                sendPad();
                if (touchView != null) {
                    touchView.refresh();
                }
                scheduleTouchTick();
                return true;
            }
        }
        if (!touchUiMirror) {
            // Menus / loading screens: no mouse on a touch screen (no cursor);
            // navigation is the overlay's stick, cross, triangle and arrows
            // (or a gamepad). Gameplay keeps the bridge below.
            return true;
        }
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                nativeMouseMove((int) e.getX(), (int) e.getY());
                nativeMouseButton(0, true);
                return true;
            case MotionEvent.ACTION_MOVE:
                nativeMouseMove((int) e.getX(), (int) e.getY());
                return true;
            case MotionEvent.ACTION_POINTER_DOWN:
                // MENU-M0: menus are tap-based; a second finger's tap also
                // moves the cursor (drags keep following pointer 0).
                nativeMouseMove((int) e.getX(), (int) e.getY());
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                nativeMouseButton(0, false);
                return true;
            default:
                break;
        }
        return super.dispatchTouchEvent(e);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (sGameThread == null) {
            return super.dispatchGenericMotionEvent(e);
        }
        if (isPad(e.getDevice()) && e.getAction() == MotionEvent.ACTION_MOVE) {
            // TOUCH auto-hide: any physical-pad motion counts as pad use.
            lastPadMs = android.os.SystemClock.uptimeMillis();
            // GameController convention on the host: +y is up; Android axes are +down.
            lx = deadzone(e.getAxisValue(MotionEvent.AXIS_X));
            ly = -deadzone(e.getAxisValue(MotionEvent.AXIS_Y));
            rx = deadzone(e.getAxisValue(MotionEvent.AXIS_Z));
            ry = -deadzone(e.getAxisValue(MotionEvent.AXIS_RZ));
            float lt = Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE));
            float rt = Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS));
            float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X);
            float hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
            int axis = 0;
            if (lt > 0.5f) axis |= 1 << PAD_LT;
            if (rt > 0.5f) axis |= 1 << PAD_RT;
            if (hx < -0.5f) axis |= 1 << PAD_LEFT;
            if (hx > 0.5f) axis |= 1 << PAD_RIGHT;
            if (hy < -0.5f) axis |= 1 << PAD_UP;
            if (hy > 0.5f) axis |= 1 << PAD_DOWN;
            padAxisButtons = axis;
            sendPad();
            return true;
        }
        if (e.isFromSource(InputDevice.SOURCE_MOUSE)) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_HOVER_MOVE:
                case MotionEvent.ACTION_MOVE:
                    nativeMouseMove((int) e.getX(), (int) e.getY());
                    return true;
                case MotionEvent.ACTION_BUTTON_PRESS:
                case MotionEvent.ACTION_BUTTON_RELEASE:
                    boolean press = e.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS;
                    int b = e.getActionButton();
                    int button = b == MotionEvent.BUTTON_SECONDARY ? 1 : b == MotionEvent.BUTTON_TERTIARY ? 2 : 0;
                    nativeMouseButton(button, press);
                    return true;
                case MotionEvent.ACTION_SCROLL:
                    nativeMouseWheel(Math.round(e.getAxisValue(MotionEvent.AXIS_VSCROLL) * 120));
                    return true;
                default:
                    break;
            }
        }
        return super.dispatchGenericMotionEvent(e);
    }
}

final class GameRunner implements Runnable {
    private final Activity activity;
    private final String[] argv;

    GameRunner(Activity activity, String[] argv) {
        this.activity = activity;
        this.argv = argv;
    }

    @Override
    public void run() {
        int rc = GameActivity.nativeRun(argv);
        Log.i("SanAndroidas", "MA_GAME status=HOST_EXITED rc=" + rc);
        activity.runOnUiThread(new ActivityFinisher(activity));
    }
}

final class ActivityFinisher implements Runnable {
    private final Activity activity;

    ActivityFinisher(Activity activity) {
        this.activity = activity;
    }

    @Override
    public void run() {
        // The game ended (menu EXIT / quit): close the task and end the process too. The host's
        // static state, the game thread and audio live in this process, so leaving it alive keeps
        // the app "open" in Recents and a relaunch would reuse dead state.
        activity.finishAndRemoveTask();
        new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(new ProcessKiller(), 300);
    }
}

final class ProcessKiller implements Runnable {
    @Override
    public void run() {
        android.os.Process.killProcess(android.os.Process.myPid());
    }
}

final class GameImportClickListener implements android.view.View.OnClickListener {
    private final Activity activity;

    GameImportClickListener(Activity activity) {
        this.activity = activity;
    }

    @Override
    public void onClick(android.view.View v) {
        GameDataImporter.openGamePicker(activity, GameActivity.REQUEST_IMPORT_GAME);
    }
}

final class GameImportRunner implements Runnable {
    private final Activity activity;
    private final android.net.Uri uri;

    GameImportRunner(Activity activity, android.net.Uri uri) {
        this.activity = activity;
        this.uri = uri;
    }

    @Override
    public void run() {
        String err = GameDataImporter.importGameZip(activity, uri);
        Log.i("SanAndroidas", err == null ? "[GAME] import ok" : "[GAME] import rejected: " + err);
        activity.runOnUiThread(new GameImportResult(activity, err));
    }
}

final class GameImportResult implements Runnable {
    private final Activity activity;
    private final String err;

    GameImportResult(Activity activity, String err) {
        this.activity = activity;
        this.err = err;
    }

    @Override
    public void run() {
        android.widget.Toast.makeText(activity,
                err == null ? "Game imported. Restarting..." : "Game import rejected: " + err,
                android.widget.Toast.LENGTH_LONG).show();
        if (err == null) {
            activity.recreate();
        }
    }
}

// Top-level (not anonymous/inner): this toolchain's d8 crashes on the
// InnerClasses metadata javac emits for anonymous classes.
final class TouchTicker implements Runnable {
    private final GameActivity activity;

    TouchTicker(GameActivity activity) { this.activity = activity; }

    @Override
    public void run() { activity.touchTick(); }
}
