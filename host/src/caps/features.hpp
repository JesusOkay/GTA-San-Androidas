// Feature-availability table (task CAPS): every planned option from TASKS.md
// and audits 02/04/05/07/08/09/10/11/13/15 expressed against DeviceCaps.
//
// Semantics: available() is a PURE capability check (never a device-name
// check). status is code maturity, independent of hardware. default_for() is
// the shipped default ("on"/"off") for the tier when the feature is usable;
// it is "off" whenever the caps block it or the code is NotImplemented.
// unavailable_reason() is the single user-facing string for menus/logcat:
// the caps reason when blocked, else the pending-work note when not built.
#pragma once

#include <cstddef>
#include <string>

#include "caps/caps.hpp"

namespace ma::host::caps {

enum class Status : std::uint8_t { Implemented, Experimental, NotImplemented };

// High = Fold5-class bar (Vulkan 1.3 + dynamic rendering + 4+ queues + 4+ big
// cores + 8+ GB RAM); anything else is Base. Tier only tunes defaults; menus
// must still check per-feature availability (a Base panel can still do 120 Hz).
enum class Tier : std::uint8_t { Base, High };

struct FeatureGate {
    const char* id;        // stable settings key fragment, e.g. "framegen_fsr3"
    const char* title;     // short menu label
    Status status;         // code maturity (hardware-independent)
    const char* validated_on;  // "V2244", "V2244-probe", "linux-ctest", "audit-04-proto", "none", "n/a"
    std::string (*reason_for)(const DeviceCaps&);  // "" = capability-available
    const char* default_base;                      // default on Base tier when usable ("on"/"off")
    const char* default_high;                      // default on High tier when usable ("on"/"off")
    const char* note;  // pending-work/experimental caveat shown when usable but not Implemented (or null)
};

Tier tier_for(const DeviceCaps& caps);
bool feature_available(const FeatureGate& f, const DeviceCaps& caps);
const char* default_for(const FeatureGate& f, Tier tier, const DeviceCaps& caps);
std::string unavailable_reason(const FeatureGate& f, const DeviceCaps& caps);
int suggested_workers(const DeviceCaps& caps);  // job-system thread budget from topology

const FeatureGate* find_feature(const char* id);  // null when unknown
std::size_t feature_count();
const FeatureGate& feature_at(std::size_t i);

// [CAPS]-prefixed per-feature dump (tier line first) for logcat; the
// orchestrator greps `feature id=<name>` lines.
std::string features_log(const DeviceCaps& caps);

}  // namespace ma::host::caps
