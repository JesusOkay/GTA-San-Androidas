// Stub <android/native_window.h> for Linux test builds of energy_android.cpp.
// Only what energy_android.cpp calls directly (acquire/release); the
// setFrameRate entry points are resolved with dlsym and need no declaration.
// In-tree Android builds never add this directory to the include path.
#pragma once

#include <stdint.h>

struct ANativeWindow;
typedef struct ANativeWindow ANativeWindow;

void ANativeWindow_acquire(ANativeWindow* window);
void ANativeWindow_release(ANativeWindow* window);
