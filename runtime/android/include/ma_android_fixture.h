#pragma once

// Contract implemented by the coordinator (tests/recomp/android_fixture_host.cpp).
// This header only declares the prototype. It MUST NOT be implemented here
// (no success stub): the implementation is resolved at runtime with dlsym()
// so that a missing fixture is reported as PENDING instead of faked.
//
// Semantics (agreed contract):
//   return 0  -> the recompiled fixture function was located and executed OK.
//   return >0 -> pending / not applicable (e.g. real game library present,
//                import work still pending). Not a success.
//   return <0 -> hard failure while running the fixture.
#ifdef __cplusplus
extern "C" {
#endif

int ma_android_fixture_check(const char* library_path);

#ifdef __cplusplus
}
#endif
