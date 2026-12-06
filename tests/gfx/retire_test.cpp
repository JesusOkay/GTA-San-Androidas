// T2: deferred GPU destruction (docs/modern/08-threading.md).
//
// - Synchronous mode collapses to immediate destroy at the same point.
// - Deferred mode destroys only once the consumer has passed the retire frame
//   (2 queued draws referencing a texture: destroy runs after both replayed).
// - Bound-while-destroyed model (docs/audit3/04-lifetime.md): releasing a
//   texture whose level surface is still bound keeps the surface alive until
//   unbind; the old force-destroy lets a stale slot resolve to a different
//   object (LIFO/LIFO ABA).
#include "check.hpp"

#include "gfx/cmd_queue.hpp"
#include "gfx/retire.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace ma::gfx;

namespace {

GpuTexture* fake_texture(uintptr_t id) { return reinterpret_cast<GpuTexture*>(id); }
GpuBuffer* fake_buffer(uintptr_t id) { return reinterpret_cast<GpuBuffer*>(id); }

struct MockRenderer : Renderer {
    std::vector<std::string> log;

    void set_layer(void*) override {}
    GpuTexture* create_texture(const TextureInfo&) override { return nullptr; }
    void destroy_texture(GpuTexture*) override { log.emplace_back("destroy_texture"); }
    const TextureInfo& texture_info(const GpuTexture*) const override {
        static TextureInfo info;
        return info;
    }
    void upload(GpuTexture*, uint32_t, uint32_t, const void*, uint32_t) override {}
    GpuBuffer* create_buffer(uint32_t) override { return nullptr; }
    void destroy_buffer(GpuBuffer*) override { log.emplace_back("destroy_buffer"); }
    void update_buffer(GpuBuffer*, const uint8_t*, uint32_t, uint32_t, BufferWrite) override {}
    BufferStats buffer_stats() const override { return {}; }
    void set_targets(RenderTarget, GpuTexture*) override {}
    void clear(uint32_t, std::span<const Rect>, const Viewport&, uint32_t, float, uint32_t) override {}
    void draw(const DrawCall&) override { log.emplace_back("draw"); }
    bool draw_light_pools(const LightPoolPass&) override { return true; }
    void stretch(RenderTarget, const Rect&, RenderTarget, const Rect&, bool) override {}
    void generate_mipmaps(GpuTexture*) override {}
    bool read_back(RenderTarget, void*, uint32_t) override { return false; }
    void present(GpuTexture*) override {}
    void present_image(const uint8_t*, uint32_t, uint32_t, uint32_t) override {}
    uint64_t frame() const override { return 0; }
    uint64_t image_frame() const override { return 0; }
};

void test_sync_destroys_immediately() {
    // No render thread: retire_*() destroys inline, nothing is queued.
    RetireList retire;
    CHECK(!retire.deferred());
    std::vector<std::string> destroyed;
    retire.retire_texture(fake_texture(0x1000), 7,
                          [&](GpuTexture*) { destroyed.emplace_back("texture"); });
    retire.retire_buffer(fake_buffer(0x2000), 7, [&](GpuBuffer*) { destroyed.emplace_back("buffer"); });
    CHECK(destroyed.size() == 2u);
    CHECK(destroyed[0] == "texture");
    CHECK(destroyed[1] == "buffer");
    CHECK(retire.pending() == 0u);
    // Empty callbacks and null handles are tolerated no-ops.
    retire.retire_texture(fake_texture(0x1000), 7, {});
    retire.retire_texture(nullptr, 7, [&](GpuTexture*) { destroyed.emplace_back("never"); });
    retire.retire_buffer(nullptr, 7, [&](GpuBuffer*) { destroyed.emplace_back("never"); });
    CHECK(destroyed.size() == 2u);
    CHECK(retire.pending() == 0u);
}

void test_deferred_waits_for_frame() {
    RetireList retire;
    retire.set_deferred(true);
    CHECK(retire.deferred());
    std::vector<std::string> destroyed;
    retire.retire_texture(fake_texture(0xaaa), 5, [&](GpuTexture*) { destroyed.emplace_back("A"); });
    retire.retire_buffer(fake_buffer(0xbbb), 5, [&](GpuBuffer*) { destroyed.emplace_back("B"); });
    retire.retire_texture(fake_texture(0xccc), 7, [&](GpuTexture*) { destroyed.emplace_back("C"); });
    CHECK(retire.pending() == 3u);
    retire.collect(4);
    CHECK(destroyed.empty());
    CHECK(retire.pending() == 3u);
    retire.collect(5);
    CHECK(destroyed.size() == 2u);
    CHECK(destroyed[0] == "A");
    CHECK(destroyed[1] == "B");
    CHECK(retire.pending() == 1u);
    retire.collect(7);
    CHECK(destroyed.size() == 3u);
    CHECK(destroyed[2] == "C");
    CHECK(retire.pending() == 0u);
    retire.collect(1000); // drained: no-op
    CHECK(destroyed.size() == 3u);
}

void test_drain_destroys_all_in_order() {
    RetireList retire;
    retire.set_deferred(true);
    std::vector<std::string> destroyed;
    retire.retire_buffer(fake_buffer(1), 100, [&](GpuBuffer*) { destroyed.emplace_back("b1"); });
    retire.retire_texture(fake_texture(2), 200, [&](GpuTexture*) { destroyed.emplace_back("t2"); });
    retire.retire_buffer(fake_buffer(3), 50, [&](GpuBuffer*) { destroyed.emplace_back("b3"); });
    retire.drain();
    CHECK(destroyed.size() == 3u);
    CHECK(destroyed[0] == "b1");
    CHECK(destroyed[1] == "t2");
    CHECK(destroyed[2] == "b3");
    CHECK(retire.pending() == 0u);
}

void test_queued_draws_then_destroy() {
    // Deferred: a texture with 2 queued draws is destroyed only after both
    // replayed on the consumer.
    CommandQueue queue;
    RetireList retire;
    retire.set_deferred(true);
    MockRenderer renderer;
    GpuTexture* tex = fake_texture(0x1000);

    DrawCall call;
    call.textures[0] = tex;
    call.vertex_count = 3;
    queue.draw(call);
    queue.draw(call);
    queue.end_frame();
    retire.retire_texture(tex, 1, [&](GpuTexture* t) { renderer.destroy_texture(t); });
    CHECK(retire.pending() == 1u);

    Frame frame;
    CHECK(queue.try_pop(frame));
    CHECK(frame.commands.size() == 2u);
    retire.collect(0); // consumer has not reached frame 1 yet
    CHECK(renderer.log.empty());
    replay_frame(renderer, frame);
    CHECK(renderer.log.size() == 2u);
    CHECK(renderer.log[0] == "draw");
    CHECK(renderer.log[1] == "draw");
    retire.collect(1); // consumer replayed frame 1: safe to destroy now
    CHECK(renderer.log.size() == 3u);
    CHECK(renderer.log[2] == "destroy_texture");
    CHECK(retire.pending() == 0u);
}

// Minimal model of the audit3/04 refcount rule: LIFO slot reuse plus LIFO
// guest-address reuse, device slot holding a surface guest, texture destructor
// either force-destroying (old) or releasing + orphaning (new).
struct Model {
    struct Object {
        bool texture = false;
        int refs = 0;
        int container = 0; // surface -> texture guest, 0 for standalone
        int linked = -1;   // texture -> level-surface guest
        bool alive = false;
    };
    std::vector<Object> slots;
    std::vector<int> free_slots; // LIFO
    std::vector<int> free_guests; // LIFO guest addresses
    int next_guest = 100;

