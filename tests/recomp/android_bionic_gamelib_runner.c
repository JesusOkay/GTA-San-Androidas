// Reproduces, on the real bionic linker, the load order of the Android game
// host: the app loads libma_host.so, then sa-host's main dlopens the
// recompiled game library with RTLD_NOW | RTLD_LOCAL (host/src/main.cpp) and
// looks up its function table (host/src/dispatch.cpp load_function_table).
//
// usage: android_bionic_gamelib_runner <libma_host.so> <libgta_sa_native.so>
// Prints GAMELIB_LOADED / FUNCTABLE lines; exit 0 only if the game library
// resolved its host imports (ma_guest_base, __remill_*) and exports a
// non-empty ma_functable.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <libma_host.so> <libgta_sa_native.so>\n", argv[0]);
        return 64;
    }
    void* host = dlopen(argv[1], RTLD_NOW);
    if (host == NULL) {
        printf("HOST_LOADED status=FAIL err=%s\n", dlerror());
        return 2;
    }
    printf("HOST_LOADED status=OK\n");
    void* game = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    if (game == NULL) {
        printf("GAMELIB_LOADED status=FAIL err=%s\n", dlerror());
        return 3;
    }
    printf("GAMELIB_LOADED status=OK\n");
    const uint32_t* count = (const uint32_t*)dlsym(game, "ma_functable_count");
    void* table = dlsym(game, "ma_functable");
    if (count == NULL || table == NULL || *count == 0) {
        printf("FUNCTABLE status=FAIL\n");
        return 4;
    }
    // The game must see the host's guest base, not a private copy.
    void** host_base = (void**)dlsym(host, "ma_guest_base");
    void** game_base = (void**)dlsym(game, "ma_guest_base");
    if (host_base == NULL || host_base != game_base) {
        printf("GUEST_BASE status=FAIL host=%p game=%p\n", (void*)host_base, (void*)game_base);
        return 5;
    }
    printf("FUNCTABLE status=OK entries=%u guest_base_shared=yes\n", *count);
    return 0;
}
