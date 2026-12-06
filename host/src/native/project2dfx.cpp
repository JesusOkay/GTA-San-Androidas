#include "native/graphics.hpp"
#include "natives.hpp"
#include "project2dfx.hpp"

#include "../gfx/d3d9.hpp"
#include "../gfx/renderer.hpp"
#include "../mod_settings.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ma::host::native {

namespace {

constexpr unsigned char kSaLodLightsDat[] = {
#include "salodlights_dat.inc"
};

constexpr uint32_t kGetModelInfo = 0x004c5940;
constexpr uint32_t kModelInfoPtrsOperand = 0x0049db85;
constexpr uint32_t kFindOrientationForTrafficLightType = 0x0049d520;
constexpr uint32_t kLightForCars1Visual = 0x0049d350;
constexpr uint32_t kLightForCars2Visual = 0x0049d3a0;
constexpr uint32_t kGetIsTimeInRange = 0x0052cee0;
constexpr uint32_t kAddPointLight = 0x007000e0;
constexpr uint32_t kRwIm2DRenderPrimitive = 0x00734e90;
constexpr uint32_t kRwIm3DTransform = 0x007ef450;
constexpr uint32_t kRwIm3DRenderIndexedPrimitive = 0x007ef550;
constexpr uint32_t kRwIm3DEnd = 0x007ef520;
constexpr uint32_t kCalcScreenCoors = 0x0070ce30;
constexpr uint32_t kRwEngineInstance = 0x00c97b24;

constexpr uint32_t kTheCamera = 0x00b6f028;
constexpr uint32_t kScene = 0x00c17038;
constexpr uint32_t kRsGlobalWidth = 0x00c17044;
constexpr uint32_t kRsGlobalHeight = 0x00c17048;
constexpr uint32_t kCoronaTextures = 0x00c3e000;
constexpr uint32_t kNearClipZ = 0x00c3efa0;
constexpr uint32_t kFarClipZ = 0x00c3ef9c;
constexpr uint32_t kSpriteNearScreenZ = 0x00c4b8d8;
constexpr uint32_t kSpriteFarScreenZ = 0x00c4b8d4;
constexpr uint32_t kTimeInMillisecondsPauseMode = 0x00b7cb7c;
constexpr uint32_t kTimeStep = 0x00b7cb5c;
constexpr uint32_t kClockHours = 0x00b70153;
constexpr uint32_t kClockMinutes = 0x00b70152;
constexpr uint32_t kCurrentFarClip = 0x00b7c4f0;
constexpr uint32_t kCurrentSpriteBrightness = 0x00b7c4e4;
constexpr uint32_t kCurrentSpriteSize = 0x00b7c4e0;
constexpr uint32_t kFov = 0x008d5038;
constexpr uint32_t kCurrArea = 0x00b72914;
constexpr uint32_t kFoggyness = 0x00c81300;

constexpr uint32_t kRsTextureRaster = 1;
constexpr uint32_t kRsShadeMode = 7;
constexpr uint32_t kRsZTest = 6;
constexpr uint32_t kRsZWrite = 8;
constexpr uint32_t kRsSrcBlend = 10;
constexpr uint32_t kRsDestBlend = 11;
constexpr uint32_t kRsVertexAlpha = 12;
constexpr uint32_t kRsFog = 14;
constexpr uint32_t kRsCullMode = 20;
constexpr uint32_t kRsAlphaTestFunction = 29;
constexpr uint32_t kRsAlphaTestFunctionRef = 30;
constexpr uint32_t kBlendOne = 2;
constexpr uint32_t kCullNone = 1;
constexpr uint32_t kAlphaTestGreaterEqual = 7;
constexpr uint32_t kPrimTriList = 3;

constexpr int kNumCoronas = 50000;
constexpr uint16_t kAdditionalCoronas = 65534;
constexpr float kTrafficLightSize = 0.45f;
constexpr float kGameCoronaRange = 300.0f;
constexpr float kTrafficRange = 550.0f;
constexpr float kLampPull = 0.8f;
constexpr float kSpriteScale = 0.1f;
constexpr float kCoronaRadiusBase = 0.5f;
constexpr float kAlphaNearMinMult = 0.50f;
constexpr float kAlphaReachOneAt = 150.0f;
constexpr float kAlphaBoostStartAt = 150.0f;
constexpr float kAlphaFarBoostMax = 4.0f;
constexpr float kReferenceFarClip = 1000.0f;
constexpr uint32_t kVertexSize = 28;
constexpr uint32_t kBatchVertices = 6 * 1024;
constexpr uint32_t kFirstCoronaId = 0x100;
constexpr float kGamePoolIntensity = 0.00390625f;
constexpr float kDistantPoolIntensity = 2.0f * 0.00390625f;
constexpr float kPoolHeight = 3.0f;
constexpr float kSearchlightVisibility = 0.4f;
constexpr uint32_t kIm3DVertexSize = 36;
constexpr float kMaxViewDistance = 500.0f;
constexpr float kMaxDrawDistance = 1.5f;
constexpr float kMaxDetailDistance = 1.5f;
// 0.5 is the lowest validated value on V2244: fewer draws, no hang.
constexpr float kMinDrawDistance = 0.5f;
constexpr uint32_t kCurrentFogStart = 0x00b7c4f4;
constexpr uint32_t kUnderwaterness = 0x00c8132c;
constexpr uint32_t kCutsceneRunning = 0x00b5f851;
constexpr uint32_t kInTunnelness = 0x00c81334;
constexpr uint32_t kExitEnterState = 0x0096a7cc;
constexpr uint32_t kCameraLodMultiplier = 0x00b6f118;
constexpr uint32_t kRendererFarRadius = 0x00b76848;
constexpr uint32_t kFadeWidth = 0x00858ba4;
constexpr uint32_t kLodlessFadeThreshold = 0x00858a28;
constexpr uint32_t kLodlessFadeScale = 0x00863e0c;
constexpr uint32_t kLodlessFadeBase = 0x0085862c;
constexpr uint32_t kGrassFar = 0x008d132c;
constexpr uint32_t kGrassLowQualityScale = 0x00858b8c;
constexpr uint32_t kVisualQuality = 0x00a9ae54;
constexpr uint32_t kEntityBigBuilding = 1u << 8;
constexpr uint32_t kEntityDontStream = 1u << 19;
constexpr uint32_t kEntityProcObject = 1u << 26;

enum BlinkType { kDefault, kRandomFlashing, k1sOn1sOff, k2sOn2sOff, k3sOn3sOff, k4sOn4sOff, k5sOn5sOff, k6sOn4sOff };

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct Rgba {
    uint8_t r = 0, g = 0, b = 0, a = 0;
};

struct Pool {
    float size = 0;
    float intensity = 0;
    Rgba colour;
};

struct DatLight {
    Vec3 local;
    Pool pool;
    bool pool_texture = false;
    Rgba colour;
    float size = 0;
    float draw_distance = 0;
    int show_mode = 0;
    int no_distance = 0;
    int searchlight = 0;
};

struct Lamp {
    Vec3 pos;
    Vec3 local;
    Rgba colour;
    float size = 0;
    int show_mode = 0;
    int no_distance = 0;
    int searchlight = 0;
    float heading = 0;
    float object_draw_distance = 0;
    uint8_t traffic_type = 2;
    uint8_t traffic_state = 3;
    float game_range = 0;
    int32_t entity = -1;
    float game_fade = 0;
    Pool pool;
    bool pool_texture = false;
    float pool_base_z = std::numeric_limits<float>::quiet_NaN();
    uint16_t pool_model = 0;
    float axis_x = 0;
    float axis_y = 0;
};

struct PoolDraw {
    uint32_t lamp;
    float distance;
    float r, g, b;
    float axis_x, axis_y;
};

struct Corona {
    uint32_t id = 0;
    Vec3 pos;
    float size = 0;
    float range = 0;
    float pull = 0;
    float handover_range = 0;
    float handover_game = 0;
    uint8_t r = 0, g = 0, b = 0;
    uint8_t intensity = 0;
    uint8_t tex = 0;
    uint8_t registered = 0;
    bool just_created = false;
};

struct State {
    std::map<uint32_t, DatLight> dat;
    std::vector<Lamp> lamps;
    bool catching = false;
    bool render = true;
    bool pools = true;
    bool searchlights = true;
    p2::Traffic traffic = p2::Traffic::vehicles;
    float shadow_distance = 4.0f;
    float view_distance = 0.0f;
    float draw_distance = 1.0f;
    float detail_distance = 1.0f;
    float normal_cap = 300.0f;
    float view_current = 0.0f;
    float far_clip_multiplier = 1.0f;
    float saved_far = 0.0f, saved_fog = 0.0f, applied_far = 0.0f, applied_fog = 0.0f;
    bool view_modified = false;
    float radius_multiplier = kCoronaRadiusBase;
    std::vector<PoolDraw> pool_draws;
    std::unordered_map<uint64_t, int32_t> entity_keys;
    std::vector<uint32_t> last_processed;
    uint32_t frame = 16;
    std::vector<Corona> coronas;
    std::vector<uint32_t> free_slots;
    std::unordered_map<uint32_t, uint32_t> used;
    std::vector<uint32_t> traffic_lamps;
    uint8_t frame_stamp = 1;
    uint32_t drawn = 0;
    uint64_t renders = 0;
    uint64_t logged_at = 0;
};

void read_settings(State& st);

State& state() {
    static State st = [] {
        State s;
        read_settings(s);
        return s;
    }();
    return st;
}

uint32_t key_of(uint16_t model, uint16_t index) { return static_cast<uint32_t>(model) << 16 | index; }

void log_once(std::atomic<bool>& flag, const char* text) {
    if (!flag.exchange(true)) {
        std::fprintf(stderr, "[P2] %s\n", text);
    }
}

uint32_t stack_arg(GuestState& s, unsigned index) { return mem::read<uint32_t>(esp(s) + 4 + 4 * index); }

void return_to_caller(GuestState& s) {
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 4;
}

struct SavedScratch {
    explicit SavedScratch(GuestState& s)
        : s_(s), eax_(eax(s)), ecx_(ecx(s)), edx_(edx(s)), ebx_(ebx(s)), esi_(esi(s)), edi_(edi(s)), ebp_(ebp(s)) {}
    ~SavedScratch() {
        eax(s_) = eax_;
        ecx(s_) = ecx_;
        edx(s_) = edx_;
        ebx(s_) = ebx_;
        esi(s_) = esi_;
        edi(s_) = edi_;
        ebp(s_) = ebp_;
    }
    GuestState& s_;
    uint32_t eax_, ecx_, edx_, ebx_, esi_, edi_, ebp_;
};

Vec3 read_vec(uint32_t addr) { return {mem::read<float>(addr), mem::read<float>(addr + 4), mem::read<float>(addr + 8)}; }

Vec3 placeable_coords(uint32_t placeable) {
    uint32_t matrix = mem::read<uint32_t>(placeable + 0x14);
    return matrix ? read_vec(matrix + 0x30) : read_vec(placeable + 0x4);
}

uint32_t model_info(uint16_t model) {
    uint32_t table = mem::read<uint32_t>(kModelInfoPtrsOperand);
    return mem::read<uint32_t>(table + 4u * model);
}

uint32_t guest_string(std::string_view text) {
    static uint32_t buffer = 0;
    static uint32_t capacity = 0;
    if (text.size() + 1 > capacity) {
        allocator().free(buffer);
        capacity = static_cast<uint32_t>(std::max<size_t>(64, text.size() + 1));
        buffer = allocator().alloc(capacity);
    }
    mem::write_cstr(buffer, text);
    return buffer;
}

void read_settings(State& st) {
    st.render = mod_settings().flag("project2dfx.distant_lights");
    st.pools = mod_settings().flag("project2dfx.distant_light_shadows");
    st.searchlights = mod_settings().flag("project2dfx.searchlights");
    const auto traffic = mod_settings().choice("project2dfx.distant_traffic");
    st.traffic = traffic == "off" ? p2::Traffic::off : traffic == "lights" ? p2::Traffic::lights : p2::Traffic::vehicles;
    st.shadow_distance = std::clamp(static_cast<float>(mod_settings().number("project2dfx.shadow_distance")), 1.0f, 8.0f);
    st.radius_multiplier =
        kCoronaRadiusBase * std::clamp(static_cast<float>(mod_settings().number("project2dfx.distant_light_size")), 0.25f, 4.0f);
    st.view_distance = std::clamp(static_cast<float>(mod_settings().number("project2dfx.view_distance")), 0.0f, kMaxViewDistance);
    st.draw_distance = std::clamp(static_cast<float>(mod_settings().number("project2dfx.draw_distance")), kMinDrawDistance, kMaxDrawDistance);
    st.detail_distance =
        std::clamp(static_cast<float>(mod_settings().number("project2dfx.detail_distance")), 1.0f, kMaxDetailDistance);
    st.normal_cap = 300.0f * st.detail_distance;
}

uint64_t entity_key(const Vec3& p) {
    auto q = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::lround(v * 16.0f)) & 0x1FFFFF); };
    return q(p.x) | q(p.y) << 21 | q(p.z) << 42;
}

