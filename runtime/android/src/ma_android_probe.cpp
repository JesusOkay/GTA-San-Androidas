// Portable three-state probe. See include/ma_android_probe.h.
//
// Resolution strategy (no link-time dependency on the fixture):
//   1. <native_dir>/libgta_sa_native.so -> real game library: report
//      GAME_LIB_PRESENT / IMPORT_PENDING. Never dlopen it (its initializers
//      need game data), never count it as success.
//   2. Otherwise scan <native_dir>/*.so with dlopen+dlsym for the
//      ma_android_fixture_check contract symbol. First hit wins
//      (libma_android_fixture.so preferred).
//   3. Nothing usable -> all states PENDING/MISSING with reasons.

#include "ma_android_probe.h"

#include "ma_android_fixture.h"

#include <dirent.h>
#include <dlfcn.h>
#if __has_include(<elf.h>)
#include <elf.h>
#else
// macOS hosts have no <elf.h>: only the ELF64 header prefix is read here.
#include <stdint.h>
enum { EI_MAG0 = 0, EI_MAG1 = 1, EI_MAG2 = 2, EI_MAG3 = 3, EI_CLASS = 4, EI_NIDENT = 16 };
enum { ELFMAG0 = 0x7f, ELFMAG1 = 'E', ELFMAG2 = 'L', ELFMAG3 = 'F', ELFCLASS64 = 2, ET_DYN = 3, EM_AARCH64 = 183 };
typedef struct {
    unsigned char e_ident[EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;
#endif
#include <stdio.h>
#include <string.h>

namespace {

void emit(ma_android_log_fn log, void* ctx, const char* state, const char* status, const char* detail) {
    char line[768];
    snprintf(line, sizeof(line), "MA_ANDROID_%s status=%s %s", state, status, detail ? detail : "");
    if (log) {
        log("SanAndroidas", line, ctx);
    }
}

bool ends_with_so(const char* name) {
    size_t n = strlen(name);
    return n > 3 && strcmp(name + n - 3, ".so") == 0;
}

bool file_exists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f) {
        fclose(f);
        return true;
    }
    return false;
}

}  // namespace

int ma_android_elf_check(const char* path, char* err, size_t err_len) {
    if (!path || !path[0]) {
        if (err && err_len) {
            snprintf(err, err_len, "empty path");
        }
        return -1;
    }
    FILE* f = fopen(path, "rb");
    if (!f) {
        if (err && err_len) {
            snprintf(err, err_len, "cannot open %s", path);
        }
        return -1;
    }
    Elf64_Ehdr eh;
    size_t got = fread(&eh, 1, sizeof(eh), f);
    fclose(f);
    if (got != sizeof(eh)) {
        if (err && err_len) {
            snprintf(err, err_len, "%s: short read (%zu bytes)", path, got);
        }
        return -1;
    }
    if (eh.e_ident[EI_MAG0] != ELFMAG0 || eh.e_ident[EI_MAG1] != ELFMAG1 ||
        eh.e_ident[EI_MAG2] != ELFMAG2 || eh.e_ident[EI_MAG3] != ELFMAG3) {
        if (err && err_len) {
            snprintf(err, err_len, "%s: bad ELF magic", path);
        }
        return -1;
    }
    if (eh.e_ident[EI_CLASS] != ELFCLASS64) {
        if (err && err_len) {
            snprintf(err, err_len, "%s: not ELF64", path);
        }
        return -1;
    }
    if (eh.e_type != ET_DYN) {
        if (err && err_len) {
            snprintf(err, err_len, "%s: not a shared object (e_type=%u)", path, eh.e_type);
        }
        return -1;
    }
    if (eh.e_machine != EM_AARCH64) {
        if (err && err_len) {
            snprintf(err, err_len, "%s: e_machine=%u, want EM_AARCH64(%u)", path, eh.e_machine, EM_AARCH64);
        }
        return -1;
    }
    return 0;
}

const char* ma_android_status_word(int executed, int rc_known, int rc) {
    if (executed) {
        return "OK";
    }
    if (rc_known && rc != 0) {
        return "FAIL";
    }
    return "PENDING";
}

