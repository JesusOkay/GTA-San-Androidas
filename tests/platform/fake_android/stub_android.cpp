// Link-time stubs for the symbols energy_android.cpp calls directly
// (everything else it resolves with dlsym). Linux test builds only; the
// refcount protocol matches the real ANativeWindow acquire/release.
#include "android/native_window.h"

#include "fake_window.h"

int android_get_device_api_level(void) { return 34; }

void ANativeWindow_acquire(ANativeWindow* window) {
    if (window) {
        fake_window_acquire(window);
    }
}

void ANativeWindow_release(ANativeWindow* window) {
    if (window) {
        fake_window_release(window);
    }
}