void load_dat(GuestState& s) {
    auto& st = state();
    st.lamps.clear();
    st.entity_keys.clear();
    st.last_processed.clear();
    st.dat.clear();
    std::string_view text(reinterpret_cast<const char*>(kSaLodLightsDat), sizeof(kSaLodLightsDat));
    uint32_t id_cell = allocator().alloc(4);
    uint16_t model = 0xFFFF;
    uint16_t index = 0;
    size_t models = 0;
    while (!text.empty()) {
        size_t end = text.find('\n');
        std::string line(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos) {
            continue;
        }
        line.erase(0, start);
        if (line[0] == '#') {
            continue;
        }
        if (line[0] == '%') {
            index = 0;
            if (line != "%additional_coronas") {
                mem::write<uint32_t>(id_cell, 0);
                guest_call<Conv::cdecl_, uint32_t>(s, kGetModelInfo, guest_string(std::string_view(line).substr(1)), id_cell);
                model = static_cast<uint16_t>(mem::read<uint32_t>(id_cell));
            } else {
                model = kAdditionalCoronas;
            }
            ++models;
            continue;
        }
        float ox = 0, oy = 0, oz = 0, size = 0, draw = 0;
        unsigned r = 0, g = 0, b = 0, a = 0;
        int show = 0, no_distance = 0, searchlight = 0;
        char texture[25] = {};
        float pool_size = 0, pool_intensity = 0, pool_depth = 0;
        unsigned pr = 0, pg = 0, pb = 0;
        int fields = std::sscanf(line.c_str(), "%u %u %u %u %f %f %f %f %f %d %d %d %24s %f %f %f %u %u %u", &r, &g, &b, &a, &ox,
                                 &oy, &oz, &size, &draw, &show, &no_distance, &searchlight, texture, &pool_size,
                                 &pool_intensity, &pool_depth, &pr, &pg, &pb);
        if ((fields != 12 && fields != 19) || r > 255 || g > 255 || b > 255 || a > 255 || !std::isfinite(ox) || !std::isfinite(oy) ||
            !std::isfinite(oz) || !std::isfinite(size) || !std::isfinite(draw)) {
            continue;
        }
        DatLight light;
        light.local = {ox, oy, oz};
        light.colour = {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), static_cast<uint8_t>(a)};
        light.size = size;
        light.draw_distance = draw;
        light.show_mode = show;
        light.no_distance = no_distance;
        light.searchlight = searchlight;
        if (fields == 19 && texture[0] != '-' && std::isfinite(pool_size) && pool_size > 0.0f && pool_size <= 30.0f &&
            std::isfinite(pool_intensity) && pool_intensity > 0.0f && pool_intensity <= 255.0f && std::isfinite(pool_depth) &&
            pool_depth > 0.0f && pool_depth <= 255.0f && pr <= 255 && pg <= 255 && pb <= 255 && !(pr > pg * 2 && pr > pb * 2)) {
            light.pool_texture = true;
            light.pool.size = pool_size;
            light.pool.intensity = pool_intensity;
            light.pool.colour = {static_cast<uint8_t>(pr), static_cast<uint8_t>(pg), static_cast<uint8_t>(pb), 255};
        }
        st.dat.emplace(key_of(model, index++), light);
    }
    allocator().free(id_cell);
    st.catching = true;
    std::fprintf(stderr, "[P2] LOD lights: %zu lights for %zu models read from SALodLights.dat\n", st.dat.size(), models);
}

bool is_lamppost(uint16_t model) {
    const auto& dat = state().dat;
    auto it = dat.lower_bound(key_of(model, 0));
    return it != dat.end() && it->first >> 16 == model;
}

Lamp make_lamp(const Vec3& pos, const DatLight& d, int searchlight, float heading, float draw) {
    Lamp lamp;
    lamp.pos = pos;
    lamp.local = d.local;
    lamp.colour = d.colour;
    lamp.size = d.size;
    lamp.show_mode = d.show_mode;
    lamp.no_distance = d.no_distance;
    lamp.searchlight = searchlight;
    lamp.heading = heading;
    lamp.object_draw_distance = draw;
    lamp.pool = d.pool;
    lamp.pool_texture = d.pool_texture;
    const Rgba& c = d.colour;
    if (c.r >= 250 && c.g >= 100 && c.b <= 150) {
        lamp.traffic_state = 1;
    } else if (c.r >= 250 && c.g < 100 && c.b == 0) {
        lamp.traffic_state = 2;
    } else if (c.r == 0 && c.g >= 250 && c.b == 0) {
        lamp.traffic_state = 0;
    }
    return lamp;
}

void attach_entity(size_t first, const Vec3& entity_pos, uint16_t model) {
    auto& st = state();
    if (first >= st.lamps.size()) {
        return;
    }
    auto [it, inserted] = st.entity_keys.try_emplace(entity_key(entity_pos), static_cast<int32_t>(st.last_processed.size()));
    if (inserted) {
        st.last_processed.push_back(0);
    }
    for (size_t i = first; i < st.lamps.size(); ++i) {
        st.lamps[i].entity = it->second;
        st.lamps[i].game_range = kGameCoronaRange;
        st.lamps[i].pool_model = model;
    }
}

void register_lamppost(GuestState& s, uint32_t entity) {
    auto& st = state();
    uint16_t model = mem::read<uint16_t>(entity + 0x22);
    Vec3 t = read_vec(entity + 0x4);
    float heading = mem::read<float>(entity + 0x10);
    if (t.x == 0.0f && t.y == 0.0f) {
        return;
    }
    float c = std::cos(heading);
    float sn = std::sin(heading);
    uint32_t info = model_info(model);
    float height = 0.0f;
    float model_draw = 0.0f;
    float base_z = std::numeric_limits<float>::quiet_NaN();
    if (info) {
        model_draw = mem::read<float>(info + 0x18);
        if (uint32_t col = mem::read<uint32_t>(info + 0x14)) {
            height = mem::read<float>(col + 0x14) - mem::read<float>(col + 0x8);
            base_z = t.z + mem::read<float>(col + 0x8);
        }
    }
    size_t first = st.lamps.size();
    auto end = st.dat.upper_bound(key_of(model, 0xFFFF));
    for (auto it = st.dat.lower_bound(key_of(model, 0)); it != end; ++it) {
        const DatLight& d = it->second;
        Vec3 world{t.x + c * d.local.x - sn * d.local.y, t.y + sn * d.local.x + c * d.local.y, t.z + d.local.z};
        Lamp lamp = make_lamp(world, d, d.searchlight ? static_cast<int>(height) : 0, heading,
                              info ? std::min(d.draw_distance, model_draw) : d.draw_distance);
        if (d.size == kTrafficLightSize) {
            float degrees = guest_call<Conv::cdecl_, float>(s, kFindOrientationForTrafficLightType, entity);
            lamp.traffic_type = (degrees > 60.0f && degrees < 150.0f) || (degrees > 240.0f && degrees < 330.0f) ? 1 : 2;
        }
        lamp.pool_base_z = base_z;
        st.lamps.push_back(lamp);
    }
    attach_entity(first, t, model);
}

