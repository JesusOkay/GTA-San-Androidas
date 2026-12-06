// E2/E3 regression: energy_android lifetime races (Linux).
//
// Build (Linux only): energy_android.cpp + stub_android.cpp against the stub
// <android/...> headers in fake_android/, plus this file:
//   g++ -std=c++23 -I tests -I host/src -I tests/platform/fake_android ...
// E2 additionally needs the fake libandroid.so on LD_LIBRARY_PATH
// (cc -shared -fPIC -o libandroid.so fake_libandroid.c -lpthread); without
// it the E2 part prints SKIP and only E3 runs. E3 needs no fake library.
//
// E2: poll_thermal used the layer window outside g_lock while set_window()
// could release it -> ANativeWindow_setFrameRate on a freed window. The fake
// setFrameRate rendezvous makes the interleaving deterministic: the worker's
// end_frame() blocks inside the stub until the main thread drops the layer
// reference via set_window(nullptr). Pre-fix the stub's magic read is a
// heap-use-after-free (ASan; TSan also flags the access-vs-free race).
// E3: end_frame()'s lock-free g_session/g_thermal reads race shutdown()'s
// writes. Pre-fix TSan flags them; post-fix they are atomic.
#include "check.hpp"

#include "platform/energy.hpp"
#include "platform/energy_policy.hpp"

#include "fake_android/fake_window.h"

#include <atomic>
#include <cstdio>
#include <dlfcn.h>
#include <thread>

namespace {

using ma::host::energy::Profile;

int wait_entered_stub(int) { return 0; }
void proceed_stub() {}
unsigned observed_magic_stub() { return 0; }
int touch_count_stub() { return 0; }
void reset_stub() {}

struct FakeLib {
    int (*wait_entered)(int) = wait_entered_stub;
    void (*proceed)() = proceed_stub;
    unsigned (*observed_magic)() = observed_magic_stub;
    int (*touch_count)() = touch_count_stub;
    void (*reset)() = reset_stub;
    bool present = false;
};

FakeLib load_fake_lib() {
    FakeLib f;
    // Same lookup the layer uses; when the fake directory is on
    // LD_LIBRARY_PATH this is the fake, otherwise it fails and E2 skips.
    void* h = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        return f;
    }
    auto sym = [&](const char* name) { return dlsym(h, name); };
    void* w = sym("fake_android_wait_entered");
    void* p = sym("fake_android_proceed");
    void* m = sym("fake_android_observed_magic");
    void* t = sym("fake_android_touch_count");
    void* r = sym("fake_android_reset");
    if (w && p && m && t && r) {
        f.wait_entered = reinterpret_cast<int (*)(int)>(w);
        f.proceed = reinterpret_cast<void (*)()>(p);
        f.observed_magic = reinterpret_cast<unsigned (*)()>(m);
        f.touch_count = reinterpret_cast<int (*)()>(t);
        f.reset = reinterpret_cast<void (*)()>(r);
        f.present = true;
    }
    return f;
}

void test_window_use_after_release(FakeLib& fake) {
    // Ceiling with a 60 fps cap was set before init, so the fake thermal
    // Severe derates 60 -> 30 on the first poll and takes the window path.
    fake.reset();
    struct ANativeWindow* w = fake_window_create();
    CHECK(w != nullptr);
    ma::host::energy::set_window(w);
    fake_window_release(w); // hand ownership to the layer
    std::thread worker([] { ma::host::energy::end_frame(); });
    CHECK(fake.wait_entered(15000) == 1);
    ma::host::energy::set_window(nullptr); // drops the layer reference
    fake.proceed();
    worker.join();
    CHECK(fake.touch_count() == 1);
    CHECK(fake.observed_magic() == FAKE_WINDOW_MAGIC);
    CHECK(ma::host::energy::effective_fps_cap() == 30);
    CHECK(ma::host::energy::effective_display_fps() == 30);
}

void test_shutdown_vs_end_frame() {
    // Overlaps the frame loop with shutdown on purpose: the session/thermal
    // handles must be atomic so this is race-free (callers still join the
    // loop before shutdown per energy.hpp).
    std::atomic<bool> stop{false};
    std::thread looper([&] {
        for (int i = 0; i < 300000 && !stop.load(std::memory_order_relaxed); ++i) {
            ma::host::energy::end_frame();
        }
    });
    ma::host::energy::shutdown();
    stop.store(true, std::memory_order_relaxed);
    looper.join();
}

} // namespace

int main() {
    {
        // 60 fps ceiling before init so the first thermal poll steps down.
        std::lock_guard lock(ma::host::energy::detail::controller_mutex());
        ma::host::energy::detail::controller().set_ceiling(Profile::MaximumPerformance);
    }
    ma::host::energy::init(12345);

    FakeLib fake = load_fake_lib();
    if (fake.present) {
        test_window_use_after_release(fake);
    } else {
        std::printf("SKIP E2: no fake libandroid.so on LD_LIBRARY_PATH; E3 still runs\n");
    }
    test_shutdown_vs_end_frame();
    return ma::test::finish("energy_android_race");
}
