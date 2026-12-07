// JNI entry points of libma_host.so for com.sanandroidas.game.GameActivity.
// Thin adapters over android_bridge.h; no game logic lives here.
#include "android_bridge.h"

#include "macandreas/settings.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <string>
#include <vector>

#define MA_JNI(ret, name) JNIEXPORT ret JNICALL Java_com_sanandroidas_game_GameActivity_##name

extern "C" {

MA_JNI(void, nativeSetDisplay)(JNIEnv*, jclass, jint width, jint height, jfloat density) {
    ma_host_android_set_display(static_cast<uint32_t>(width), static_cast<uint32_t>(height), density);
}

MA_JNI(void, nativeSetSurface)(JNIEnv* env, jclass, jobject surface, jint width, jint height) {
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    ma_host_android_set_surface(window, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    if (window) {
        ANativeWindow_release(window);  // the host holds its own reference
    }
}

MA_JNI(jfloat, nativeFps)(JNIEnv*, jclass) { return ma_host_android_fps(); }

MA_JNI(jstring, nativeRendererLabel)(JNIEnv* env, jclass) {
    const char* label = ma_host_android_renderer_label();
    return env->NewStringUTF(label ? label : "");
}

MA_JNI(jint, nativeTakeUiRequest)(JNIEnv*, jclass) { return ma_host_android_take_ui_request(); }

// MENU-M0: registers the --settings file for the in-game menu saver (called
// once from GameActivity before the game thread starts; the game thread only
// reads the registry afterwards) and exposes the FPS counter mirror for the
// Java overlay loop.
MA_JNI(void, nativeSetSettingsPath)(JNIEnv* env, jclass, jstring path) {
    if (!path || env->ExceptionCheck()) {
        return;
    }
    const char* utf = env->GetStringUTFChars(path, nullptr);
    if (!utf || env->ExceptionCheck()) {
        return;
    }
    ma_host_android_set_settings_path(utf);
    env->ReleaseStringUTFChars(path, utf);
}

MA_JNI(jboolean, nativeFpsCounter)(JNIEnv*, jclass) {
    return ma_host_android_fps_counter() ? JNI_TRUE : JNI_FALSE;
}

MA_JNI(jboolean, nativeTouchUi)(JNIEnv*, jclass) { return ma_host_android_touch_ui() ? JNI_TRUE : JNI_FALSE; }
MA_JNI(jint, nativeTouchContext)(JNIEnv*, jclass) { return ma_host_android_touch_context(); }
MA_JNI(jint, nativeTouchNpc)(JNIEnv*, jclass) { return ma_host_android_touch_npc(); }
MA_JNI(void, nativeSetTouchLayout)(JNIEnv*, jclass, jboolean active, jint width, jint height) {
    ma_host_android_set_touch_layout(active ? 1 : 0, width, height);
}
// RUMBLE: latest consumed CPad shake for Rumble.java (0 = none yet).
MA_JNI(jint, nativeRumble)(JNIEnv*, jclass) { return ma_host_android_rumble(); }

void ma_host_android_set_settings_path(const char* path) {
    ma::settings::set_settings_file(path ? path : "");
}

MA_JNI(void, nativeSetFocus)(JNIEnv*, jclass, jboolean focused) { ma_host_android_set_focus(focused ? 1 : 0); }

MA_JNI(void, nativeKey)(JNIEnv*, jclass, jint keycode, jboolean down, jboolean repeat) {
    ma_host_android_key(keycode, down ? 1 : 0, repeat ? 1 : 0);
}

MA_JNI(void, nativeMouseMove)(JNIEnv*, jclass, jint x, jint y) { ma_host_android_mouse_move(x, y); }

MA_JNI(void, nativeMouseButton)(JNIEnv*, jclass, jint button, jboolean down) {
    ma_host_android_mouse_button(static_cast<uint32_t>(button), down ? 1 : 0);
}

MA_JNI(void, nativeMouseWheel)(JNIEnv*, jclass, jint delta) { ma_host_android_mouse_wheel(delta); }

MA_JNI(void, nativePad)(JNIEnv*, jclass, jboolean connected, jint buttons, jfloat lx, jfloat ly, jfloat rx,
                       jfloat ry) {
    ma_host_android_pad(connected ? 1 : 0, static_cast<uint32_t>(buttons), lx, ly, rx, ry);
}

MA_JNI(jint, nativeRun)(JNIEnv* env, jclass, jobjectArray args) {
    jsize n = args ? env->GetArrayLength(args) : 0;
    std::vector<std::string> storage;
    storage.reserve(static_cast<size_t>(n) + 1);
    storage.emplace_back("sa-host");
    for (jsize i = 0; i < n; ++i) {
        auto s = static_cast<jstring>(env->GetObjectArrayElement(args, i));
        const char* utf = env->GetStringUTFChars(s, nullptr);
        storage.emplace_back(utf ? utf : "");
        env->ReleaseStringUTFChars(s, utf);
        env->DeleteLocalRef(s);
    }
    std::vector<char*> argv;
    for (auto& s : storage) {
        argv.push_back(s.data());
    }
    argv.push_back(nullptr);
    return ma_host_android_run(static_cast<int>(storage.size()), argv.data());
}

}