Memory* load_object_instance(GuestState& s, uint32_t, Memory* m) {
    static std::atomic<bool> reached = false;
    uint32_t entity = guest_call<Conv::cdecl_, uint32_t>(s, redirect_original(), stack_arg(s, 0), stack_arg(s, 1));
    auto& st = state();
    if (entity && st.catching && is_lamppost(mem::read<uint16_t>(entity + 0x22))) {
        SavedScratch saved(s);
        register_lamppost(s, entity);
        log_once(reached, "LOD lights: a lamppost instance was captured");
    }
    eax(s) = entity;
    return_to_caller(s);
    return m;
}

uint32_t load_level_dat(GuestState& s, uint32_t pc) {
    SavedScratch saved(s);
    load_dat(s);
    return pc;
}

void corona_init() {
    auto& st = state();
    st.coronas.assign(kNumCoronas, {});
    st.free_slots.clear();
    st.free_slots.reserve(kNumCoronas);
    for (uint32_t i = kNumCoronas; i-- > 0;) {
        st.free_slots.push_back(i);
    }
    st.used.clear();
    st.used.reserve(kNumCoronas);
}

void release_slot(uint32_t slot) {
    auto& st = state();
    auto& c = st.coronas[slot];
    st.used.erase(c.id);
    c.id = 0;
    c.intensity = 0;
    st.free_slots.push_back(slot);
}

bool pool_eligible(const Lamp& lamp) {
    return lamp.entity >= 0 && !lamp.show_mode && lamp.traffic_type == 2 && lamp.pool.size > 0.0f && lamp.pool.intensity > 0.0f;
}

void compute_pool_axes() {
    auto& st = state();
    std::map<std::pair<int, int>, std::vector<size_t>> cells;
    auto cell_of = [](const Lamp& l) {
        return std::pair<int, int>{static_cast<int>(std::floor(l.pos.x / 80.0f)), static_cast<int>(std::floor(l.pos.y / 80.0f))};
    };
    for (size_t i = 0; i < st.lamps.size(); ++i) {
        if (pool_eligible(st.lamps[i])) {
            cells[cell_of(st.lamps[i])].push_back(i);
        }
    }
    for (size_t i = 0; i < st.lamps.size(); ++i) {
        Lamp& lamp = st.lamps[i];
        if (!pool_eligible(lamp)) {
            continue;
        }
        auto [x, y] = cell_of(lamp);
        float nearest = 80.0f * 80.0f;
        for (int cy = y - 1; cy <= y + 1; ++cy) {
            for (int cx = x - 1; cx <= x + 1; ++cx) {
                auto cell = cells.find({cx, cy});
                if (cell == cells.end()) {
                    continue;
                }
                for (size_t j : cell->second) {
                    const Lamp& other = st.lamps[j];
                    if (other.entity == lamp.entity || other.pool_model != lamp.pool_model ||
                        std::abs(other.pos.z - lamp.pos.z) > 6.0f || std::abs(std::cos(other.heading - lamp.heading)) < 0.95f) {
                        continue;
                    }
                    const float dx = other.pos.x - lamp.pos.x;
                    const float dy = other.pos.y - lamp.pos.y;
                    const float d = dx * dx + dy * dy;
                    if (d < 20.0f * 20.0f || d >= nearest) {
                        continue;
                    }
                    nearest = d;
                    const float inverse = 1.0f / std::sqrt(d);
                    lamp.axis_x = dx * inverse;
                    lamp.axis_y = dy * inverse;
                }
            }
        }
    }
}

