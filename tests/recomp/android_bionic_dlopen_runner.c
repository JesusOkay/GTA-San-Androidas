// Dynamic Android executable (PIE, interpreter /system/bin/linker64) that
// loads the recompiled fixture with the real bionic dlopen and runs the
// self-check exported by the library. Used by
// tools/recomp/run_android_bionic_qemu.sh, which executes it under
// qemu-aarch64 with linker64/libc/libdl taken from an AOSP arm64 system image.
//
// Output lines mirror the APK states so the evidence is comparable:
//   STATE2_LOADED   dlopen(path) by the bionic linker
//   STATE3_EXECUTED ma_android_fixture_check(path) returned 0
#include <dlfcn.h>
#include <stdio.h>

typedef int (*check_fn)(const char*);

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <libgta_sa_native.so>\n", argv[0]);
        return 64;
    }
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (lib == NULL) {
        printf("STATE2_LOADED status=FAIL err=%s\n", dlerror());
        return 2;
    }
    printf("STATE2_LOADED status=OK path=%s\n", argv[1]);
    check_fn check = (check_fn)dlsym(lib, "ma_android_fixture_check");
    if (check == NULL) {
        printf("STATE3_EXECUTED status=FAIL err=%s\n", dlerror());
        return 3;
    }
    fflush(stdout);
    int rc = check(argv[1]);
    printf("STATE3_EXECUTED status=%s rc=%d\n", rc == 0 ? "OK" : "FAIL", rc);
    return rc == 0 ? 0 : 10 + rc;
}
