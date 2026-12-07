// C ABI between the Android app layer (Java/JNI in android/app) and the game
// host (libma_host.so). The app owns the Activity, the SurfaceView and the
// input events; the host owns the game thread. Every function here is safe to
// call from the Android UI thread: input is queued and delivered to the game
// in platform::pump_events(), on the game thread, like AppKit events on macOS.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ANativeWindow;

// Display reported by the Activity (pixels of the full display, density in
// dots per dp). Until this is called has_window_server() is false.
void ma_host_android_set_display(uint32_t width, uint32_t height, float density);

// SurfaceHolder callbacks. `window` is acquired by the host
// (ANativeWindow_acquire) and released when replaced or when nullptr is
// passed from surfaceDestroyed.
void ma_host_android_set_surface(struct ANativeWindow* window, uint32_t width, uint32_t height);

// Activity focus (onWindowFocusChanged / onPause / onResume).
void ma_host_android_set_focus(int focused);
// Presented frames per second over the last ~0.5 s (0 before the first frame).
float ma_host_android_fps(void);
// Active graphics backend for the overlay ("OpenGL ES (ANGLE)", "Vulkan", ...).
const char* ma_host_android_renderer_label(void);
// UI requests from the native menu to the activity (1 = open the Vulkan
// driver import picker). Set from the game thread, taken by the Java poll loop.
void ma_host_android_request_ui(int request);
int ma_host_android_take_ui_request(void);

// Physical keyboard: Android AKEYCODE_* values from KeyEvent.
void ma_host_android_key(int32_t keycode, int down, int repeat);

// Physical mouse in surface pixels; button 0 = left, 1 = right, 2 = middle.
void ma_host_android_mouse_move(int32_t x, int32_t y);
void ma_host_android_mouse_button(uint32_t button, int down);
void ma_host_android_mouse_wheel(int32_t delta);

// Game controller snapshot. `buttons` uses the PadButton bit order of
// host/src/input/input_state.hpp (bit 0 south/A ... bit 15 dpad right);
// sticks are -1..1 with +y up (Android AXIS_Y/AXIS_RZ are +down: negate).
void ma_host_android_pad(int connected, uint32_t buttons, float lx, float ly, float rx, float ry);

// Renderer side (game thread). Returns the current surface with an extra
// reference (ANativeWindow_release when done; nullptr while detached) and its
// generation, which changes on every attach/detach.
struct ANativeWindow* ma_host_android_acquire_surface(uint64_t* generation);
// The renderer reports which surface generation backs its EGL surface (0 =
// none). A detach waits (bounded) until the renderer has let go of the old
// generation, because Android forbids rendering to a surface after
// surfaceDestroyed returns.
void ma_host_android_surface_in_use(uint64_t generation);

// Runs sa-host's main() on the calling thread with argv as on macOS
// (--game, --native, --manifest, ...). Returns the host exit code.
int ma_host_android_run(int argc, char** argv);

// In-game menu frontend (menu_frontend.cpp, MENU-M0). The Diagnostics submenu
// persists toggles to the --settings file at menu time; the path below
// registers that file (set once from Java before the game thread starts).
// The FPS counter value mirrors diagnostics.fps_counter for the Java overlay
// (game thread writes, UI thread reads).
void ma_host_android_set_settings_path(const char* path);
int ma_host_android_fps_counter(void);
// Whether the game world is interactive (no frontend menu, no loading
// screen): the Java touch overlay shows itself only then (game thread writes
// in graphics_tick, UI thread reads; starts hidden).
int ma_host_android_touch_ui(void);
int ma_host_android_touch_context(void);
// NPC answer buttons (YES/NO + RECRUIT/DISBAND, touch_map.hpp kNpcYesNo /
// kNpcRecruit): game thread writes in graphics_tick, UI thread reads.
int ma_host_android_touch_npc(void);
void ma_host_android_set_touch_layout(int active, int width, int height);
// Latest consumed controller shake for Rumble.java (game thread writes via
// rumble_tick, UI thread reads): 0 = none yet, else [seq:8][ms:16][amp:8].
int ma_host_android_rumble(void);

#ifdef __cplusplus
}
#endif