void ma_android_run_probe(const char* native_dir, ma_android_log_fn log, void* ctx,
                          ma_android_probe_result* out) {
    ma_android_probe_result r{};
    if (native_dir) {
        snprintf(r.library_path, sizeof(r.library_path), "%s", native_dir);
    }

    // STATE1/2/3 for the game library: present means pending, never success.
    {
        char game[1024];
        snprintf(game, sizeof(game), "%s/libgta_sa_native.so", native_dir ? native_dir : "");
        if (file_exists(game)) {
            r.game_lib_present = 1;
            snprintf(r.library_path, sizeof(r.library_path), "%s", game);
            char err[256] = "";
            r.elf_ok = ma_android_elf_check(game, err, sizeof(err)) == 0;
            char d1[768];
            snprintf(d1, sizeof(d1), "path=%s %s", game, r.elf_ok ? "machine=AArch64 type=DYN" : err);
            emit(log, ctx, "STATE1_ELF", r.elf_ok ? "OK" : "FAIL", d1);
            emit(log, ctx, "STATE2_LOADED", "PENDING",
                 "game library present: import work pending, not dlopened");
            emit(log, ctx, "STATE3_EXECUTED", "PENDING",
                 "game library present: recompiled function not run, import pending");
            snprintf(r.detail, sizeof(r.detail), "GAME_LIB_PRESENT_IMPORT_PENDING");
            if (out) {
                *out = r;
            }
            return;
        }
    }

    // Locate a fixture library exporting the contract symbol.
    char fixture[1024] = "";
    {
        char preferred[1024];
        snprintf(preferred, sizeof(preferred), "%s/libma_android_fixture.so",
                 native_dir ? native_dir : "");
        if (file_exists(preferred)) {
            snprintf(fixture, sizeof(fixture), "%s", preferred);
        } else if (native_dir && native_dir[0]) {
            DIR* d = opendir(native_dir);
            if (d) {
                struct dirent* e;
                while ((e = readdir(d)) != NULL) {
                    if (!ends_with_so(e->d_name)) {
                        continue;
                    }
                    if (strcmp(e->d_name, "libma_android_runtime.so") == 0) {
                        continue;  // our own runtime, not a fixture
                    }
                    char cand[1024];
                    snprintf(cand, sizeof(cand), "%s/%s", native_dir, e->d_name);
                    void* h = dlopen(cand, RTLD_NOW | RTLD_LOCAL);
                    if (!h) {
                        continue;
                    }
                    void* sym = dlsym(h, "ma_android_fixture_check");
                    dlclose(h);
                    if (sym) {
                        snprintf(fixture, sizeof(fixture), "%s", cand);
                        break;
                    }
                }
                closedir(d);
            }
        }
    }

    if (!fixture[0]) {
        emit(log, ctx, "STATE1_ELF", "PENDING", "no fixture library in native dir (no game lib either)");
        emit(log, ctx, "STATE2_LOADED", "PENDING", "nothing to load");
        emit(log, ctx, "STATE3_EXECUTED", "PENDING", "fixture contract unavailable");
        snprintf(r.detail, sizeof(r.detail), "FIXTURE_MISSING_PENDING");
        if (out) {
            *out = r;
        }
        return;
    }

    snprintf(r.library_path, sizeof(r.library_path), "%s", fixture);

    // STATE1: ELF header check (also verified on host by the build script).
    {
        char err[256] = "";
        r.elf_ok = ma_android_elf_check(fixture, err, sizeof(err)) == 0;
        char d[768];
        snprintf(d, sizeof(d), "path=%s %s", fixture, r.elf_ok ? "machine=AArch64 type=DYN" : err);
        emit(log, ctx, "STATE1_ELF", r.elf_ok ? "OK" : "FAIL", d);
        if (!r.elf_ok) {
            emit(log, ctx, "STATE2_LOADED", "PENDING", "ELF check failed, not loading");
            emit(log, ctx, "STATE3_EXECUTED", "PENDING", "ELF check failed, not running");
            snprintf(r.detail, sizeof(r.detail), "FIXTURE_ELF_FAIL");
            if (out) {
                *out = r;
            }
            return;
        }
    }

    // STATE2: load.
    void* handle = dlopen(fixture, RTLD_NOW | RTLD_LOCAL);
    {
        char d[768];
        if (handle) {
            r.lib_loaded = 1;
            snprintf(d, sizeof(d), "path=%s dlopen=ok", fixture);
            emit(log, ctx, "STATE2_LOADED", "OK", d);
        } else {
            snprintf(d, sizeof(d), "path=%s dlerror=%.400s", fixture, dlerror());
            emit(log, ctx, "STATE2_LOADED", "FAIL", d);
            emit(log, ctx, "STATE3_EXECUTED", "PENDING", "load failed, not running");
            snprintf(r.detail, sizeof(r.detail), "FIXTURE_LOAD_FAIL");
            if (out) {
                *out = r;
            }
            return;
        }
    }

    // STATE3: run the coordinator-provided contract. Never stubbed here.
    typedef int (*check_fn)(const char*);
    dlerror();
    check_fn check = (check_fn)dlsym(handle, "ma_android_fixture_check");
    const char* sym_err = dlerror();
    if (!check || sym_err) {
        char d[768];
        snprintf(d, sizeof(d), "path=%s symbol ma_android_fixture_check missing", fixture);
        emit(log, ctx, "STATE3_EXECUTED", "PENDING", d);
        snprintf(r.detail, sizeof(r.detail), "FIXTURE_SYMBOL_PENDING");
        dlclose(handle);
        if (out) {
            *out = r;
        }
        return;
    }
    int rc = check(fixture);
    r.fixture_rc = rc;
    r.fixture_rc_known = 1;
    r.fixture_executed = (rc == 0);
    {
        char d[768];
        snprintf(d, sizeof(d), "path=%s rc=%d", fixture, rc);
        emit(log, ctx, "STATE3_EXECUTED", ma_android_status_word(r.fixture_executed, 1, rc), d);
    }
    if (r.fixture_executed) {
        snprintf(r.detail, sizeof(r.detail), "FIXTURE_EXECUTED_OK");
    } else {
        snprintf(r.detail, sizeof(r.detail), "FIXTURE_EXECUTED_FAIL rc=%d", rc);
    }
    dlclose(handle);
    if (out) {
        *out = r;
    }
}