float far_weight(float distance) {
    const float t = std::clamp((distance - 100.0f) / 300.0f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float pool_colour(float value, float distance) {
    const float distant = value * 3.0f;
    return value + (distant / (1.0f + distant / 96.0f) - value) * far_weight(distance);
}

uint32_t moving_things_init(GuestState&, uint32_t pc) {
    auto& st = state();
    corona_init();
    auto end = st.dat.upper_bound(key_of(kAdditionalCoronas, 0xFFFF));
    for (auto it = st.dat.lower_bound(key_of(kAdditionalCoronas, 0)); it != end; ++it) {
        st.lamps.push_back(make_lamp(it->second.local, it->second, it->second.searchlight, 0.0f, 0.0f));
    }
    st.catching = false;
    st.lamps.shrink_to_fit();
    st.dat.clear();
    st.traffic_lamps.clear();
    for (size_t i = 0; i < st.lamps.size(); ++i) {
        if (st.lamps[i].size == kTrafficLightSize) {
            st.traffic_lamps.push_back(static_cast<uint32_t>(i));
        }
    }
    compute_pool_axes();
    p2::traffic_init();
    size_t pools = std::count_if(st.lamps.begin(), st.lamps.end(), [](const Lamp& l) { return pool_eligible(l); });
    size_t searchlights = std::count_if(st.lamps.begin(), st.lamps.end(), [](const Lamp& l) { return l.searchlight != 0; });
    std::fprintf(stderr, "[P2] LOD lights: %zu lamps registered (%zu traffic lights, %zu entities, %zu light pools, %zu searchlights)\n",
                 st.lamps.size(), st.traffic_lamps.size(), st.last_processed.size(), pools, searchlights);
    return pc;
}

uint32_t moving_things_shutdown(GuestState&, uint32_t pc) {
    auto& st = state();
    p2::traffic_shutdown();
    for (auto& c : st.coronas) {
        c = {};
    }
    st.used.clear();
    st.free_slots.clear();
    for (uint32_t i = static_cast<uint32_t>(st.coronas.size()); i-- > 0;) {
        st.free_slots.push_back(i);
    }
    return pc;
}

uint32_t process_lights_for_entity(GuestState& s, uint32_t pc) {
    auto& st = state();
    if (st.entity_keys.empty()) {
        return pc;
    }
    auto it = st.entity_keys.find(entity_key(placeable_coords(ecx(s))));
    if (it != st.entity_keys.end()) {
        st.last_processed[static_cast<size_t>(it->second)] = st.frame;
    }
    return pc;
}

bool entity_processed(int32_t entity) {
    auto& st = state();
    return entity >= 0 && st.frame - st.last_processed[static_cast<size_t>(entity)] <= 1;
}

void register_corona(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a, const Vec3& pos, float size, float range, int type,
                     float pull, float handover_range, float handover_game, const Vec3& cam) {
    auto& st = state();
    if (type < 0 || type >= 9) {
        return;
    }
    float dx = cam.x - pos.x;
    float dy = cam.y - pos.y;
    float dist_sq = dx * dx + dy * dy;
    if (range * range < dist_sq) {
        return;
    }
    Corona* c = nullptr;
    auto it = st.used.find(id);
    if (it != st.used.end()) {
        c = &st.coronas[it->second];
        if (c->intensity == 0 && a == 0) {
            release_slot(it->second);
            return;
        }
    } else {
        if (!a) {
            return;
        }
        if (st.free_slots.empty()) {
            uint32_t farthest = UINT32_MAX;
            float farthest_sq = 0.0f;
            for (const auto& [used_id, slot] : st.used) {
                const auto& other = st.coronas[slot];
                float cx = cam.x - other.pos.x;
                float cy = cam.y - other.pos.y;
                float d = cx * cx + cy * cy;
                if (d > farthest_sq) {
                    farthest_sq = d;
                    farthest = slot;
                }
            }
            if (farthest == UINT32_MAX || farthest_sq <= dist_sq) {
                return;
            }
            release_slot(farthest);
        }
        uint32_t slot = st.free_slots.back();
        st.free_slots.pop_back();
        st.used.emplace(id, slot);
        c = &st.coronas[slot];
        c->just_created = true;
        c->id = id;
    }
    c->r = r;
    c->g = g;
    c->b = b;
    c->intensity = a;
    c->pos = pos;
    c->size = size;
    c->range = range;
    c->tex = static_cast<uint8_t>(type);
    c->registered = st.frame_stamp;
    c->pull = pull;
    c->handover_range = handover_range;
    c->handover_game = handover_game;
}

void touch_corona(uint32_t id) {
    auto& st = state();
    auto it = st.used.find(id);
    if (it != st.used.end()) {
        st.coronas[it->second].registered = st.frame_stamp;
    }
}

void update_coronas() {
    auto& st = state();
    std::vector<uint32_t> stale;
    for (const auto& [id, slot] : st.used) {
        auto& c = st.coronas[slot];
        if (c.registered != st.frame_stamp) {
            c.intensity = 0;
        }
        if (!c.intensity && !c.just_created) {
            stale.push_back(slot);
        }
        c.just_created = false;
    }
    for (uint32_t slot : stale) {
        release_slot(slot);
    }
}

float pulse(uint32_t time, uint32_t on, uint32_t off) {
    uint32_t phase = time % (on + off);
    if (phase >= on) {
        return 0.0f;
    }
    float edge = std::min(500.0f, static_cast<float>(on) * 0.5f);
    float fade = std::clamp(std::min(static_cast<float>(phase), static_cast<float>(on - phase)) / edge, 0.0f, 1.0f);
    return fade * fade * (3.0f - 2.0f * fade);
}

float lamp_fade() {
    const int hours = mem::read<uint8_t>(kClockHours);
    const float m = static_cast<float>(hours) * 60.0f + mem::read<uint8_t>(kClockMinutes);
    if (m < 360.0f) {
        return 1.0f;
    }
    if (m < 420.0f) {
        return (420.0f - m) / 60.0f;
    }
    if (m < 1200.0f) {
        return 0.0f;
    }
    if (m >= 1260.0f) {
        return 1.0f;
    }
    return 1.0f - (1260.0f - m) / 60.0f;
}

void register_lod_lights(GuestState& s) {
    auto& st = state();
    ++st.frame;
    st.pool_draws.clear();
    const bool night = (guest_call<Conv::cdecl_, uint32_t>(s, kGetIsTimeInRange, 20u, 7u) & 0xff) != 0;
    if (mem::read<int32_t>(kCurrArea) != 0) {
        update_coronas();
        return;
    }
    if (!++st.frame_stamp) {
        ++st.frame_stamp;
    }
    const uint32_t minutes = mem::read<uint8_t>(kClockHours) * 60u + mem::read<uint8_t>(kClockMinutes);
    const uint32_t effects_ms = mem::read<uint32_t>(kTimeInMillisecondsPauseMode);
    const uint8_t phases[2] = {static_cast<uint8_t>(guest_call<Conv::cdecl_, uint32_t>(s, kLightForCars1Visual) & 0xff),
                               static_cast<uint8_t>(guest_call<Conv::cdecl_, uint32_t>(s, kLightForCars2Visual) & 0xff)};
    const float far_clip = mem::read<float>(kCurrentFarClip);
    uint8_t night_alpha = 0;
    if (!night) {
        night_alpha = 0;
    } else if (minutes >= 20 * 60) {
        night_alpha = static_cast<uint8_t>((15.0f / 16.0f) * static_cast<float>(minutes) - 1095.0f);
    } else if (minutes < 3 * 60) {
        night_alpha = 255;
    } else {
        night_alpha = static_cast<uint8_t>((-15.0f / 16.0f) * static_cast<float>(minutes) + 424.0f);
    }
    const float fade_by_time = lamp_fade();
    const bool lamps_on = night || fade_by_time > 0.0f;
    const float fov = mem::read<float>(kFov);
    const float fov_scale = fov > 1.0f ? 70.0f / fov : 1.0f;
    const float sprite_brightness = std::max(0.0f, mem::read<float>(kCurrentSpriteBrightness) * kSpriteScale);
    const float sprite_size = mem::read<float>(kCurrentSpriteSize) * kSpriteScale;
    const float game_colour_scale = sprite_brightness;
    const float game_step = std::clamp(mem::read<float>(kTimeStep) * 15.0f / 255.0f, 0.0f, 1.0f);
    const float pool_range = 40.0f * st.shadow_distance;
    const float pool_scale = sprite_brightness * (st.pools ? kDistantPoolIntensity : kGamePoolIntensity) * fade_by_time;
    const bool pools = st.pools && fade_by_time > 0.0f && pool_scale > 0.0f;
    const Vec3 cam = placeable_coords(kTheCamera);
    const float far_clip_sq = far_clip * far_clip;
    const float very_far_sq = 260.0f * 260.0f;
    const uint8_t slice = st.frame_stamp & 3;

    auto solve = [](float a, float b, float c, float d, float value) {
        float det = a - c;
        float x = (b - d) / det;
        float y = (a * d - b * c) / det;
        return std::min(x * value + y, d);
    };

    const size_t count = lamps_on ? st.lamps.size() : st.traffic_lamps.size();
    for (size_t n = 0; n < count; ++n) {
        const size_t index = lamps_on ? n : st.traffic_lamps[n];
        Lamp& lamp = st.lamps[index];
        const bool traffic = lamp.size == kTrafficLightSize;
        if (lamp.pos.z < -15.0f || lamp.pos.z > 1030.0f) {
            continue;
        }
        const bool has_game = lamp.entity >= 0 && !lamp.no_distance;
        const bool game_active = has_game && entity_processed(lamp.entity);
        if (has_game) {
            lamp.game_fade = std::clamp(lamp.game_fade + (game_active ? game_step : -game_step), 0.0f, 1.0f);
        }
        const uint32_t id = kFirstCoronaId + 2 * static_cast<uint32_t>(index);
        const float dx = cam.x - lamp.pos.x;
        const float dy = cam.y - lamp.pos.y;
        const float dz = cam.z - lamp.pos.z;
        const float dist_sq = dx * dx + dy * dy + dz * dz;
        if (!lamp.no_distance && dist_sq >= far_clip_sq) {
            continue;
        }
        const float distance = std::sqrt(dist_sq);
        if (pools && !traffic && !lamp.show_mode && lamp.entity >= 0 && lamp.pool_texture && lamp.pool.size > 0.0f) {
            float weight = std::clamp((far_clip - distance) / (0.25f * far_clip), 0.0f, 1.0f);
            if (game_active) {
                const float dist_2d = std::sqrt(dx * dx + dy * dy);
                if (dist_2d < pool_range) {
                    weight *= std::clamp((dist_2d - 0.75f * pool_range) * 4.0f / pool_range, 0.0f, 1.0f);
                }
            }
            if (weight > 0.004f) {
                const float c = 0.8f * pool_scale * lamp.pool.intensity * weight;
                const float peak = static_cast<float>(std::max({lamp.pool.colour.r, lamp.pool.colour.g, lamp.pool.colour.b}));
                const float scale = peak > 0.0f ? pool_colour(peak * c, distance) / peak : 0.0f;
                const bool far = far_weight(distance) > 0.0f;
                st.pool_draws.push_back({static_cast<uint32_t>(index), distance, lamp.pool.colour.r * scale,
                                         lamp.pool.colour.g * scale, lamp.pool.colour.b * scale, far ? lamp.axis_x : 0.0f,
                                         far ? lamp.axis_y : 0.0f});
            }
        }
        const float range = traffic ? kTrafficRange : lamp.game_range;
        if (has_game && lamp.game_fade >= 1.0f && range > 0.0f && distance < range * 0.5f) {
            continue;
        }
        if (dist_sq > very_far_sq && !traffic && !lamp.show_mode && lamp.game_fade == 0.0f && (index & 3u) != slice) {
            touch_corona(id);
            touch_corona(id + 1);
            continue;
        }
        float far_fade = 1.0f;
        if (!lamp.no_distance && distance > far_clip - 100.0f) {
            far_fade = std::clamp((far_clip - distance) / 100.0f, 0.0f, 1.0f);
        }
        const float handover_game = has_game ? lamp.game_fade : 0.0f;
        auto reg = [&](uint32_t cid, float r, float g, float b, float alpha, float size, int type) {
            const auto a = static_cast<uint8_t>(std::clamp(alpha * 255.0f, 0.0f, 255.0f));
            if (!a) {
                return;
            }
            register_corona(cid, static_cast<uint8_t>(std::clamp(r, 0.0f, 255.0f)), static_cast<uint8_t>(std::clamp(g, 0.0f, 255.0f)),
                            static_cast<uint8_t>(std::clamp(b, 0.0f, 255.0f)), a, lamp.pos, size, far_clip, type,
                            traffic ? 1.5f : kLampPull, range, handover_game, cam);
        };
        if (traffic) {
            const uint8_t phase = phases[lamp.traffic_type == 1 ? 0 : 1];
            if (phase >= 3 || phase != lamp.traffic_state) {
                continue;
            }
            static constexpr float kColours[3][3] = {{0.0f, 255.0f, 0.0f}, {255.0f, 128.0f, 0.0f}, {255.0f, 0.0f, 0.0f}};
            const float brightness = 0.7f * sprite_brightness;
            reg(id, kColours[phase][0] * brightness, kColours[phase][1] * brightness, kColours[phase][2] * brightness, far_fade,
                1.75f * sprite_size * fov_scale, 0);
            continue;
        }
        float blinking = 1.0f;
        if (lamp.show_mode == kRandomFlashing) {
            blinking = pulse(effects_ms, 500, 500);
        } else if (lamp.show_mode >= k1sOn1sOff && lamp.show_mode <= k6sOn4sOff) {
            uint32_t on = static_cast<uint32_t>(lamp.show_mode - k1sOn1sOff + 1) * 1000;
            uint32_t off = lamp.show_mode == k6sOn4sOff ? 4000 : on;
            blinking = pulse(effects_ms, on, off);
        }
        const float t = has_game && range > 0.0f ? std::clamp((distance - range) / range, 0.0f, 1.0f) : 1.0f;
        const float from = has_game ? range : 0.0f;
        const float radius = 1.75f * std::clamp(solve(from, 1.0f, kReferenceFarClip, 4.0f, distance), 1.0f, 4.0f);
        const float distant_size = radius * lamp.size * st.radius_multiplier;
        const float game_size = lamp.size * fov_scale;
        const float size = game_size + (distant_size - game_size) * t;
        const float d = distance - from;
        float alpha_mult = kAlphaNearMinMult + std::clamp(d / kAlphaReachOneAt, 0.0f, 1.0f) * (1.0f - kAlphaNearMinMult);
        if (d > kAlphaBoostStartAt) {
            const float boost = std::clamp((d - kAlphaBoostStartAt) / 900.0f, 0.0f, 1.0f);
            alpha_mult = 1.0f + boost * (kAlphaFarBoostMax - 1.0f);
        }
        const float radius_alpha = distant_size > 1.0f ? std::clamp(1.0f / (0.75f * distant_size + 0.25f), 0.3f, 1.0f) : 1.0f;
        const float distant_alpha =
            (static_cast<float>(night_alpha) / 255.0f) * (static_cast<float>(lamp.colour.a) / 255.0f) * alpha_mult * radius_alpha;
        if (t < 1.0f) {
            reg(id + 1, lamp.colour.r * game_colour_scale, lamp.colour.g * game_colour_scale, lamp.colour.b * game_colour_scale,
                fade_by_time * far_fade * blinking * (1.0f - t), size, 0);
        }
        if (t > 0.0f) {
            reg(id, lamp.colour.r, lamp.colour.g, lamp.colour.b, distant_alpha * far_fade * blinking * t, size, 1);
        }
        if (lamp.no_distance > 1 && distance <= 22.0f) {
            float light_radius = lamp.object_draw_distance < 20.0f ? lamp.object_draw_distance : lamp.size * 10.0f;
            float intensity = std::clamp(distant_alpha * blinking, 0.0f, 1.0f);
            guest_call<Conv::cdecl_>(s, kAddPointLight, static_cast<uint32_t>(lamp.no_distance - 2), lamp.pos.x, lamp.pos.y,
                                     lamp.pos.z, 0.0f, 0.0f, -1.0f, light_radius, lamp.colour.r / 255.0f * intensity,
                                     lamp.colour.g / 255.0f * intensity, lamp.colour.b / 255.0f * intensity, 0u, 0u, 0u);
        }
    }
    update_coronas();
}

uint32_t moving_things_update(GuestState& s, uint32_t pc) {
    static std::atomic<bool> reached = false;
    auto& st = state();
    if (st.coronas.empty()) {
        return pc;
    }
    SavedScratch saved(s);
    if (st.render) {
        register_lod_lights(s);
        log_once(reached, "LOD lights: distant coronas registered");
    }
    if (st.traffic != p2::Traffic::off) {
        p2::traffic_update(s);
    }
    return pc;
}

uint32_t distant_cars_scene(GuestState& s, uint32_t pc) {
    if (state().traffic == p2::Traffic::off || state().coronas.empty()) {
        return pc;
    }
    SavedScratch saved(s);
    p2::traffic_render(s);
    return pc;
}

void render_state_set(GuestState& s, uint32_t rs, uint32_t value) {
    uint32_t engine = mem::read<uint32_t>(kRwEngineInstance);
    guest_call<Conv::cdecl_>(s, mem::read<uint32_t>(engine + 0x20), rs, value);
}

uint32_t render_state_get(GuestState& s, uint32_t rs) {
    static const uint32_t cell = allocator().alloc(4);
    uint32_t engine = mem::read<uint32_t>(kRwEngineInstance);
    guest_call<Conv::cdecl_>(s, mem::read<uint32_t>(engine + 0x24), rs, cell);
    return mem::read<uint32_t>(cell);
}

struct Batch {
    uint32_t raster = 0;
    uint32_t buffer = 0;
    uint32_t count = 0;
};

std::vector<Batch>& batches() {
    static std::vector<Batch> b;
    return b;
}

void flush(GuestState& s, Batch& b) {
    if (!b.count || !b.raster) {
        return;
    }
    render_state_set(s, kRsTextureRaster, b.raster);
    guest_call<Conv::cdecl_, uint32_t>(s, kRwIm2DRenderPrimitive, kPrimTriList, b.buffer, b.count);
    b.count = 0;
}

void add_sprite(GuestState& s, Batch& b, float x, float y, float z, float w, float h, uint8_t r, uint8_t g, uint8_t bl, int16_t intens,
                float recipz, float width, float height) {
    if (z < 3.0f) {
        if (z < 1.5f) {
            return;
        }
        int f = static_cast<int>((z - 1.5f) / 1.5f * 255);
        r = static_cast<uint8_t>(f * r >> 8);
        g = static_cast<uint8_t>(f * g >> 8);
        bl = static_cast<uint8_t>(f * bl >> 8);
        intens = static_cast<int16_t>(f * intens >> 8);
    }
    const float xs[4] = {x - w, x + w, x - w, x + w};
    const float ys[4] = {y - h, y - h, y + h, y + h};
    const float us[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    const float vs[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    if (x + w < 0.0f || y + h < 0.0f || x - w > width || y - h > height) {
        return;
    }
    const float near_z = mem::read<float>(kNearClipZ);
    const float far_z = mem::read<float>(kFarClipZ);
    const float near_screen = mem::read<float>(kSpriteNearScreenZ);
    const float far_screen = mem::read<float>(kSpriteFarScreenZ);
    const float screen_z = near_screen + (z - near_z) * (far_screen - near_screen) * far_z / ((far_z - near_z) * z);
    const uint32_t colour = 0xFF000000u | static_cast<uint32_t>(r * intens >> 8) << 16 |
                            static_cast<uint32_t>(g * intens >> 8) << 8 | static_cast<uint32_t>(bl * intens >> 8);
    if (b.count + 6 > kBatchVertices) {
        flush(s, b);
    }
    static constexpr int kOrder[6] = {0, 1, 2, 1, 3, 2};
    for (int i = 0; i < 6; ++i) {
        uint32_t v = b.buffer + (b.count + static_cast<uint32_t>(i)) * kVertexSize;
        mem::write<float>(v, xs[kOrder[i]]);
        mem::write<float>(v + 4, ys[kOrder[i]]);
        mem::write<float>(v + 8, screen_z);
        mem::write<float>(v + 12, recipz);
        mem::write<uint32_t>(v + 16, colour);
        mem::write<float>(v + 20, us[kOrder[i]]);
        mem::write<float>(v + 24, vs[kOrder[i]]);
    }
    b.count += 6;
}

void render_buffered(GuestState& s, bool model_lamps) {
    auto& st = state();
    const uint32_t camera = mem::read<uint32_t>(kScene + 4);
    if (!camera) {
        return;
    }
    const uint32_t frame_buffer = mem::read<uint32_t>(camera + 0x60);
    const float width = static_cast<float>(mem::read<int32_t>(frame_buffer + 0xc));
    const float height = static_cast<float>(mem::read<int32_t>(frame_buffer + 0x10));
    const Vec3 cam = placeable_coords(kTheCamera);
    const float fog = mem::read<float>(kFoggyness);
    const float screen_w = static_cast<float>(mem::read<int32_t>(kRsGlobalWidth));
    const float screen_h = static_cast<float>(mem::read<int32_t>(kRsGlobalHeight));
    const Vec3 right = read_vec(camera + 0x20);
    const Vec3 up = read_vec(camera + 0x30);
    const Vec3 at = read_vec(camera + 0x40);
    const Vec3 pos = read_vec(camera + 0x50);

    static constexpr uint32_t kStates[] = {kRsTextureRaster, kRsFog,       kRsZWrite,  kRsVertexAlpha,       kRsSrcBlend,
                                           kRsDestBlend,     kRsZTest,     kRsCullMode, kRsAlphaTestFunction, kRsAlphaTestFunctionRef};
    std::array<uint32_t, std::size(kStates)> saved{};
    for (size_t i = 0; i < std::size(kStates); ++i) {
        saved[i] = render_state_get(s, kStates[i]);
    }
    if (model_lamps) {
        render_state_set(s, kRsFog, 0);
    }
    render_state_set(s, kRsZWrite, 0);
    render_state_set(s, kRsVertexAlpha, 1);
    render_state_set(s, kRsSrcBlend, kBlendOne);
    render_state_set(s, kRsDestBlend, kBlendOne);
    render_state_set(s, kRsZTest, 1);
    render_state_set(s, kRsCullMode, kCullNone);
    render_state_set(s, kRsAlphaTestFunction, kAlphaTestGreaterEqual);
    render_state_set(s, kRsAlphaTestFunctionRef, 0);

    auto& bs = batches();
    for (auto& b : bs) {
        b.raster = 0;
        b.count = 0;
    }
    auto select = [&](uint32_t raster) -> Batch& {
        for (auto& b : bs) {
            if (b.raster == raster) {
                return b;
            }
        }
        for (auto& b : bs) {
            if (!b.raster) {
                b.raster = raster;
                return b;
            }
        }
        Batch b;
        b.raster = raster;
        b.buffer = allocator().alloc(kBatchVertices * kVertexSize);
        bs.push_back(b);
        return bs.back();
    };

    uint32_t drawn = 0;
    for (const auto& [id, slot] : st.used) {
        const Corona& c = st.coronas[slot];
        if (!c.id || !c.intensity) {
            continue;
        }
        const bool model_lamp = (c.id & 0xFFFF0000u) == 0x7C000000u;
        if (model_lamp != model_lamps) {
            continue;
        }
        const float vx = c.pos.x * right.x + c.pos.y * up.x + c.pos.z * at.x + pos.x;
        const float vy = c.pos.x * right.y + c.pos.y * up.y + c.pos.z * at.y + pos.y;
        const float vz = c.pos.x * right.z + c.pos.y * up.z + c.pos.z * at.z + pos.z;
        if (vz <= 1.0f) {
            continue;
        }
        float sx = vx * width / vz;
        float sy = vy * height / vz;
        float sz = vz;
        float computed_height = height / vz;
        if (sz > c.range) {
            continue;
        }
        const float inv_far = 1.0f / sz;
        const float half_range = c.range * 0.5f;
        float fade = !model_lamp && sz > half_range ? 1.0f - (sz - half_range) / half_range : 1.0f;
        if (c.handover_game > 0.0f && c.handover_range > 0.0f) {
            const float game_half = c.handover_range * 0.5f;
            const float game_fade = sz < game_half ? 1.0f : std::max(0.0f, 1.0f - (sz - game_half) / game_half);
            fade *= 1.0f - c.handover_game * game_fade;
        }
        const auto intensity = static_cast<int16_t>(static_cast<float>(c.intensity) * fade);
        if (intensity <= 0) {
            continue;
        }
        const uint32_t texture = c.tex < 9 ? mem::read<uint32_t>(kCoronaTextures + 4u * c.tex) : 0;
        if (!texture) {
            continue;
        }
        const uint32_t raster = mem::read<uint32_t>(texture);
        const float fog_mult = std::min(40.0f, sz) * fog * 0.025f + 1.0f;
        float render_height = c.size * computed_height;
        if (render_height < 0.35f) {
            continue;
        }
        if (c.pull != 0.0f) {
            const float dx = c.pos.x - cam.x;
            const float dy = c.pos.y - cam.y;
            const float dz = c.pos.z - cam.z;
            const float len_sq = dx * dx + dy * dy + dz * dz;
            if (len_sq > 0.0f) {
                const float inv = 1.0f / std::sqrt(len_sq);
                const float px = (dx * right.x + dy * up.x + dz * at.x) * inv;
                const float py = (dx * right.y + dy * up.y + dz * at.y) * inv;
                const float pz = (dx * right.z + dy * up.z + dz * at.z) * inv;
                const float qx = vx - px * c.pull;
                const float qy = vy - py * c.pull;
                const float qz = vz - pz * c.pull;
                if (qz <= 1.0f) {
                    continue;
                }
                sx = qx * width / qz;
                sy = qy * height / qz;
                sz = qz;
                computed_height = height / qz;
                render_height = c.size * computed_height;
                if (render_height < 0.35f) {
                    continue;
                }
            }
        }
        add_sprite(s, select(raster), sx, sy, sz, render_height, render_height * fog_mult,
                   static_cast<uint8_t>(static_cast<float>(c.r) / fog_mult), static_cast<uint8_t>(static_cast<float>(c.g) / fog_mult),
                   static_cast<uint8_t>(static_cast<float>(c.b) / fog_mult), intensity, inv_far * 20.0f, screen_w, screen_h);
        ++drawn;
    }
    for (auto& b : bs) {
        flush(s, b);
    }
    for (size_t i = 0; i < std::size(kStates); ++i) {
        render_state_set(s, kStates[i], saved[i]);
    }
    if (model_lamps) {
        return;
    }
    const uint32_t previous = st.drawn;
    ++st.renders;
    if (st.renders - st.logged_at >= 30 && (drawn > previous + previous / 4 || drawn + drawn / 4 < previous)) {
        std::fprintf(stderr, "[P2] LOD lights: render %llu, %zu coronas registered, %u drawn\n",
                     static_cast<unsigned long long>(st.renders), st.used.size(), drawn);
        st.drawn = drawn;
        st.logged_at = st.renders;
    }
}

void searchlight_cone(GuestState& s, const Vec3& start, Vec3 end, float target_radius, float base_radius, const Rgba& colour,
                      float alpha, const Vec3& cam) {
    constexpr int kSteps = 64;
    static const uint32_t vertices = allocator().alloc(2 * (kSteps + 1) * kIm3DVertexSize);
    static const uint32_t indices = allocator().alloc(6 * kSteps * 2);
    auto normalise = [](Vec3 v) {
        float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return l > 0.0f ? Vec3{v.x / l, v.y / l, v.z / l} : v;
    };
    auto cross = [](const Vec3& a, const Vec3& b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const Vec3 a = normalise({end.x - start.x, end.y - start.y, end.z - start.z});
    end = {end.x + a.x * 3.0f, end.y + a.y * 3.0f, end.z + a.z * 3.0f};
    const Vec3 far{start.x + a.x * 100.0f, start.y + a.y * 100.0f, start.z + a.z * 100.0f};
    const Vec3 cam_dir = normalise({cam.x - start.x, cam.y - start.y, cam.z - start.z});
    const Vec3 out = normalise(cross(a, {0.0f, 0.0f, 1.0f}));
    const Vec3 perp = normalise(cross(out, a));
    std::array<float, 2 * (kSteps + 1)> vis{};
    std::array<float, 2 * (kSteps + 1)> gradient{};
    float max_cos_sq = 0.0f;
    uint32_t count = 0;
    uint32_t index_count = 0;
    const float step_angle = 2.0f * 3.1415926535f / kSteps;
    for (int step = 0; step <= kSteps; ++step) {
        const float sn = std::sin(static_cast<float>(step) * step_angle);
        const float cs = std::cos(static_cast<float>(step) * step_angle);
        const Vec3 dir{out.x * sn + perp.x * cs, out.y * sn + perp.y * cs, out.z * sn + perp.z * cs};
        const Vec3 base{start.x + dir.x * base_radius, start.y + dir.y * base_radius, start.z + dir.z * base_radius};
        const Vec3 target{far.x + dir.x * target_radius, far.y + dir.y * target_radius, far.z + dir.z * target_radius};
        const float k = (base.z - end.z) / (base.z - target.z);
        Vec3 tip{base.x + (target.x - base.x) * k, base.y + (target.y - base.y) * k, base.z + (target.z - base.z) * k};
        const float dx = tip.x - base.x, dy = tip.y - base.y, dz = tip.z - base.z;
        const float len_sq = dx * dx + dy * dy + dz * dz;
        if (len_sq > 10000.0f) {
            const float scale = 100.0f / std::sqrt(len_sq);
            tip = {base.x + dx * scale, base.y + dy * scale, base.z + dz * scale};
        }
        const uint32_t idx = count;
        for (int k2 = 0; k2 < 2; ++k2) {
            const Vec3& p = k2 ? tip : base;
            const uint32_t v = vertices + (idx + k2) * kIm3DVertexSize;
            mem::write<float>(v, p.x);
            mem::write<float>(v + 4, p.y);
            mem::write<float>(v + 8, p.z);
        }
        const Vec3 ray = normalise({base.x - start.x, base.y - start.y, base.z - start.z});
        const float dot = std::abs(ray.x * cam_dir.x + ray.y * cam_dir.y + ray.z * cam_dir.z);
        const float cos_sq = dot * dot;
        max_cos_sq = std::max(max_cos_sq, cos_sq);
        vis[idx] = cos_sq;
        const float progress = std::clamp((base.z - tip.z) / (start.z - end.z), 0.0f, 1.0f);
        gradient[idx] = 1.0f;
        gradient[idx + 1] = std::max(0.0f, 1.0f - progress * 2.0f);
        if (step != kSteps) {
            const uint16_t tri[6] = {static_cast<uint16_t>(idx),     static_cast<uint16_t>(idx + 3), static_cast<uint16_t>(idx + 1),
                                     static_cast<uint16_t>(idx),     static_cast<uint16_t>(idx + 2), static_cast<uint16_t>(idx + 3)};
            const int n = base_radius > 0.0f ? 6 : 3;
            for (int i = 0; i < n; ++i) {
                mem::write<uint16_t>(indices + 2 * index_count++, tri[i]);
            }
        }
        count += 2;
    }
    const float global = alpha / (max_cos_sq > 0.0f ? max_cos_sq : 1.0f);
    const float base_intensity = alpha * 0.15000001f + 0.1f;
    for (uint32_t i = 0; i < count; ++i) {
        const float intensity = std::min(1.0f, vis[i] * base_intensity * global * gradient[i]);
        const uint32_t argb = static_cast<uint32_t>(255.0f * intensity) << 24 |
                              static_cast<uint32_t>(colour.r * intensity) << 16 |
                              static_cast<uint32_t>(colour.g * intensity) << 8 | static_cast<uint32_t>(colour.b * intensity);
        mem::write<uint32_t>(vertices + i * kIm3DVertexSize + 24, argb);
    }
    if (index_count && guest_call<Conv::cdecl_, uint32_t>(s, kRwIm3DTransform, vertices, count, 0u, 0x18u)) {
        guest_call<Conv::cdecl_, uint32_t>(s, kRwIm3DRenderIndexedPrimitive, kPrimTriList, indices, index_count);
        guest_call<Conv::cdecl_, uint32_t>(s, kRwIm3DEnd);
    }
}

uint32_t render_searchlights(GuestState& s) {
    auto& st = state();
    if ((guest_call<Conv::cdecl_, uint32_t>(s, kGetIsTimeInRange, 20u, 7u) & 0xff) == 0 || mem::read<int32_t>(kCurrArea) != 0) {
        return 0;
    }
    static const uint32_t scratch = allocator().alloc(64);
    render_state_set(s, kRsZWrite, 0);
    render_state_set(s, kRsZTest, 1);
    render_state_set(s, kRsSrcBlend, kBlendOne);
    render_state_set(s, kRsDestBlend, kBlendOne);
    render_state_set(s, kRsVertexAlpha, 1);
    render_state_set(s, kRsTextureRaster, 0);
    render_state_set(s, kRsFog, 0);
    render_state_set(s, kRsShadeMode, 2);
    render_state_set(s, kRsAlphaTestFunction, kAlphaTestGreaterEqual);
    render_state_set(s, kRsAlphaTestFunctionRef, 0);
    const Vec3 cam = placeable_coords(kTheCamera);
    uint32_t drawn = 0;
    for (const Lamp& lamp : st.lamps) {
        if (!lamp.searchlight) {
            continue;
        }
        const float dx = cam.x - lamp.pos.x, dy = cam.y - lamp.pos.y, dz = cam.z - lamp.pos.z;
        const float dist_sq = dx * dx + dy * dy + dz * dz;
        if (dist_sq < 45.0f * 45.0f || dist_sq > 300.0f * 300.0f) {
            continue;
        }
        const float dist = std::sqrt(dist_sq);
        float visibility = 1.0f;
        if (dist < 65.0f) {
            const float k = (dist - 45.0f) / 20.0f;
            visibility = k * k * (3.0f - 2.0f * k);
        } else if (dist > 280.0f) {
            const float k = (300.0f - dist) / 20.0f;
            visibility = k * k * (3.0f - 2.0f * k);
        }
        visibility *= kSearchlightVisibility;
        if (visibility < 0.01f) {
            continue;
        }
        Vec3 end = lamp.pos;
        end.z -= static_cast<float>(lamp.searchlight);
        bool visible = false;
        for (const Vec3& p : {lamp.pos, end}) {
            mem::write<float>(scratch, p.x);
            mem::write<float>(scratch + 4, p.y);
            mem::write<float>(scratch + 8, p.z);
            if (guest_call<Conv::cdecl_, uint32_t>(s, kCalcScreenCoors, scratch, scratch + 16, scratch + 32, scratch + 36, 1u, 1u) &
                0xff) {
                visible = true;
            }
        }
        if (!visible) {
            continue;
        }
        const float height = lamp.pos.z - end.z;
        searchlight_cone(s, lamp.pos, end, std::min(8.0f * height, 90.0f), lamp.size / 6.0f, lamp.colour, visibility, cam);
        ++drawn;
    }
    render_state_set(s, kRsZWrite, 1);
    render_state_set(s, kRsZTest, 1);
    render_state_set(s, kRsSrcBlend, 5);
    render_state_set(s, kRsDestBlend, 6);
    render_state_set(s, kRsVertexAlpha, 0);
    render_state_set(s, kRsCullMode, 2);
    render_state_set(s, kRsAlphaTestFunction, 5);
    render_state_set(s, kRsAlphaTestFunctionRef, 2);
    return drawn;
}

uint32_t moving_things_render(GuestState& s, uint32_t pc) {
    static std::atomic<bool> reached = false;
    static std::atomic<bool> searchlights_reached = false;
    auto& st = state();
    if (st.lamps.empty()) {
        return pc;
    }
    SavedScratch saved(s);
    if (st.render && !st.used.empty()) {
        render_buffered(s, false);
        log_once(reached, "LOD lights: distant coronas drawn");
    }
    if (st.searchlights) {
        uint32_t cones = render_searchlights(s);
        if (cones && !searchlights_reached.exchange(true)) {
            std::fprintf(stderr, "[P2] searchlights: cones drawn (%u this frame)\n", cones);
        }
    }
    return pc;
}

bool invert(const double m[16], float out[16]) {
    double rows[4][8] = {};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            rows[i][j] = m[i * 4 + j];
            rows[i][j + 4] = i == j ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        for (int i = col + 1; i < 4; ++i) {
            if (std::abs(rows[i][col]) > std::abs(rows[pivot][col])) {
                pivot = i;
            }
        }
        if (std::abs(rows[pivot][col]) < 1.0e-12) {
            return false;
        }
        std::swap(rows[col], rows[pivot]);
        const double scale = rows[col][col];
        for (double& v : rows[col]) {
            v /= scale;
        }
        for (int i = 0; i < 4; ++i) {
            if (i != col) {
                const double f = rows[i][col];
                for (int j = 0; j < 8; ++j) {
                    rows[i][j] -= f * rows[col][j];
                }
            }
        }
    }
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            out[i * 4 + j] = static_cast<float>(rows[i][j + 4]);
        }
    }
    return true;
}

uint32_t render_pools(GuestState& s, uint32_t pc) {
    static std::atomic<bool> reached = false;
    auto& st = state();
    if (!st.render || !st.pools || st.pool_draws.empty()) {
        return pc;
    }
    const uint32_t camera = mem::read<uint32_t>(kScene + 4);
    host::d3d9::SceneTransforms tr{};
    if (!camera || !host::d3d9::main_scene_transforms(tr)) {
        return pc;
    }
    double vp[16] = {};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            for (int k = 0; k < 4; ++k) {
                vp[i * 4 + j] += static_cast<double>(tr.view[i * 4 + k]) * tr.projection[k * 4 + j];
            }
        }
    }
    gfx::LightPoolPass pass;
    if (!invert(vp, pass.inverse_view_projection)) {
        return pc;
    }
    const float near_plane = mem::read<float>(camera + 0x80);
    const float far_plane = mem::read<float>(camera + 0x84);
    const float fog_plane = mem::read<float>(camera + 0x88);
    pass.fog[0] = 1.0f / std::max(far_plane - fog_plane, 1.0f);
    pass.fog[1] = far_plane;
    pass.fog[2] = tr.projection[10];
    pass.fog[3] = tr.projection[14];
    static std::vector<gfx::LightPoolVertex> vertices;
    vertices.clear();
    for (const PoolDraw& pool : st.pool_draws) {
        const Lamp& lamp = st.lamps[pool.lamp];
        if (!std::isfinite(lamp.pool_base_z)) {
            continue;
        }
        const float radius = lamp.pool.size * (1.0f + 0.65f * far_weight(pool.distance));
        const Vec3 centre{lamp.pos.x, lamp.pos.y, lamp.pool_base_z};
        const float view_depth = centre.x * tr.view[2] + centre.y * tr.view[6] + centre.z * tr.view[10] + tr.view[14];
        const float bound = std::max(radius, kPoolHeight);
        if (view_depth + bound <= near_plane || view_depth - bound >= far_plane) {
            continue;
        }
        float left = 1.0f, right = -1.0f, top = 1.0f, bottom = -1.0f;
        bool clipped = false;
        unsigned outside = 31;
        for (int corner = 0; corner < 8; ++corner) {
            const double p[4] = {centre.x + ((corner & 1) ? radius : -radius), centre.y + ((corner & 2) ? radius : -radius),
                                 centre.z + ((corner & 4) ? kPoolHeight : -kPoolHeight), 1.0};
            double clip[4] = {};
            for (int j = 0; j < 4; ++j) {
                for (int k = 0; k < 4; ++k) {
                    clip[j] += p[k] * vp[k * 4 + j];
                }
            }
            outside &= (clip[0] < -clip[3] ? 1u : 0u) | (clip[0] > clip[3] ? 2u : 0u) | (clip[1] < -clip[3] ? 4u : 0u) |
                       (clip[1] > clip[3] ? 8u : 0u) | (clip[3] <= 0.1 ? 16u : 0u);
            if (clip[3] <= 0.1) {
                clipped = true;
                continue;
            }
            left = std::min(left, static_cast<float>(clip[0] / clip[3]));
            right = std::max(right, static_cast<float>(clip[0] / clip[3]));
            top = std::min(top, static_cast<float>(-clip[1] / clip[3]));
            bottom = std::max(bottom, static_cast<float>(-clip[1] / clip[3]));
        }
        if (outside) {
            continue;
        }
        if (clipped) {
            left = top = -1.0f;
            right = bottom = 1.0f;
        }
        left = std::clamp(left, -1.0f, 1.0f);
        right = std::clamp(right, -1.0f, 1.0f);
        top = std::clamp(top, -1.0f, 1.0f);
        bottom = std::clamp(bottom, -1.0f, 1.0f);
        if (left >= right || top >= bottom) {
            continue;
        }
        auto channel = [](float v) { return std::clamp(std::floor(v), 0.0f, 255.0f) / 255.0f; };
        for (int corner : {0, 1, 2, 2, 1, 3}) {
            const float x = (corner & 1) ? right : left;
            const float y = (corner & 2) ? bottom : top;
            vertices.push_back({{x, -y},
                                {(x + 1.0f) * 0.5f, (y + 1.0f) * 0.5f},
                                {channel(pool.r), channel(pool.g), channel(pool.b), 0.0f},
                                {centre.x, centre.y, centre.z, 1.0f / radius},
                                {1.0f / kPoolHeight, 0.0f, pool.axis_x, pool.axis_y}});
        }
    }
    pass.vertices = vertices;
    if (!vertices.empty() && host::d3d9::draw_light_pools(pass)) {
        log_once(reached, "light pools: distant light pools drawn on the scene depth");
    }
    return pc;
}

