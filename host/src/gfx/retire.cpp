#include "gfx/retire.hpp"

namespace ma::gfx {

void RetireList::retire_texture(GpuTexture* texture, uint64_t frame, DestroyTexture destroy) {
    if (texture == nullptr) {
        return;
    }
    if (!deferred_.load(std::memory_order_relaxed)) {
        if (destroy) {
            destroy(texture);
        }
        return;
    }
    std::lock_guard lock(mutex_);
    Entry entry;
    entry.ptr = texture;
    entry.frame = frame;
    entry.texture = true;
    entry.destroy_texture = std::move(destroy);
    pending_.push_back(std::move(entry));
}

void RetireList::retire_buffer(GpuBuffer* buffer, uint64_t frame, DestroyBuffer destroy) {
    if (buffer == nullptr) {
        return;
    }
    if (!deferred_.load(std::memory_order_relaxed)) {
        if (destroy) {
            destroy(buffer);
        }
        return;
    }
    std::lock_guard lock(mutex_);
    Entry entry;
    entry.ptr = buffer;
    entry.frame = frame;
    entry.texture = false;
    entry.destroy_buffer = std::move(destroy);
    pending_.push_back(std::move(entry));
}

size_t RetireList::pending() const {
    std::lock_guard lock(mutex_);
    return pending_.size();
}

void RetireList::run(Entry& entry) {
    if (entry.texture) {
        if (entry.destroy_texture) {
            entry.destroy_texture(static_cast<GpuTexture*>(entry.ptr));
        }
    } else if (entry.destroy_buffer) {
        entry.destroy_buffer(static_cast<GpuBuffer*>(entry.ptr));
    }
}

void RetireList::collect(uint64_t completed_frame) {
    std::vector<Entry> due;
    {
        std::lock_guard lock(mutex_);
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (it->frame <= completed_frame) {
                due.push_back(std::move(*it));
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& entry : due) {
        run(entry);
    }
}

void RetireList::drain() {
    std::vector<Entry> due;
    {
        std::lock_guard lock(mutex_);
        due = std::move(pending_);
        pending_.clear();
    }
    for (auto& entry : due) {
        run(entry);
    }
}

} // namespace ma::gfx
