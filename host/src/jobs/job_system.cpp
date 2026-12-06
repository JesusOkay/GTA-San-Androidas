#include "job_system.hpp"

#include <algorithm>

namespace ma::host::jobs {

namespace {
// Set while a pool worker runs a job. Worker-originated submits run inline
// (see submit): a blocked worker could otherwise deadlock jobs it waits on
// and stall shutdown. Applies to every JobSystem on the thread, which is
// conservative but always safe.
thread_local bool t_in_worker = false;
}

uint32_t suggest_workers(const CpuTopology& topo, const JobConfig& cfg) {
    if (cfg.max_workers == 0) {
        return 0;
    }
    if (cfg.mode == WorkerMode::Manual) {
        return std::min(cfg.manual_workers, cfg.max_workers);
    }
    if (topo.from_fallback && topo.total_cores <= 4) {
        return 0;
    }
    const uint32_t base = std::clamp(topo.big_cores ? topo.big_cores : topo.total_cores, 1u, cfg.max_workers);
    return std::min(base, cfg.background_budget);
}

JobSystem::JobSystem(const CpuTopology& topo, JobConfig cfg) : cfg_(std::move(cfg)) {
    const uint32_t n = suggest_workers(topo, cfg_);
    workers_.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        workers_.emplace_back([this, i] {
            if (cfg_.affinity) {
                try {
                    cfg_.affinity(i);
                } catch (...) {
                    // The header says affinity must not throw; survive a
                    // throwing callback instead of terminating the process.
                    // The worker still runs, just without its pinning.
                }
            }
            run_worker();
        });
    }
}

JobSystem::~JobSystem() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    work_cv_.notify_all();
    space_cv_.notify_all();
    for (auto& w : workers_) {
        w.join();
    }
}

void JobSystem::run_inline(std::function<void()>& fn, const std::shared_ptr<State>& state) {
    try {
        fn();
    } catch (...) {
        state->error = std::current_exception();
    }
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->done = true;
    }
    state->done_cv.notify_all();
}

JobSystem::Job JobSystem::submit(std::function<void()> fn, Priority priority) {
    auto state = std::make_shared<State>();
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (t_in_worker) {
            // Worker-originated: never block (a worker waiting on queue space
            // while holding a job nobody else can drain deadlocks, and so does
            // waiting on a child only this worker could run). Run inline on
            // the calling worker instead: nested parallelism serializes.
            // shortcut: nested jobs never run concurrently with their parent.
            lock.unlock();
            run_inline(fn, state);
            return Job(state);
        }
        if (!stopping_ && !workers_.empty()) {
            space_cv_.wait(lock, [&] { return stopping_ || (high_.size() + normal_.size()) < kCapacity; });
        }
        if (stopping_ || workers_.empty()) {
            // Zero-worker (inline) mode, or racing shutdown: run on the caller.
            lock.unlock();
            run_inline(fn, state);
            return Job(state);
        }
        if (priority == Priority::High) {
            high_.push_back(Item{std::move(fn), state});
        } else {
            normal_.push_back(Item{std::move(fn), state});
        }
    }
    work_cv_.notify_one();
    return Job(state);
}

void JobSystem::run_worker() {
    t_in_worker = true;
    for (;;) {
        Item item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            work_cv_.wait(lock, [&] { return stopping_ || !high_.empty() || !normal_.empty(); });
            if (stopping_ && high_.empty() && normal_.empty()) {
                return;
            }
            if (!high_.empty()) {
                item = std::move(high_.front());
                high_.pop_front();
            } else {
                item = std::move(normal_.front());
                normal_.pop_front();
            }
            space_cv_.notify_one();
        }
        run_inline(item.fn, item.state);
    }
}

void JobSystem::Job::wait() const {
    if (!state_) {
        return;
    }
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->done_cv.wait(lock, [&] { return state_->done; });
    if (state_->error) {
        std::rethrow_exception(state_->error);
    }
}

}  // namespace ma::host::jobs