uint32_t shadow_distance_push(GuestState& s, uint32_t pc) {
    const float original = mem::read<float>(pc + 1);
    esp(s) -= 4;
    mem::write<float>(esp(s), original * state().shadow_distance);
    return pc + 5;
}

float static_shadow_intensity(float original) { return state().pools ? kDistantPoolIntensity : original; }

bool exterior_view() {
    return mem::read<int32_t>(kCurrArea) == 0 && mem::read<uint8_t>(kCutsceneRunning) == 0 &&
           mem::read<int32_t>(kExitEnterState) == 0 && mem::read<float>(kUnderwaterness) == 0.0f &&
           mem::read<float>(kInTunnelness) == 0.0f;
}

void view_restore() {
    auto& st = state();
    if (!st.view_modified) {
        return;
    }
    if (mem::read<float>(kCurrentFarClip) == st.applied_far) {
        mem::write<float>(kCurrentFarClip, st.saved_far);
    }
    if (mem::read<float>(kCurrentFogStart) == st.applied_fog) {
        mem::write<float>(kCurrentFogStart, st.saved_fog);
    }
    st.view_modified = false;
}

void view_apply() {
    auto& st = state();
    st.far_clip_multiplier = 1.0f;
    const float native_far = mem::read<float>(kCurrentFarClip);
    const float native_fog = mem::read<float>(kCurrentFogStart);
    if (!exterior_view() || st.view_distance == 0.0f || !std::isfinite(native_far) || native_far <= 1.0f ||
        !std::isfinite(native_fog)) {
        st.view_current = 0.0f;
        return;
    }
    if (st.view_current == 0.0f) {
        st.view_current = st.view_distance;
    }
    const float dt = std::clamp(mem::read<float>(kTimeStep) / 50.0f, 0.0f, 0.1f);
    st.view_current += (st.view_distance - st.view_current) * (1.0f - std::exp(-3.0f * dt));
    if (std::abs(st.view_current - st.view_distance) < 0.1f) {
        st.view_current = st.view_distance;
    }
    st.saved_far = native_far;
    st.saved_fog = native_fog;
    st.applied_far = native_far + st.view_current;
    st.applied_fog = native_fog + st.view_current;
    st.view_modified = true;
    st.far_clip_multiplier = st.applied_far / native_far;
    mem::write<float>(kCurrentFogStart, st.applied_fog);
    mem::write<float>(kCurrentFarClip, st.applied_far);
}

