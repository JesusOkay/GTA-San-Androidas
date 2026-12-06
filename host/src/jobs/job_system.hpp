#pragma once

#include "topology.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ma::host::jobs {

enum class Priority { Normal, High };
enum class WorkerMode { Auto, Manual };

struct JobConfig {
    WorkerMode mode = WorkerMode::Auto;
    uint32_t manual_workers = 0;      // iff Manual (0 = no threads, submit runs inline)
    uint32_t max_workers = 6;         // hard clamp for both modes
    uint32_t background_budget = 4;   // Auto workers never exceed this (game thread keeps cores)
    // Optional per-worker setup (e.g. affinity). Null = OFF: no pinning by default.
    // Must not throw; runs once on each worker thread before it takes jobs.
    std::function<void(uint32_t worker_index)> affinity;
};

// Pure worker-count policy, unit-tested directly: Manual clamps to
// max_workers; Auto returns 0 (run inline) when the topology is a fallback
// guess on a <=4-core device, else min(clamp(big, 1, max), budget).
uint32_t suggest_workers(const CpuTopology& topo, const JobConfig& cfg);

// Fixed worker pool created once in the constructor. Workers park on a
// condition_variable (no busy-wait); submits from outside block when the
// bounded queue is full (backpressure, no unbounded growth). A submit made
// on a worker thread runs inline on that thread instead (never blocks), so a
// job may submit children and wait for them without deadlocking. Destruction
// drains queued jobs, then joins. Never creates threads per job, never pins
// unless cfg.affinity.
class JobSystem {
  public:
    struct State {
        std::mutex mutex;
        std::condition_variable done_cv;
        bool done = false;
        std::exception_ptr error;
    };
    class Job {
      public:
        Job() = default;
        void wait() const;  // blocks until done; rethrows the job's exception, if any
        explicit operator bool() const { return static_cast<bool>(state_); }

      private:
        friend class JobSystem;
        explicit Job(std::shared_ptr<State> s) : state_(std::move(s)) {}
        std::shared_ptr<State> state_;
    };

    explicit JobSystem(const CpuTopology& topo, JobConfig cfg = {});
    ~JobSystem();
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    Job submit(std::function<void()> fn, Priority priority = Priority::Normal);
    uint32_t worker_count() const { return static_cast<uint32_t>(workers_.size()); }

  private:
    struct Item {
        std::function<void()> fn;
        std::shared_ptr<State> state;
    };
    void run_worker();
    void run_inline(std::function<void()>& fn, const std::shared_ptr<State>& state);

    JobConfig cfg_;
    std::vector<std::thread> workers_;  // fixed after construction
    std::mutex mutex_;
    std::condition_variable work_cv_;   // workers sleep here
    std::condition_variable space_cv_;  // submitters wait here when full
    std::deque<Item> high_;
    std::deque<Item> normal_;
    bool stopping_ = false;
    static constexpr size_t kCapacity = 256;
};

}  // namespace ma::host::jobs
