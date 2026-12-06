// Stub <android/api-level.h> for Linux test builds of energy_android.cpp.
// The real header ships with the NDK; in-tree Android builds never add this
// directory to the include path, so this file is invisible to them.
#pragma once

int android_get_device_api_level(void);