Memory* update_timecycle(GuestState& s, uint32_t, Memory* m) {
    static std::atomic<bool> reached = false;
    view_restore();
    guest_call<Conv::cdecl_>(s, redirect_original());
    view_apply();
    if (state().view_modified && !reached.exchange(true)) {
        std::fprintf(stderr, "[P2] view distance: the far clip and fog start are pushed out (far clip %.1f -> %.1f)\n",
                     state().saved_far, state().applied_far);
    }
    return_to_caller(s);
    return m;
}

Memory* process_camera(GuestState& s, uint32_t, Memory* m) {
    static std::atomic<bool> reached = false;
    const uint32_t camera = ecx(s);
    guest_call<Conv::thiscall>(s, redirect_original(), camera);
    if (exterior_view() && state().draw_distance != 1.0f) {
        mem::write<float>(camera + 0xf0, mem::read<float>(camera + 0xf0) * state().draw_distance);
        log_once(reached, "draw distance: the camera's LOD distance multiplier is scaled");
    }
    return_to_caller(s);
    return m;
}

float sun_scale(float original) { return original * state().far_clip_multiplier; }

uint32_t timed_object_draw_distance(GuestState& s, uint32_t pc) {
    edi(s) = eax(s);
    float draw = std::bit_cast<float>(ecx(s));
    if (draw <= 300.0f) {
        draw *= state().detail_distance;
    }
    mem::write<float>(esi(s) + 0x18, draw);
    return pc + 5;
}

