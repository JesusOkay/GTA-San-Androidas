// Fake libandroid.so for the Linux energy race test (E2/E3 verification).
// Build: cc -shared -fPIC -o libandroid.so fake_libandroid.c -lpthread
// Run the test with LD_LIBRARY_PATH pointing at that directory so
// energy_android.cpp's dlopen("libandroid.so") picks this up instead of
// failing. Never linked or shipped; Android builds use the real library.
//
// Thermal state is hard-wired to Severe + high headroom so the first
// end_frame() poll derates a 60 fps ceiling (the E2 window path). The
// setFrameRate entry point rendezvous with the test: it signals entry, waits
// for the test's proceed (bounded), then reads the window magic back. If the
// layer released its last reference in between (pre-fix E2 bug), that read
// is a heap-use-after-free that ASan reports deterministically.
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#include "fake_window.h"

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static int g_entered = 0;
static int g_proceed = 0;
static unsigned g_observed_magic = 0;
static int g_touch_count = 0;

// --- rendezvous (found by the test with dlsym; absent on real libandroid) ---
int fake_android_wait_entered(int timeout_ms) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&g_mu);
    while (!g_entered) {
        if (pthread_cond_timedwait(&g_cv, &g_mu, &ts) != 0) {
            break;
        }
    }
    int entered = g_entered;
    pthread_mutex_unlock(&g_mu);
    return entered;
}

void fake_android_proceed(void) {
    pthread_mutex_lock(&g_mu);
    g_proceed = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

unsigned fake_android_observed_magic(void) { return g_observed_magic; }
int fake_android_touch_count(void) { return g_touch_count; }

void fake_android_reset(void) {
    pthread_mutex_lock(&g_mu);
    g_entered = 0;
    g_proceed = 0;
    g_touch_count = 0;
    g_observed_magic = 0;
    pthread_mutex_unlock(&g_mu);
}

// --- APerformanceHintManager (opaque dummies) ---
void* APerformanceHint_getManager(void) {
    static int manager;
    return &manager;
}

void* APerformanceHint_createSession(void* m, const int32_t* tids, size_t n, int64_t target) {
    (void)m;
    (void)tids;
    (void)n;
    (void)target;
    static int session;
    return &session;
}

int APerformanceHint_updateTargetWorkDuration(void* s, int64_t target) {
    (void)s;
    (void)target;
    return 0;
}

int APerformanceHint_reportActualWorkDuration(void* s, int64_t actual) {
    (void)s;
    (void)actual;
    return 0;
}

void APerformanceHint_closeSession(void* s) { (void)s; }

// --- AThermalManager: hard-wired hot so the first poll derates ---
void* AThermal_acquireManager(void) {
    static int manager;
    return &manager;
}

void AThermal_releaseManager(void* m) { (void)m; }

int AThermal_getCurrentThermalStatus(void* m) {
    (void)m;
    return 3; // kThermalSevere
}

int AThermal_registerThermalStatusListener(void* m, void (*cb)(void*, int), void* data) {
    (void)m;
    (void)cb;
    (void)data;
    return 0;
}

int AThermal_unregisterThermalStatusListener(void* m, void (*cb)(void*, int), void* data) {
    (void)m;
    (void)cb;
    (void)data;
    return 0;
}

float AThermal_getThermalHeadroom(void* m, int forecast) {
    (void)m;
    (void)forecast;
    return 0.95f;
}

// --- ANativeWindow_setFrameRate*: rendezvous, then touch the window ---
int ANativeWindow_setFrameRate(void* w, float rate, int8_t compat) {
    (void)w;
    (void)rate;
    (void)compat;
    return 0;
}

int ANativeWindow_setFrameRateWithChangeStrategy(void* window, float rate, int8_t compat, int8_t strategy) {
    (void)rate;
    (void)compat;
    (void)strategy;
    pthread_mutex_lock(&g_mu);
    g_entered = 1;
    pthread_cond_broadcast(&g_cv);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 10; // bounded: never hang the test worker forever
    while (!g_proceed) {
        if (pthread_cond_timedwait(&g_cv, &g_mu, &ts) != 0) {
            break;
        }
    }
    pthread_mutex_unlock(&g_mu);
    struct ANativeWindow* w = (struct ANativeWindow*)window;
    g_observed_magic = w->magic; // UAF read when the layer freed the window
    __atomic_fetch_add(&g_touch_count, 1, __ATOMIC_ACQ_REL);
    return 0;
}