    int alloc_guest() {
        if (!free_guests.empty()) {
            int g = free_guests.back();
            free_guests.pop_back();
            return g;
        }
        return next_guest++;
    }
    int wrap(bool texture) {
        int slot;
        if (!free_slots.empty()) {
            slot = free_slots.back();
            free_slots.pop_back();
        } else {
            slot = static_cast<int>(slots.size());
            slots.push_back({});
        }
        slots[slot] = Object{.texture = texture, .refs = 1, .alive = true};
        return slot;
    }
    int guest_of(int slot) {
        int g = alloc_guest();
        slots[slot].alive = true;
        return g;
    }
    void add_ref(int slot) { ++slots[slot].refs; }
    void release(int slot, int guest, std::vector<int>& freed_guests) {
        if (--slots[slot].refs == 0) {
            slots[slot].alive = false;
            free_slots.push_back(slot);
            free_guests.push_back(guest);
            freed_guests.push_back(guest);
        }
    }
    void destroy(int slot, int guest, std::vector<int>& freed) { // old path: ignores refcounts
        slots[slot].alive = false;
        free_slots.push_back(slot);
        free_guests.push_back(guest);
        freed.push_back(guest);
    }
};

void test_bound_surface_outlives_texture() {
    // New rule (release + orphan): the bound surface stays alive until unbind.
    Model m;
    std::vector<int> freed;
    int tex_slot = m.wrap(true);
    int tex_guest = m.guest_of(tex_slot);
    int surf_slot = m.wrap(false);
    int surf_guest = m.guest_of(surf_slot);
    m.slots[surf_slot].container = tex_guest;
    m.slots[tex_slot].linked = surf_guest;
    m.add_ref(surf_slot); // device render_target bind holds a ref
    int device_rt = surf_guest;

    // Game releases the texture to zero: destructor releases (not destroys)
    // the level surface and orphans it (texture back-pointer cleared).
    m.slots[surf_slot].container = tex_guest; // still set; orphan only clears texture link
    m.release(surf_slot, surf_guest, freed);
    m.slots[tex_slot].alive = false; // texture object itself is gone
    m.free_slots.push_back(tex_slot);
    m.free_guests.push_back(tex_guest);

    CHECK(m.slots[surf_slot].alive); // bound => alive
    CHECK(m.slots[surf_slot].refs == 1);
    // A new texture + surface must NOT alias the still-bound slot/guest.
    int tex2_slot = m.wrap(true);
    int tex2_guest = m.guest_of(tex2_slot);
    int surf2_slot = m.wrap(false);
    int surf2_guest = m.guest_of(surf2_slot);
    CHECK(surf2_guest != device_rt); // LIFO reuses the texture guest first, not the live surface guest
    CHECK(surf2_slot != surf_slot);
    (void)tex2_guest;
    // Unbind drops the last ref: the orphan dies now.
    m.release(surf_slot, surf_guest, freed);
    CHECK(!m.slots[surf_slot].alive);
    CHECK(device_rt == surf_guest); // device slot value unchanged throughout; it just resolves to null now
}

void test_old_force_destroy_aliases() {
    // Old rule (destroy ignores refcounts): proves the hazard the fix closes.
    Model m;
    std::vector<int> freed;
    int tex_slot = m.wrap(true);
    int tex_guest = m.guest_of(tex_slot);
    int surf_slot = m.wrap(false);
    int surf_guest = m.guest_of(surf_slot);
    m.slots[surf_slot].container = tex_guest;
    m.add_ref(surf_slot); // device render_target bind
    int device_rt = surf_guest;

    m.destroy(surf_slot, surf_guest, freed); // force-destroy despite refs == 2
    m.slots[tex_slot].alive = false;
    m.free_slots.push_back(tex_slot);
    m.free_guests.push_back(tex_guest);

    // Streaming churn allocates between teardown and the next surface: the
    // texture's own slot/guest go first, then the force-freed surface slot and
    // guest address come back out of the LIFO free lists, so the stale device
    // slot silently resolves to a different surface.
    int churn_slot = m.wrap(true);
    int churn_guest = m.guest_of(churn_slot);
    (void)churn_slot;
    (void)churn_guest;
    int surf2_slot = m.wrap(false);
    int surf2_guest = m.guest_of(surf2_slot);
    CHECK(surf2_slot == surf_slot);
    CHECK(surf2_guest == device_rt);
    CHECK(m.slots[surf2_slot].alive); // stale slot passes all "is it alive" checks
}

} // namespace

int main() {
    test_sync_destroys_immediately();
    test_deferred_waits_for_frame();
    test_drain_destroys_all_in_order();
    test_queued_draws_then_destroy();
    test_bound_surface_outlives_texture();
    test_old_force_destroy_aliases();
    return ma::test::finish("retire");
}
