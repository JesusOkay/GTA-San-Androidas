#include "project2dfx.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

struct CVector {
    float x = 0, y = 0, z = 0;
    CVector() = default;
    CVector(float a, float b, float c) : x(a), y(b), z(c) {}
    CVector operator+(const CVector& o) const { return {x + o.x, y + o.y, z + o.z}; }
    CVector operator-(const CVector& o) const { return {x - o.x, y - o.y, z - o.z}; }
    CVector operator-() const { return {-x, -y, -z}; }
    CVector operator*(float f) const { return {x * f, y * f, z * f}; }
    CVector operator/(float f) const { return {x / f, y / f, z / f}; }
    CVector& operator+=(const CVector& o) { return *this = *this + o; }
    CVector& operator-=(const CVector& o) { return *this = *this - o; }
    CVector& operator*=(float f) { return *this = *this * f; }
    float MagnitudeSqr() const { return x * x + y * y + z * z; }
    float MagnitudeSqr2D() const { return x * x + y * y; }
    float Magnitude() const { return std::sqrt(MagnitudeSqr()); }
    float Magnitude2D() const { return std::sqrt(MagnitudeSqr2D()); }
    void Normalise() {
        float l = Magnitude();
        if (l > 0.0f) {
            *this = *this / l;
        } else {
            x = 1.0f;
        }
    }
};