bool interior_object(int32_t id) {
    static constexpr std::pair<int32_t, int32_t> kRanges[] = {
        {910, 955},     {1700, 1776},   {2360, 2872},   {2880, 2882},   {13590, 13667}, {14383, 14495}, {14497, 14528},
        {14530, 14540}, {14542, 14554}, {14556, 14556}, {14558, 14614}, {14616, 14630}, {14632, 14633}, {14635, 14641},
        {14643, 14643}, {14650, 14657}, {14660, 14695}, {14699, 14728}, {14735, 14762}, {14764, 14765}, {14770, 14856},
        {14858, 14883}, {14885, 14898}, {14900, 14903}, {15025, 15043}, {15046, 15064}, {18000, 18036}, {18038, 18075},
        {18077, 18086}, {18088, 18092}, {18094, 18095}, {18098, 18101}, {18104, 18105}, {18109, 18109}, {18112, 18112},
        {1327, 1572}};
    for (auto [lo, hi] : kRanges) {
        if (id >= lo && id <= hi) {
            return true;
        }
    }
    return false;
}

uint32_t object_draw_distance(GuestState& s, uint32_t pc) {
    static std::atomic<bool> reached = false;
    float draw = mem::read<float>(esp(s) + 0xc);
    esi(s) = eax(s);
    if (!interior_object(static_cast<int32_t>(ecx(s))) && draw <= 300.0f) {
        draw *= state().detail_distance;
        if (state().detail_distance != 1.0f) {
            log_once(reached, "detail distance: small objects and vegetation get a longer draw distance");
        }
    }
    edx(s) = std::bit_cast<uint32_t>(draw);
    return pc + 6;
}

