// Linux ctest for the high-fps correctness layer (HIGHFPS task):
// the auto-clamp state machine (fake mission/school/minigame/cutscene flags)
// and every ported math term. The pure functions live in
// host/src/native/highfps.cpp, compiled here with HIGHFPS_LOGIC_ONLY so the
// test needs no guest memory, no remill headers and no host libraries.

#include "check.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ma::host::native::highfps {

float timestep_ratio(float time_step);
float friction_scaled(float base, float time_step);
float swim_shift_scale(float time_step);
void buoyancy_terms(float immersion, float buoyancy, float mass, float vz, float time_step, float* stored,
                    float* compare, float* mass_times_vz);
int script_class(const char* name);
int clamp_reason(int cutscene, int letterbox, int blocked_script, int drugs_indoor);
int effective_limit(int configured, int blocked);
const char* block_text(int reason);

struct ScriptListReads {
    uint32_t (*next)(uint32_t addr);
    void (*name)(uint32_t addr, char out[8]);
};
int classify_script_list(uint32_t head, ScriptListReads reads, int32_t game_area);

} // namespace ma::host::native::highfps

namespace {

using namespace ma::host::native::highfps;

constexpr float kOrig = 50.0f / 30.0f;

bool near(float a, float b, float eps = 1e-6f) { return std::fabs(a - b) <= eps; }

void test_timestep_ratio() {
    CHECK(timestep_ratio(kOrig) == 1.0f);
    CHECK(near(timestep_ratio(kOrig * 0.5f), 0.5f));
    CHECK(near(timestep_ratio(kOrig * 2.0f), 2.0f));
    CHECK(timestep_ratio(0.0f) == 1.0f);
    CHECK(timestep_ratio(-1.0f) == 1.0f);
    CHECK(timestep_ratio(std::numeric_limits<float>::infinity()) == 1.0f);
    CHECK(timestep_ratio(std::numeric_limits<float>::quiet_NaN()) == 1.0f);
}

void test_friction_scale() {
    // At 30 fps the factor is exactly 1, so the pushed value is bit-identical.
    CHECK(friction_scaled(0.9f, kOrig) == 0.9f);
    CHECK(near(friction_scaled(0.9f, kOrig * 0.5f), 0.45f));
    CHECK(near(friction_scaled(2.0f, kOrig * 2.0f), 4.0f));
    CHECK(friction_scaled(0.9f, 0.0f) == 0.9f);
}

void test_swim_shift_scale() {
    CHECK(swim_shift_scale(kOrig) == 1.0f);
    CHECK(swim_shift_scale(kOrig * 2.0f) == 1.0f);
    CHECK(near(swim_shift_scale(kOrig * 0.5f), 2.0f));
    CHECK(swim_shift_scale(0.0f) == 1.0f);
    CHECK(swim_shift_scale(-0.5f) == 1.0f);
}

void test_buoyancy_terms() {
    float stored = 0.0f;
    float compare = 0.0f;
    float massvz = 0.0f;
    buoyancy_terms(0.5f, 2.0f, 1000.0f, 3.0f, kOrig, &stored, &compare, &massvz);
    // 30 fps: identical to the stock impulse, factor by factor.
    float stock = 0.5f * 2.0f * kOrig;
    CHECK(stored == stock);
    CHECK(compare == stock * 4.0f);
    CHECK(massvz == 1000.0f * 3.0f);
    buoyancy_terms(0.5f, 2.0f, 1000.0f, 3.0f, kOrig * 0.5f, &stored, &compare, &massvz);
    CHECK(near(stored, stock * 0.5f));
    CHECK(compare == stock * 4.0f);
    CHECK(massvz == 1000.0f * 3.0f);
}

void test_script_class() {
    char name[8];
    auto cls = [&](const char* s) {
        std::memset(name, 0, 8);
        std::memcpy(name, s, std::min<std::size_t>(std::strlen(s), 8));
        return script_class(name);
    };
    CHECK(cls("DSKOOL") == 1);
    CHECK(cls("BOAT") == 1);
    CHECK(cls("BSKOOL") == 1);
    CHECK(cls("POOL2") == 1);
    CHECK(cls("GFSEX") == 1);
    CHECK(cls("dskool") == 1);
    CHECK(cls("DRUGS1") == 2);
    CHECK(cls("INTRO") == 0);
    CHECK(cls("SWEET1") == 0);
    CHECK(cls("DSKOOLX") == 0);
    CHECK(cls("") == 0);
}

void test_clamp_reason() {
    CHECK(clamp_reason(0, 0, 0, 0) == 0);
    CHECK(clamp_reason(1, 0, 0, 0) == 1);
    CHECK(clamp_reason(0, 1, 0, 0) == 2);
    CHECK(clamp_reason(0, 0, 1, 0) == 3);
    CHECK(clamp_reason(0, 0, 0, 1) == 4);
    CHECK(clamp_reason(1, 1, 1, 1) == 1);
    CHECK(clamp_reason(0, 1, 1, 0) == 2);
    CHECK(clamp_reason(0, 0, 1, 1) == 3);
}

void test_effective_limit() {
    CHECK(effective_limit(60, 0) == 60);
    CHECK(effective_limit(60, 1) == 30);
    CHECK(effective_limit(30, 0) == 30);
    CHECK(effective_limit(30, 1) == 30);
    CHECK(effective_limit(0, 0) == 0);
    CHECK(effective_limit(0, 1) == 30);
    CHECK(effective_limit(200, 1) == 30);
    CHECK(effective_limit(25, 1) == 25);
}

void test_block_text() {
    CHECK(std::strcmp(block_text(0), "unknown") == 0);
    CHECK(std::strcmp(block_text(1), "cutscene") == 0);
    CHECK(std::strcmp(block_text(2), "letterbox borders") == 0);
    CHECK(std::strcmp(block_text(3), "school/minigame script") == 0);
    CHECK(std::strcmp(block_text(4), "indoor mission script") == 0);
}

// Fake guest memory for the running-script list walk: each node is
// next(+0) + 8-byte name(+8), like CRunningScript. The head pointer is the
// value the host reads from the active-script head (0x00a8b42c), so the first
// node itself must be examined (no double dereference).
namespace fake_mem {
constexpr uint32_t kBase = 0x1000;
std::vector<uint8_t> bytes;
uint32_t cursor = kBase;

uint32_t alloc_node(const char* name, uint32_t next) {
    uint32_t at = cursor;
    cursor += 16;
    bytes.resize(cursor - kBase);
    std::memcpy(&bytes[at - kBase], &next, 4);
    char n[8] = {};
    std::memcpy(n, name, std::min<std::size_t>(std::strlen(name), 8));
    std::memcpy(&bytes[at - kBase + 8], n, 8);
    return at;
}

uint32_t next(uint32_t addr) {
    uint32_t v = 0;
    std::memcpy(&v, &bytes[addr - kBase], 4);
    return v;
}

void name(uint32_t addr, char out[8]) { std::memcpy(out, &bytes[addr - kBase], 8); }

void reset() {
    bytes.clear();
    cursor = kBase;
}

} // namespace fake_mem

void test_classify_script_list() {
    using namespace fake_mem;
    const ScriptListReads reads{next, name};
    // Empty list: no clamp.
    reset();
    CHECK(classify_script_list(0, reads, 1) == 0);
    // Head node itself is examined (single dereference of the head pointer).
    reset();
    CHECK(classify_script_list(alloc_node("DSKOOL", 0), reads, 1) == 3);
    reset();
    CHECK(classify_script_list(alloc_node("INTRO", 0), reads, 1) == 0);
    // Case-insensitive school name deeper in the list.
    reset();
    uint32_t second = alloc_node("boat", 0);
    uint32_t head = alloc_node("INTRO", second);
    CHECK(classify_script_list(head, reads, 1) == 3);
    // Indoor Just-Business mission only clamps inside an interior area.
    reset();
    CHECK(classify_script_list(alloc_node("DRUGS1", 0), reads, 1) == 4);
    reset();
    CHECK(classify_script_list(alloc_node("DRUGS1", 0), reads, 0) == 0);
    // Walk is capped at 256 nodes: a blocklisted script past the cap is missed.
    reset();
    uint32_t tail = alloc_node("DSKOOL", 0);
    for (int i = 0; i < 300; ++i) {
        tail = alloc_node("INTRO", tail);
    }
    CHECK(classify_script_list(tail, reads, 1) == 0);
    reset();
}

} // namespace

int main() {
    test_timestep_ratio();
    test_friction_scale();
    test_swim_shift_scale();
    test_buoyancy_terms();
    test_script_class();
    test_clamp_reason();
    test_effective_limit();
    test_block_text();
    test_classify_script_list();
    return ma::test::finish("highfps");
}
