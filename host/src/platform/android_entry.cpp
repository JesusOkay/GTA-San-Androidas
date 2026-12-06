// Android process glue for libma_host.so: routes the host's stdout/stderr
// (every [D3D9]/[AUDIO]/sa-host line, and MA_BLOCKER lines) to logcat under
// the tag "SanAndroidas", then runs sa-host's main on the caller's thread.
#include "platform/energy.hpp"
#include <unistd.h>
#include "android_bridge.h"

#include <android/log.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

extern "C" int ma_host_main(int argc, char** argv);

namespace {

void pump_to_logcat(int fd) {
    char buffer[4096];
    size_t used = 0;
    for (;;) {
        ssize_t n = read(fd, buffer + used, sizeof(buffer) - 1 - used);
        if (n <= 0) {
            return;
        }
        used += static_cast<size_t>(n);
        size_t start = 0;
        for (size_t i = 0; i < used; ++i) {
            if (buffer[i] == '\n') {
                buffer[i] = 0;
                int prio = std::strncmp(buffer + start, "MA_BLOCKER", 10) == 0 ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO;
                __android_log_write(prio, "SanAndroidas", buffer + start);
                start = i + 1;
            }
        }
        if (start == 0 && used == sizeof(buffer) - 1) {
            buffer[used] = 0;
            __android_log_write(ANDROID_LOG_INFO, "SanAndroidas", buffer);
            used = 0;
        } else {
            std::memmove(buffer, buffer + start, used - start);
            used -= start;
        }
    }
}

void redirect_stdio() {
    static std::once_flag once;
    std::call_once(once, [] {
        int fds[2];
        if (pipe(fds) != 0) {
            return;
        }
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        std::setvbuf(stderr, nullptr, _IOLBF, 0);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        std::thread(pump_to_logcat, fds[0]).detach();
    });
}

}

extern "C" __attribute__((visibility("default"))) int ma_host_android_run(int argc, char** argv) {
    redirect_stdio();
    __android_log_print(ANDROID_LOG_INFO, "SanAndroidas", "HOST_START argc=%d", argc);
    // ADPF hint session + thermal monitoring for the game thread (docs/modern/13).
    ma::host::energy::init(static_cast<unsigned>(gettid()));
    int rc = ma_host_main(argc, argv);
    ma::host::energy::shutdown();
    std::fflush(stdout);
    std::fflush(stderr);
    __android_log_print(ANDROID_LOG_INFO, "SanAndroidas", "HOST_EXIT rc=%d", rc);
    return rc;
}
