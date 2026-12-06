// Loads libma_host.so with the real bionic linker and runs sa-host's main
// (ma_host_main, the function GameActivity reaches through
// ma_host_android_run) with the remaining arguments. stdout/stderr are not
// redirected to logcat on this path, so host diagnostics stay visible.
//
// usage: android_bionic_host_runner <libma_host.so> [sa-host args...]
#include <dlfcn.h>
#include <stdio.h>

typedef int (*main_fn)(int, char**);

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <libma_host.so> [sa-host args...]\n", argv[0]);
        return 64;
    }
    void* host = dlopen(argv[1], RTLD_NOW);
    if (host == NULL) {
        printf("HOST_LOADED status=FAIL err=%s\n", dlerror());
        return 2;
    }
    printf("HOST_LOADED status=OK\n");
    main_fn host_main = (main_fn)dlsym(host, "ma_host_main");
    if (host_main == NULL) {
        printf("HOST_MAIN status=FAIL err=%s\n", dlerror());
        return 3;
    }
    fflush(stdout);
    int rc = host_main(argc - 1, argv + 1);  // argv[1] (the library path) becomes argv[0]
    printf("HOST_MAIN rc=%d\n", rc);
    return rc;
}