inline CVector operator*(float f, const CVector& v) { return v * f; }
inline float DotProduct(const CVector& a, const CVector& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline CVector CrossProduct(const CVector& a, const CVector& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

#include "DistantBoatMesh.hpp"
#include "DistantCarMesh.hpp"
#include "DistantTraffic.hpp"

namespace ma::host::native::p2 {

namespace {

constexpr uint32_t kPaths = 0x0096f050;
constexpr uint32_t kPathNodes = kPaths + 0x804;
constexpr uint32_t kNaviNodes = kPaths + 0x924;
constexpr uint32_t kNodeLinks = kPaths + 0xa44;
constexpr uint32_t kNaviLinks = kPaths + 0xda4;
constexpr uint32_t kNumVehicleNodes = kPaths + 0x10c4;
constexpr uint32_t kNumCarPathLinks = kPaths + 0x1304;
constexpr uint32_t kNumAddresses = kPaths + 0x1424;
constexpr uint32_t kMakeRequestForNodesToBeLoaded = 0x00450d70;
constexpr uint32_t kCarDensityMultiplier = 0x008a5b20;
constexpr uint32_t kVehiclePool = 0x00b74494;
constexpr uint32_t kVehicleSize = 0xa18;
constexpr uint32_t kFindGroundZ = 0x005696c0;
constexpr uint32_t kGetWaterLevelNoWaves = 0x006e8580;
constexpr uint32_t kRand = 0x00821b1e;
constexpr uint32_t kCameraActiveCam = 0x59;
constexpr uint32_t kCameraCams = 0x174;
constexpr uint32_t kCamSize = 0x238;
constexpr uint32_t kCamFov = 0xb4;
constexpr unsigned kMapAreas = 64;
constexpr unsigned kTotalAreas = 72;
constexpr uint32_t kNodeSize = 0x1c;
constexpr uint32_t kNaviNodeSize = 14;
constexpr size_t kMaxImpostors = 1000;
constexpr float kCarScale = 1.2f;
constexpr float kNightAmbient = 0.14f;
constexpr float kProbeMaxDistance = 600.0f;
constexpr uint32_t kMaxVertices = 16000;
constexpr uint32_t kMaxIndices = 24000;
constexpr uint32_t kIm3DVertexSize = 36;

struct Im3DVertex {
    float x, y, z;
    float nx, ny, nz;
    uint32_t colour;
    float u, v;
};
static_assert(sizeof(Im3DVertex) == kIm3DVertexSize);

struct State {
    bool sampled = false;
    bool grounded = false;
    uint32_t sample_time = 0;
    CVector sample_position;
    CVector ground_normal{0, 0, 1};
    float ground_height = 0;
    bool appearanceSet = false;
    uint8_t paint = 0;
    float fade = 1.0f;
    bool dying = false;
};

bool maritime() { return distant_traffic() != Traffic::off; }

uint32_t area_nodes(unsigned area) { return mem::read<uint32_t>(kPathNodes + 4 * area); }

bool area_loaded(unsigned area) { return area < kTotalAreas && area_nodes(area) != 0; }

uint32_t node_at(DistantTraffic::Node id) { return area_nodes(id >> 16) + (id & 0xffff) * kNodeSize; }

uint32_t node_flags(uint32_t node) { return mem::read<uint32_t>(node + 0x18); }

CVector node_position(uint32_t node) {
    return {mem::read<int16_t>(node + 0x8) / 8.0f, mem::read<int16_t>(node + 0xa) / 8.0f, mem::read<int16_t>(node + 0xc) / 8.0f};
}

struct Graph {
    using Node = DistantTraffic::Node;
    using Edge = DistantTraffic::Edge;

    static bool NodeValid(Node id) {
        unsigned area = id >> 16, index = id & 0xffff;
        if (area >= kMapAreas || !area_loaded(area) || index >= mem::read<uint32_t>(kNumVehicleNodes + 4 * area)) {
            return false;
        }
        uint32_t node = node_at(id);
        return !(node_flags(node) & (1u << 5)) && node_position(node).z < 500.0f;
    }
    static bool Valid(const Edge& edge) { return NodeValid(edge.from) && NodeValid(edge.to) && (!edge.water || maritime()); }
    static unsigned Degree(Node id) { return NodeValid(id) ? node_flags(node_at(id)) & 0xf : 0; }
    static Node RandomNode(uint32_t random) {
        unsigned total = 0;
        for (unsigned area = 0; area < kMapAreas; ++area) {
            if (area_loaded(area)) {
                total += mem::read<uint32_t>(kNumVehicleNodes + 4 * area);
            }
        }
        if (!total) {
            return DistantTraffic::InvalidNode;
        }
        unsigned offset = random % total;
        for (unsigned area = 0; area < kMapAreas; ++area) {
            if (!area_loaded(area)) {
                continue;
            }
            unsigned count = mem::read<uint32_t>(kNumVehicleNodes + 4 * area);
            if (offset < count) {
                return (area << 16) | offset;
            }
            offset -= count;
        }
        return DistantTraffic::InvalidNode;
    }
    static size_t Outgoing(Node from, std::array<Edge, 16>& result) {
        if (!NodeValid(from)) {
            return 0;
        }
        unsigned area = from >> 16;
        uint32_t a = node_at(from);
        uint32_t links = mem::read<uint32_t>(kNodeLinks + 4 * area);
        if (!links) {
            return 0;
        }
        uint32_t a_flags = node_flags(a);
        bool a_water = (a_flags >> 7) & 1;
        unsigned degree = a_flags & 0xf;
        int base_link = mem::read<int16_t>(a + 0x10);
        size_t count = 0;
        for (unsigned i = 0; i < degree && count < result.size(); ++i) {
            int connection = base_link + static_cast<int>(i);
            if (connection < 0 || static_cast<unsigned>(connection) >= mem::read<uint32_t>(kNumAddresses + 4 * area)) {
                continue;
            }
            int16_t to_area = mem::read<int16_t>(links + 4u * static_cast<uint32_t>(connection));
            int16_t to_node = mem::read<int16_t>(links + 4u * static_cast<uint32_t>(connection) + 2);
            Node to = (static_cast<uint32_t>(static_cast<uint16_t>(to_area)) << 16) | static_cast<uint16_t>(to_node);
            if (!NodeValid(to) || to == from) {
                continue;
            }
            uint32_t b = node_at(to);
            uint32_t b_flags = node_flags(b);
            bool b_water = (b_flags >> 7) & 1;
            if (a_water != b_water || (a_water && !maritime())) {
                continue;
            }
            if (area >= kMapAreas) {
                continue;
            }
            uint32_t navi_links = mem::read<uint32_t>(kNaviLinks + 4 * area);
            if (!navi_links) {
                continue;
            }
            uint16_t address = mem::read<uint16_t>(navi_links + 2u * static_cast<uint32_t>(connection));
            unsigned link_area = address >> 10, link_id = address & 0x3ff;
            if (link_area >= kTotalAreas || link_id >= mem::read<uint32_t>(kNumCarPathLinks + 4 * link_area)) {
                continue;
            }
            uint32_t navi = mem::read<uint32_t>(kNaviNodes + 4 * link_area);
            if (!navi) {
                continue;
            }
            uint32_t link = navi + link_id * kNaviNodeSize;
            bool attached = mem::read<int16_t>(link + 4) == to_area && mem::read<int16_t>(link + 6) == to_node;
            uint8_t lanes_byte = mem::read<uint8_t>(link + 11);
            unsigned left = lanes_byte & 7, right = (lanes_byte >> 3) & 7;
            bool light_direction = (lanes_byte >> 6) & 1;
            unsigned lanes = attached ? left : right;
            if (!lanes) {
                continue;
            }
            CVector start = node_position(a), end = node_position(b), segment = end - start;
            float length = segment.Magnitude2D();
            if (length < 1.0f) {
                continue;
            }
            float px = mem::read<int16_t>(link) / 8.0f, py = mem::read<int16_t>(link + 2) / 8.0f;
            float dx = mem::read<int8_t>(link + 8) / 100.0f, dy = mem::read<int8_t>(link + 9) / 100.0f;
            float sign = (dx * segment.x + dy * segment.y) >= 0 ? 1.0f : -1.0f;
            CVector direction(dx * sign, dy * sign, segment.z / length);
            direction.Normalise();
            float t = std::clamp(((px - start.x) * segment.x + (py - start.y) * segment.y) / (length * length), 0.0f, 1.0f);
            Edge edge;
            edge.spawnRate = std::min((a_flags >> 16) & 0xf, (b_flags >> 16) & 0xf);
            edge.from = from;
            edge.to = to;
            edge.lanes = lanes;
            edge.position = {px, py, start.z + segment.z * t};
            edge.direction = direction;
            edge.laneWidth = 5.4f;
            edge.laneOffset = (left == 0 || right == 0) ? (0.5f - 0.5f * static_cast<float>(lanes)) : 0.5f;
            edge.water = a_water;
            if (!edge.water && attached == light_direction) {
                edge.signal = mem::read<uint16_t>(link + 12) & 3;
            }
            edge.speed = edge.water ? 8.0f : (((a_flags >> 13) & 1) ? 23.0f : 16.0f);
            result[count++] = edge;
        }
        return count;
    }
    static bool SpawnAllowed(const Edge& edge) { return !edge.water || maritime(); }
    static void Hide(uint32_t id);
};

using Simulation = DistantTraffic::Simulation<Graph, State, true>;

Simulation& traffic() {
    static Simulation s;
    return s;
}

uint32_t model_lamp_id(uint32_t id, uint32_t lamp) { return 0x7C000000u + (id - 0x7F000000u) * 4 + lamp; }

void hide_lights(uint32_t id) {
    for (uint32_t lamp = 0; lamp < 4; ++lamp) {
        unregister_corona(model_lamp_id(id, lamp));
    }
}

void Graph::Hide(uint32_t id) {
    hide_lights(id);
    unregister_corona(id);
    unregister_corona(0x7E000000u + (id - 0x7F000000u));
    unregister_corona(0x7D000000u + (id - 0x7F000000u));
}

CVector read_vec(uint32_t addr) { return {mem::read<float>(addr), mem::read<float>(addr + 4), mem::read<float>(addr + 8)}; }

CVector placeable_coords(uint32_t placeable) {
    uint32_t matrix = mem::read<uint32_t>(placeable + 0x14);
    return matrix ? read_vec(matrix + 0x30) : read_vec(placeable + 0x4);
}

void corona(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a, const CVector& p, float size, float range) {
    register_corona(id, r, g, b, a, p.x, p.y, p.z, size, range);
}

float saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }

uint32_t scratch() {
    static const uint32_t buffer = allocator().alloc(64);
    return buffer;
}

class Frame {
public:
    struct Car {
        CVector base, direction;
        State* state;
        uint32_t id;
        float fade, distance;
        bool boat;
    };

    Frame(GuestState& s, const CVector& camera, float far_clip)
        : s_(s), camera_(camera), far_clip_(far_clip),
          enabled_(distant_traffic() == Traffic::vehicles && mem::read<int32_t>(kCurrArea) == 0) {
        for (uint32_t id : previous_lights()) {
            hide_lights(id);
        }
        previous_lights().clear();
        cars().clear();
    }

    bool add(const CVector& corona_position, const CVector& direction, State& state, uint32_t id, float fade, bool boat) {
        hide_lights(id);
        if (!enabled_) {
            return false;
        }
        unregister_corona(id);
        if (boat) {
            unregister_corona(0x7E000000u + (id - 0x7F000000u));
            unregister_corona(0x7D000000u + (id - 0x7F000000u));
        }
        fade = saturate(fade * state.fade);
        if (fade <= 0.01f || direction.MagnitudeSqr() < 0.001f) {
            return true;
        }
        CVector base = corona_position - CVector(0, 0, 0.55f);
        const uint32_t cell = scratch();
        mem::write<float>(cell, base.x);
        mem::write<float>(cell + 4, base.y);
        mem::write<float>(cell + 8, base.z + 0.8f * (boat ? 1.0f : kCarScale));
        if (!(guest_call<Conv::cdecl_, uint32_t>(s_, kCalcScreenCoors, cell, cell + 16, cell + 32, cell + 36, 1u, 1u) & 0xff)) {
            return true;
        }
        const float sx = mem::read<float>(cell + 16), sy = mem::read<float>(cell + 20);
        const float w = std::abs(mem::read<float>(cell + 32)), h = std::abs(mem::read<float>(cell + 36));
        const float radius = boat ? 8.0f : 4.0f * kCarScale;
        const float mx = w * radius, my = h * radius;
        if (sx < -mx || sy < -my || sx > static_cast<float>(mem::read<int32_t>(kRsGlobalWidth)) + mx ||
            sy > static_cast<float>(mem::read<int32_t>(kRsGlobalHeight)) + my) {
            return true;
        }
        previous_lights().push_back(id);
        cars().push_back({base, direction, &state, id, fade, (base - camera_).MagnitudeSqr(), boat});
        return true;
    }

    void flush_frame() {
        render();
        if (!cars().empty()) {
            render_model_lamps(s_);
        }
        cars().clear();
    }

private:
    static std::vector<Car>& cars() {
        static std::vector<Car> c;
        return c;
    }
    static std::vector<uint32_t>& previous_lights() {
        static std::vector<uint32_t> l;
        return l;
    }

    float fog_visibility(const CVector& p) const {
        const uint32_t camera = mem::read<uint32_t>(kScene + 4);
        if (!camera) {
            return 1.0f;
        }
        const float far_plane = mem::read<float>(camera + 0x84), fog_plane = mem::read<float>(camera + 0x88);
        if (far_plane <= fog_plane) {
            return 1.0f;
        }
        const float depth = p.x * mem::read<float>(camera + 0x28) + p.y * mem::read<float>(camera + 0x38) +
                            p.z * mem::read<float>(camera + 0x48) + mem::read<float>(camera + 0x58);
        return saturate((far_plane - depth) / (far_plane - fog_plane));
    }

    void probe(Car& car, uint32_t now) {
        auto& st = *car.state;
        st.sampled = true;
        st.sample_time = now;
        st.sample_position = car.base;
        st.grounded = false;
        if (car.boat || car.distance > kProbeMaxDistance * kProbeMaxDistance) {
            return;
        }
        CVector forward = car.direction;
        forward.Normalise();
        CVector right(forward.y, -forward.x, 0);
        right.Normalise();
        const CVector offsets[] = {forward * (1.48f * kCarScale), forward * (-1.48f * kCarScale), right * (0.8f * kCarScale),
                                   right * (-0.8f * kCarScale)};
        float heights[4];
        const uint32_t found = scratch() + 48;
        for (int i = 0; i < 4; ++i) {
            CVector p = car.base + offsets[i];
            mem::write<uint32_t>(found, 0);
            heights[i] = guest_call<Conv::cdecl_, float>(s_, kFindGroundZ, p.x, p.y, p.z + 2.0f, found, 0u);
            if (!mem::read<uint8_t>(found) || !std::isfinite(heights[i]) || std::abs(heights[i] - p.z) > 2.0f) {
                return;
            }
        }
        CVector f = offsets[0] - offsets[1];
        f.z = heights[0] - heights[1];
        CVector r = offsets[2] - offsets[3];
        r.z = heights[2] - heights[3];
        CVector normal = CrossProduct(r, f);
        normal.Normalise();
        if (normal.z < 0.7f) {
            return;
        }
        st.grounded = true;
        st.ground_normal = normal;
        st.ground_height = (heights[0] + heights[1] + heights[2] + heights[3]) * 0.25f;
    }

    void render() {
        auto& list = cars();
        if (list.empty()) {
            return;
        }
        static const uint32_t vertices = allocator().alloc(kMaxVertices * kIm3DVertexSize);
        static const uint32_t indices = allocator().alloc(kMaxIndices * 2);
        static const DistantCarMesh::Mesh car_mesh;
        static const DistantBoatMesh::Mesh boat_mesh;
        static size_t probe_cursor = 0;
        const uint32_t now = mem::read<uint32_t>(kTimeInMillisecondsPauseMode);
        size_t start = probe_cursor % list.size();
        int budget = 32;
        for (size_t n = 0; n < list.size() && budget > 0; ++n) {
            size_t i = (start + n) % list.size();
            auto& car = list[i];
            auto& st = *car.state;
            if (!st.sampled || now - st.sample_time >= 350u || (car.base - st.sample_position).MagnitudeSqr() > 36.0f) {
                probe(car, now);
                --budget;
            }
            probe_cursor = i + 1;
        }
        std::sort(list.begin(), list.end(), [](const Car& a, const Car& b) { return a.distance > b.distance; });

        static constexpr uint32_t kStates[10] = {1, 6, 8, 12, 10, 11, 20, 14, 7, 29};
        static constexpr uint32_t kValues[10] = {0, 1, 1, 1, 5, 6, 2, 1, 2, 8};
        uint32_t saved[10];
        for (int i = 0; i < 10; ++i) {
            saved[i] = render_state_get(s_, kStates[i]);
            render_state_set(s_, kStates[i], kValues[i]);
        }

        uint32_t vertex_count = 0, index_count = 0;
        std::vector<uint32_t> batch_ids;
        auto flush = [&] {
            bool drawn = false;
            if (vertex_count && guest_call<Conv::cdecl_, uint32_t>(s_, kRwIm3DTransform, vertices, vertex_count, 0u, 0x18u)) {
                drawn = guest_call<Conv::cdecl_, uint32_t>(s_, kRwIm3DRenderIndexedPrimitive, 3u, indices, index_count) != 0;
                guest_call<Conv::cdecl_, uint32_t>(s_, kRwIm3DEnd);
            }
            if (!drawn) {
                for (uint32_t id : batch_ids) {
                    hide_lights(id);
                }
            }
            batch_ids.clear();
            vertex_count = index_count = 0;
        };

        const float hour = static_cast<float>(mem::read<uint8_t>(kClockHours)) + static_cast<float>(mem::read<uint8_t>(kClockMinutes)) / 60.0f;
        const float daylight = saturate((hour - 5.5f) / 1.5f) * saturate((20.5f - hour) / 2.0f);
        const float lamps = std::max(1.0f - daylight, mem::read<float>(kFoggyness) * 0.8f);
        static constexpr uint8_t kPaints[][3] = {{175, 181, 180}, {53, 61, 66},  {134, 29, 25},  {30, 58, 99},  {189, 178, 143},
                                                 {32, 70, 53},    {203, 202, 190}, {87, 82, 76}, {109, 118, 134}, {172, 139, 65}};
        const uint32_t water_level = scratch() + 52;
        for (const auto& car : list) {
            CVector position = car.base;
            const DistantCarMesh::Geometry& mesh =
                car.boat ? static_cast<const DistantCarMesh::Geometry&>(boat_mesh) : static_cast<const DistantCarMesh::Geometry&>(car_mesh);
            CVector forward = car.direction;
            if (car.boat) {
                forward.z = 0;
                if (guest_call<Conv::cdecl_, uint32_t>(s_, kGetWaterLevelNoWaves, position.x, position.y, position.z, water_level, 0u, 0u) &
                    0xff) {
                    float level = mem::read<float>(water_level);
                    if (std::isfinite(level)) {
                        position.z = level;
                    }
                }
            }
            forward.Normalise();
            CVector right(forward.y, -forward.x, 0);
            right.Normalise();
            CVector up = CrossProduct(right, forward);
            up.Normalise();
            const auto& ground = *car.state;
            if (!car.boat && ground.grounded && now - ground.sample_time < 1000u &&
                (car.base - ground.sample_position).MagnitudeSqr() < 144.0f) {
                up = ground.ground_normal;
                CVector delta = car.base - ground.sample_position;
                float height = ground.ground_height - (up.x * delta.x + up.y * delta.y) / up.z;
                if (std::abs(height - car.base.z) < 2.0f) {
                    position.z = height;
                    forward = forward - up * DotProduct(forward, up);
                    forward.Normalise();
                    right = CrossProduct(forward, up);
                    right.Normalise();
                } else {
                    up = CrossProduct(right, forward);
                }
            }
            const float scale = car.boat ? 1.0f : kCarScale;
            auto world = [&](const CVector& p) { return position + (right * p.x + forward * p.y + up * p.z) * scale; };
            if (vertex_count + mesh.vertices.size() > kMaxVertices || index_count + mesh.indices.size() > kMaxIndices) {
                flush();
            }
            batch_ids.push_back(car.id);
            const uint32_t base = vertex_count;
            const float light_fade = car.fade * saturate((car.fade - 0.10f) / 0.90f) * fog_visibility(position);
            const float light_size = std::sqrt(light_fade);
            if (!car.state->appearanceSet) {
                car.state->paint = static_cast<uint8_t>(guest_call<Conv::cdecl_, uint32_t>(s_, kRand) % std::size(kPaints));
                car.state->appearanceSet = true;
            }
            const auto& paint = kPaints[car.state->paint % std::size(kPaints)];
            const float ambient = kNightAmbient * (1.0f - daylight) + 0.14f * daylight + daylight * 0.42f;
            const float diffuse = daylight * 0.34f;
            const uint32_t alpha = static_cast<uint32_t>(static_cast<int>(255 * car.fade)) << 24;
            auto rgb = [](float r, float g, float b, float light) {
                return (static_cast<uint32_t>(static_cast<int>(r * light)) << 16) | (static_cast<uint32_t>(static_cast<int>(g * light)) << 8) |
                       static_cast<uint32_t>(static_cast<int>(b * light));
            };
            const uint32_t night_colours[] = {rgb(paint[0], paint[1], paint[2], ambient), rgb(44, 62, 73, ambient),
                                              rgb(23, 24, 25, ambient),                    rgb(135, 139, 140, ambient),
                                              rgb(245, 239, 206, std::max(ambient, lamps)), rgb(175, 16, 10, std::max(ambient, lamps))};
            const float material_rgb[6][3] = {{static_cast<float>(paint[0]), static_cast<float>(paint[1]), static_cast<float>(paint[2])},
                                              {44, 62, 73},
                                              {23, 24, 25},
                                              {135, 139, 140},
                                              {245, 239, 206},
                                              {175, 16, 10}};
            const float material_floor[6] = {0.0f, 0.0f, 0.0f, 0.0f, lamps, lamps};
            const CVector sun(-0.35f, -0.45f, 0.82f);
            const float sun_r = DotProduct(right, sun), sun_f = DotProduct(forward, sun), sun_u = DotProduct(up, sun);
            const CVector rs = right * scale, fs = forward * scale, us = up * scale;
            const bool night_path = diffuse == 0.0f;
            const size_t mesh_vertices = mesh.vertices.size();
            static std::array<Im3DVertex, 1024> staged;
            for (size_t k = 0; k < mesh_vertices; ++k) {
                const auto& v = mesh.vertices.values[k];
                const CVector& lp = v.position;
                const CVector& ln = v.normal;
                Im3DVertex& o = staged[k];
                o.x = position.x + rs.x * lp.x + fs.x * lp.y + us.x * lp.z;
                o.y = position.y + rs.y * lp.x + fs.y * lp.y + us.y * lp.z;
                o.z = position.z + rs.z * lp.x + fs.z * lp.y + us.z * lp.z;
                o.nx = right.x * ln.x + forward.x * ln.y + up.x * ln.z;
                o.ny = right.y * ln.x + forward.y * ln.y + up.y * ln.z;
                o.nz = right.z * ln.x + forward.z * ln.y + up.z * ln.z;
                o.u = 0.0f;
                o.v = 0.0f;
                if (v.material == DistantCarMesh::BoatHull) {
                    const float light =
                        std::max(ambient + diffuse * std::max(0.0f, sun_r * ln.x + sun_f * ln.y + sun_u * ln.z), 0.30f);
                    o.colour = alpha | rgb(static_cast<float>((v.color >> 16) & 255), static_cast<float>((v.color >> 8) & 255),
                                           static_cast<float>(v.color & 255), light);
                } else if (night_path) {
                    o.colour = alpha | night_colours[v.material];
                } else {
                    const float* c = material_rgb[v.material];
                    const float light = std::max(ambient + diffuse * std::max(0.0f, sun_r * ln.x + sun_f * ln.y + sun_u * ln.z),
                                                 material_floor[v.material]);
                    o.colour = alpha | rgb(c[0], c[1], c[2], light);
                }
            }
            std::memcpy(mem::ptr(vertices + vertex_count * kIm3DVertexSize), staged.data(), mesh_vertices * sizeof(Im3DVertex));
            const size_t mesh_indices = mesh.indices.size();
            static std::array<uint16_t, 1536> staged_indices;
            for (size_t k = 0; k < mesh_indices; ++k) {
                staged_indices[k] = static_cast<uint16_t>(base + static_cast<uint32_t>(mesh.indices.values[k]));
            }
            std::memcpy(mem::ptr(indices + 2 * index_count), staged_indices.data(), mesh_indices * sizeof(uint16_t));
            vertex_count += static_cast<uint32_t>(mesh_vertices);
            index_count += static_cast<uint32_t>(mesh_indices);

            CVector view = camera_ - position;
            view.Normalise();
            if (car.boat) {
                float fwd = DotProduct(forward, view), side = DotProduct(right, view);
                float sector = saturate((fwd + 0.38f) / 0.15f);
                for (uint32_t lamp = 0; lamp < 3; ++lamp) {
                    bool port = lamp == 0, starboard = lamp == 1;
                    float strength = lamp == 2 ? 1.0f : sector * saturate(0.5f + (port ? -side : side) * 4.0f);
                    auto a = static_cast<uint8_t>(220 * light_fade * strength * (0.4f + 0.6f * lamps));
                    if (a < 4) {
                        continue;
                    }
                    CVector p = world({port ? -1.6f : starboard ? 1.6f : 0.0f, lamp == 2 ? -3.0f : 2.0f, 1.4f});
                    corona(model_lamp_id(car.id, lamp), starboard ? 30 : 255, port ? 25 : 240, lamp == 2 ? 220 : 20, a, p,
                           0.8f * light_size, far_clip_);
                }
                continue;
            }
            float facing = DotProduct(view, forward);
            float vertical = saturate((0.95f - std::abs(DotProduct(view, up))) / 0.45f);
            const float glow = 0.55f + 0.45f * lamps;
            for (uint32_t lamp = 0; lamp < 4; ++lamp) {
                bool front = lamp < 2;
                float directional = saturate(((front ? facing : -facing) + 0.45f) / 0.90f);
                auto a = static_cast<uint8_t>(255 * light_fade * directional * vertical * glow);
                if (a < 4) {
                    continue;
                }
                CVector p = world({(lamp % 2) ? 0.70f : -0.70f, front ? 2.42f : -2.42f, 0.74f});
                corona(model_lamp_id(car.id, lamp), 255, front ? 246 : 28, front ? 220 : 18, a, p, 1.6f * light_size, far_clip_);
            }
        }
        flush();
        for (int i = 9; i >= 0; --i) {
            render_state_set(s_, kStates[i], saved[i]);
        }
        drawn_ = list.size();
    }

public:
    size_t drawn_ = 0;

private:
    GuestState& s_;
    CVector camera_;
    float far_clip_;
    bool enabled_;
};

float view_distance_scale(float fov) {
    if (!std::isfinite(fov) || fov <= 0.0f || fov >= 70.0f) {
        return 1.0f;
    }
    return std::tan(fov * 0.00872664626f) / 0.700207538f;
}

struct Stats {
    std::atomic<bool> updated{false};
    std::atomic<bool> rendered{false};
    std::atomic<bool> modelled{false};
    std::atomic<bool> boats{false};
};

Stats& stats() {
    static Stats st;
    return st;
}

}

void traffic_init() {
    traffic().Clear();
    traffic().Reserve(kMaxImpostors);
}

void traffic_shutdown() { traffic().Clear(); }

void traffic_update(GuestState& s) {
    const CVector camera = placeable_coords(kTheCamera);
    const float far_clip = mem::read<float>(kCurrentFarClip);
    guest_call<Conv::thiscall>(s, kMakeRequestForNodesToBeLoaded, kPaths, camera.x - far_clip, camera.x + far_clip, camera.y - far_clip,
                               camera.y + far_clip);
    float density = std::clamp(mem::read<float>(kCarDensityMultiplier), 0.0f, 1.0f);
    if (mem::read<uint8_t>(kClockHours) <= 5) {
        density *= 0.65f;
    }
    density *= 1.0f - 0.22f * mem::read<float>(kRain);
    density *= 1.0f - 0.16f * mem::read<float>(kFoggyness);
    traffic().SetSignals(stop_for_cars(s, 1), stop_for_cars(s, 2));
    traffic().Update(mem::read<float>(kTimeStep) / 50.0f, kMaxImpostors, density, camera, far_clip);
    size_t active = std::count_if(traffic().cars.begin(), traffic().cars.end(), [](const auto& c) { return c.m_bActive; });
    if (active && !stats().updated.exchange(true)) {
        std::fprintf(stderr, "[P2] distant traffic: %zu cars and boats on the paths around the camera\n", active);
    }
}

void traffic_render(GuestState& s) {
    auto& sim = traffic();
    if (sim.cars.empty()) {
        return;
    }
    const CVector cam = placeable_coords(kTheCamera);
    const float max_dist = mem::read<float>(kCurrentFarClip);
    Frame models(s, cam, max_dist);
    static DistantTraffic::RealCars real;
    real.positions.clear();
    if (uint32_t pool = mem::read<uint32_t>(kVehiclePool)) {
        const uint32_t objects = mem::read<uint32_t>(pool), flags = mem::read<uint32_t>(pool + 4);
        const int32_t size = mem::read<int32_t>(pool + 8);
        for (int32_t i = 0; objects && flags && i < size; ++i) {
            if (mem::read<int8_t>(flags + static_cast<uint32_t>(i)) >= 0) {
                real.positions.push_back(placeable_coords(objects + static_cast<uint32_t>(i) * kVehicleSize));
            }
        }
    }
    const uint32_t active_cam = mem::read<uint8_t>(kTheCamera + kCameraActiveCam);
    const float near_scale = view_distance_scale(mem::read<float>(kTheCamera + kCameraCams + active_cam * kCamSize + kCamFov));
    size_t sprites = 0, boats = 0;
    for (auto& car : sim.cars) {
        if (!car.m_bActive || (car.m_bWaterNode && !maritime())) {
            continue;
        }
        const CVector pos = sim.RenderPosition(car), dir = sim.RenderDirection(car);
        const float dist_sq = (pos - cam).MagnitudeSqr2D();
        const float high = std::clamp((cam.z - pos.z - 40.0f) / 60.0f, 0.0f, 1.0f);
        if (dist_sq > max_dist * max_dist || (dist_sq < 140.0f * 140.0f && high <= 0.0f)) {
            continue;
        }
        const float dist = std::sqrt(dist_sq);
        if (dist < 0.001f) {
            continue;
        }
        const bool approaching = DotProduct(dir, cam - pos) > 0.0f;
        const uint8_t red = 255;
        const uint8_t green = car.m_bWaterNode ? 242 : approaching ? 255 : 40;
        const uint8_t blue = car.m_bWaterNode ? 218 : approaching ? 230 : 40;
        float fade = std::clamp((max_dist - dist) / 250.0f, 0.0f, 1.0f) *
                     std::max(high, std::clamp((dist * near_scale - 140.0f) / 120.0f, 0.0f, 1.0f));
        fade *= real.Fade(pos);
        if (models.add(pos, dir, car.m_visual, car.m_nCoronaId, fade, car.m_bWaterNode)) {
            boats += car.m_bWaterNode;
            continue;
        }
        float size = 4.0f;
        fade *= car.m_visual.fade;
        auto alpha = static_cast<uint8_t>(150 * fade);
        uint8_t side_alpha = 0;
        float boat_cross = 0.0f;
        CVector port, starboard;
        if (car.m_bWaterNode) {
            const float tx = cam.x - pos.x, ty = cam.y - pos.y;
            const float len = std::sqrt(tx * tx + ty * ty);
            if (len > 0.001f) {
                const float fwd = (dir.x * tx + dir.y * ty) / len;
                boat_cross = dir.x * ty - dir.y * tx;
                const float sector = std::clamp((fwd + 0.38f) / 0.15f, 0.0f, 1.0f);
                size = 2.6f;
                alpha = static_cast<uint8_t>((70.0f + 40.0f * sector) * fade);
                side_alpha = static_cast<uint8_t>(180.0f * fade * sector);
                port = pos + CVector(-dir.y * 2.0f, dir.x * 2.0f, 0.0f);
                starboard = pos + CVector(dir.y * 2.0f, -dir.x * 2.0f, 0.0f);
            }
        }
        if (!alpha && !side_alpha) {
            continue;
        }
        if (alpha) {
            corona(car.m_nCoronaId, red, green, blue, alpha, pos, size, max_dist);
            ++sprites;
        }
        if (car.m_bWaterNode && side_alpha) {
            const uint32_t base = car.m_nCoronaId - 0x7F000000u;
            if (boat_cross >= 0.0f) {
                corona(0x7E000000u + base, 255, 30, 30, side_alpha, port, 2.4f, max_dist);
            }
            if (boat_cross <= 0.0f) {
                corona(0x7D000000u + base, 30, 255, 60, side_alpha, starboard, 2.4f, max_dist);
            }
            boats += 1;
        }
    }
    models.flush_frame();
    if (sprites && !stats().rendered.exchange(true)) {
        std::fprintf(stderr, "[P2] distant traffic: %zu cars shown as lights\n", sprites);
    }
    if (models.drawn_ && !stats().modelled.exchange(true)) {
        std::fprintf(stderr, "[P2] distant traffic: %zu cars and boats drawn as models (camera FOV %.1f)\n", models.drawn_,
                     mem::read<float>(kTheCamera + kCameraCams + active_cam * kCamSize + kCamFov));
    }
    if (boats && !stats().boats.exchange(true)) {
        std::fprintf(stderr, "[P2] distant traffic: boats on the water paths\n");
    }
}

}
