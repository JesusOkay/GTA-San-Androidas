// JNI bridge for the Android runtime library (libma_android_runtime.so).
// Built only with the Android NDK (guarded by __ANDROID__).

#ifdef __ANDROID__

#include "ma_android_guest_mem.h"
#include "ma_android_probe.h"

#include <android/log.h>
#include <jni.h>

#include <stdio.h>
#include <string.h>

#define MA_LOG_TAG "SanAndroidas"

namespace {

void logcat(const char* tag, const char* line, void*) {
    __android_log_print(ANDROID_LOG_INFO, tag ? tag : MA_LOG_TAG, "%s", line);
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    __android_log_print(ANDROID_LOG_INFO, MA_LOG_TAG,
                        "MA_ANDROID_RUNTIME status=OK event=JNI_OnLoad abi=arm64-v8a");
    // Reserve the guest space eagerly so a missing reservation is visible in
    // logcat instead of surfacing later as a native crash.
    char err[256] = "";
    if (ma_android_reserve_guest_space(err, sizeof(err)) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, MA_LOG_TAG,
                            "MA_ANDROID_GUESTMEM status=FAIL %s (page=%zu)", err,
                            ma_android_page_size());
    } else {
        __android_log_print(ANDROID_LOG_INFO, MA_LOG_TAG,
                            "MA_ANDROID_GUESTMEM status=OK base=%p page=%zu",
                            (void*)ma_android_guest_base, ma_android_page_size());
    }
    (void)vm;
    return JNI_VERSION_1_6;
}

// Java: String runProbe(String nativeLibraryDir)
JNIEXPORT jstring JNICALL Java_com_sanandroidas_game_MainActivity_runProbe(JNIEnv* env, jobject,
                                                                            jstring dir) {
    const char* cdir = dir ? env->GetStringUTFChars(dir, nullptr) : "";
    ma_android_probe_result r{};
    ma_android_run_probe(cdir ? cdir : "", logcat, nullptr, &r);
    if (dir) {
        env->ReleaseStringUTFChars(dir, cdir);
    }
    char summary[1400];
    const char* elf_word = r.elf_ok ? "OK" : (r.game_lib_present || r.lib_loaded ? "FAIL" : "PENDING");
    snprintf(summary, sizeof(summary),
             "ELF=%s LOADED=%s EXECUTED=%s\n%s\n%s", elf_word,
             r.lib_loaded ? "OK" : "PENDING",
             r.fixture_executed ? "OK" : (r.fixture_rc_known ? "FAIL" : "PENDING"), r.detail,
             r.library_path);
    __android_log_print(ANDROID_LOG_INFO, MA_LOG_TAG, "MA_ANDROID_SUMMARY %s | %s | %s", summary,
                        r.detail, r.library_path);
    return env->NewStringUTF(summary);
}

}  // extern "C"

#endif  // __ANDROID__