float normal_object_cap(float) { return state().normal_cap; }

uint32_t entity_flags(uint32_t entity) { return mem::read<uint32_t>(entity + 0x1c); }

bool uses_normal_cap(uint32_t entity) {
    return entity && !(entity_flags(entity) & (kEntityBigBuilding | kEntityProcObject | kEntityDontStream));
}

bool uses_procedural_range(uint32_t entity) { return entity && (entity_flags(entity) & kEntityProcObject); }

std::pair<float, float> normal_object_range(uint32_t model, uint32_t entity) {
    const float model_draw = mem::read<float>(model + 0x18);
    const uint32_t col = mem::read<uint32_t>(model + 0x14);
    const float far_radius = mem::read<float>(kRendererFarRadius) + (col ? mem::read<float>(col + 0x24) : 0.0f);
    float limit = std::min({model_draw * mem::read<float>(kCameraLodMultiplier), far_radius, state().normal_cap});
    float width = mem::read<float>(kFadeWidth);
    if (!mem::read<uint32_t>(entity + 0x30)) {
        const float draw = std::min(model_draw, limit);
        if (draw > mem::read<float>(kLodlessFadeThreshold)) {
            width = draw * mem::read<float>(kLodlessFadeScale) + mem::read<float>(kLodlessFadeBase);
        }
    }
    return {limit, width};
}

float procedural_draw_distance() {
    const float grass = mem::read<float>(kGrassFar);
    const float base = mem::read<int32_t>(kVisualQuality) >= 2 ? grass : grass * mem::read<float>(kGrassLowQualityScale);
    // GFXMEM: vegetation density multiplier (default 1.0 = bit-identical).
    ma::host::native::graphics::graphics_tick();
    return base * ma::host::native::graphics::graphics_vegetation_scale();
}

template <typename Call>
uint32_t with_procedural_draw_distance(uint32_t model, Call call) {
    const float lod = mem::read<float>(kCameraLodMultiplier);
    const float fitted = lod > 0.0f ? procedural_draw_distance() / lod : 0.0f;
    if (!model || fitted <= 0.0f) {
        return call();
    }
    const float saved = mem::read<float>(model + 0x18);
    mem::write<float>(model + 0x18, fitted);
    uint32_t result = call();
    mem::write<float>(model + 0x18, saved);
    return result;
}

Memory* object_alpha(GuestState& s, uint32_t, Memory* m) {
    static std::atomic<bool> reached = false;
    const uint32_t model = stack_arg(s, 0);
    const uint32_t entity = stack_arg(s, 1);
    const uint32_t distance_bits = stack_arg(s, 2);
    auto original = [&] { return guest_call<Conv::cdecl_, uint32_t>(s, redirect_original(), model, entity, distance_bits); };
    uint32_t alpha;
    if (uses_normal_cap(entity) && model) {
        auto [limit, width] = normal_object_range(model, entity);
        const float distance = std::bit_cast<float>(distance_bits);
        const float fade = std::clamp((limit + mem::read<float>(kFadeWidth) - distance) / width, 0.0f, 1.0f);
        alpha = static_cast<uint32_t>(static_cast<float>(mem::read<uint8_t>(model + 0xc)) * fade);
        log_once(reached, "object distance: object alpha fades at the detail distance cap");
    } else if (uses_procedural_range(entity)) {
        alpha = with_procedural_draw_distance(model, original);
    } else {
        alpha = original();
    }
    eax(s) = alpha;
    return_to_caller(s);
    return m;
}

uint32_t normal_object_visibility(GuestState& s, uint32_t pc) {
    const uint32_t entity = esi(s);
    if (!uses_normal_cap(entity)) {
        return pc;
    }
    auto [limit, width] = normal_object_range(edi(s), entity);
    mem::write<float>(esp(s) + 0x14, limit);
    mem::write<float>(esp(s) + 0x10, width);
    return pc;
}

Memory* procedural_visibility(GuestState& s, uint32_t, Memory* m) {
    const uint32_t entity = stack_arg(s, 0);
    const uint32_t distance = stack_arg(s, 1);
    auto original = [&] { return guest_call<Conv::cdecl_, uint32_t>(s, redirect_original(), entity, distance); };
    eax(s) = uses_procedural_range(entity) ? with_procedural_draw_distance(model_info(mem::read<uint16_t>(entity + 0x22)), original)
                                           : original();
    return_to_caller(s);
    return m;
}

Memory* add_procedural_objects(GuestState& s, uint32_t, Memory* m) {
    static std::atomic<bool> reached = false;
    const uint32_t surface = ecx(s);
    const uint32_t triangle = stack_arg(s, 0);
    const float min_distance = mem::read<float>(surface + 0x10);
    mem::write<float>(surface + 0x10, 0.0f);
    eax(s) = guest_call<Conv::thiscall, uint32_t>(s, redirect_original(), surface, triangle);
    mem::write<float>(surface + 0x10, min_distance);
    log_once(reached, "procedural objects: procobj.dat's near cutoff is ignored");
    eip(s) = mem::read<uint32_t>(esp(s));
    esp(s) += 8;
    return m;
}

uint32_t lamppost_corona_far_clip(GuestState& s, uint32_t pc) {
    eax(s) &= 1;
    mem::write<float>(esi(s) + 0x14, kGameCoronaRange);
    return pc + 5;
}

constexpr NativeSymbol kSymbols[] = {
    {"p2_load_object_instance", load_object_instance},
    {"p2_update_timecycle", update_timecycle},
    {"p2_process_camera", process_camera},
    {"p2_object_alpha", object_alpha},
    {"p2_procedural_visibility", procedural_visibility},
    {"p2_add_procedural_objects", add_procedural_objects},
};

constexpr MidHookSymbol kMidHooks[] = {
    {"p2_load_level_dat", load_level_dat},
    {"p2_moving_things_init", moving_things_init},
    {"p2_moving_things_update", moving_things_update},
    {"p2_moving_things_render", moving_things_render},
    {"p2_moving_things_shutdown", moving_things_shutdown},
    {"p2_process_lights_for_entity", process_lights_for_entity},
    {"p2_lamppost_corona_far_clip", lamppost_corona_far_clip},
    {"p2_render_pools", render_pools},
    {"p2_shadow_distance_push", shadow_distance_push},
    {"p2_timed_object_draw_distance", timed_object_draw_distance},
    {"p2_object_draw_distance", object_draw_distance},
    {"p2_normal_object_visibility", normal_object_visibility},
    {"p2_distant_cars_scene", distant_cars_scene},
};

constexpr SlotSymbol kSlots[] = {
    {"p2_static_shadow_intensity", static_shadow_intensity},
    {"p2_sun_scale", sun_scale},
    {"p2_normal_object_cap", normal_object_cap},
};

}

namespace p2 {

Traffic distant_traffic() { return state().traffic; }

void register_corona(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a, float x, float y, float z, float size, float range) {
    ::ma::host::native::register_corona(id, r, g, b, a, Vec3{x, y, z}, size, range, 1, 0.0f, 0.0f, 0.0f, placeable_coords(kTheCamera));
}

void unregister_corona(uint32_t id) {
    auto& st = state();
    auto it = st.used.find(id);
    if (it != st.used.end()) {
        release_slot(it->second);
    }
}

void render_model_lamps(GuestState& s) {
    if (state().render) {
        render_buffered(s, true);
    }
}

bool stop_for_cars(GuestState& s, unsigned group) {
    const uint32_t phase = guest_call<Conv::cdecl_, uint32_t>(s, group == 1 ? kLightForCars1Visual : kLightForCars2Visual) & 0xff;
    return phase == 1 || phase == 2;
}

void render_state_set(GuestState& s, uint32_t rs, uint32_t value) { ::ma::host::native::render_state_set(s, rs, value); }

uint32_t render_state_get(GuestState& s, uint32_t rs) { return ::ma::host::native::render_state_get(s, rs); }

}

std::span<const NativeSymbol> project2dfx_symbols() { return kSymbols; }

std::span<const MidHookSymbol> project2dfx_mid_hooks() { return kMidHooks; }

std::span<const SlotSymbol> project2dfx_slots() { return kSlots; }

}
