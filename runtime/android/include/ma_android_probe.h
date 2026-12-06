#pragma once

// Portable driver for the three Android states. No <android/*> dependency:
// logging goes through a caller-provided callback so the same code runs in
// the JNI library (logcat) and in host tests (stderr).
//
//   STATE1 ELF      : the located .so parses as an AArch64 ET_DYN ELF.
//   STATE2 LOADED   : the fixture library was dlopen()ed.
//   STATE3 EXECUTED : ma_android_fixture_check() (contract in
//                     ma_android_fixture.h, implemented by the coordinator)
//                     was resolved with dlsym() and returned 0.
//
// Any other outcome is reported as PENDING or FAIL with a reason. A present
// real game library (libgta_sa_native.so) is reported as IMPORT_PENDING and
// is never dlopen()ed nor counted as success.

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ma_android_log_fn)(const char* tag, const char* line, void* ctx);

typedef struct {
    char library_path[1024];
    int game_lib_present;  // libgta_sa_native.so found -> import pending path
    int elf_ok;            // STATE1
    int lib_loaded;        // STATE2
    int fixture_executed;  // STATE3 (contract returned 0)
    int fixture_rc;        // raw contract return (valid when fixture_executed or rc known)
    int fixture_rc_known;
    char detail[512];
} ma_android_probe_result;

// Scan native_dir for libgta_sa_native.so (game) first, then for a library
// exporting ma_android_fixture_check (libma_android_fixture.so preferred,
// any other *.so accepted). Runs the three states and logs each of them.
void ma_android_run_probe(const char* native_dir, ma_android_log_fn log, void* ctx,
                          ma_android_probe_result* out);

// Check that path is an ELF64 ET_DYN for EM_AARCH64. Returns 0 on success,
// -1 with err filled otherwise. Pure file parsing, no execution.
int ma_android_elf_check(const char* path, char* err, size_t err_len);

// Map a contract return code to a one-word status for logging.
const char* ma_android_status_word(int executed, int rc_known, int rc);

#ifdef __cplusplus
}
#endif
