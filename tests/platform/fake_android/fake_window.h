// Shared fake ANativeWindow layout for the Linux energy race test.
// energy_android.cpp treats the window as opaque; the test, the link-time
// stubs (stub_android.cpp) and the dlopen'd fake libandroid agree on this
// layout. Never used in Android builds.
#pragma once

#include <stdlib.h>

#define FAKE_WINDOW_MAGIC 0xA11CEu

struct ANativeWindow {
    int refs; // manipulated with __atomic builtins only
    unsigned magic; // FAKE_WINDOW_MAGIC while alive, 0 after free
};

static inline struct ANativeWindow* fake_window_create(void) {
    struct ANativeWindow* w = (struct ANativeWindow*)calloc(1, sizeof(*w));
    if (w) {
        w->refs = 1; // caller's reference
        w->magic = FAKE_WINDOW_MAGIC;
    }
    return w;
}

static inline void fake_window_acquire(struct ANativeWindow* w) {
    __atomic_fetch_add(&w->refs, 1, __ATOMIC_ACQ_REL);
}

// Returns 1 when this dropped the last reference (window freed).
static inline int fake_window_release(struct ANativeWindow* w) {
    if (__atomic_sub_fetch(&w->refs, 1, __ATOMIC_ACQ_REL) == 0) {
        w->magic = 0;
        free(w);
        return 1;
    }
    return 0;
}
