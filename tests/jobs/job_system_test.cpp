// JobSystem tests: worker policy, FIFO + priority lane, wait(), exceptions,
// inline mode, bounded-queue backpressure and drain-on-shutdown.
#include "jobs/job_system.hpp"

#include "check.hpp"

#include <atomic>
#include <future>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {

using ma::host::jobs::CpuTopology;
using ma::host::jobs::JobConfig;
using ma::host::jobs::JobSystem;
using ma::host::jobs::Priority;
using ma::host::jobs::WorkerMode;
using ma::host::jobs::suggest_workers;

JobConfig manual(uint32_t n) {
    JobConfig c;
    c.mode = WorkerMode::Manual;
    c.manual_workers = n;
    return c;
}

CpuTopology topo(uint32_t total, uint32_t big, bool fallback = false) {
    CpuTopology t;
    t.total_cores = total;
    t.big_cores = big;
    t.max_khz = 2000000;
    t.from_fallback = fallback;
    return t;
}

void test_suggest_workers() {
    CHECK(suggest_workers(topo(8, 4), JobConfig()) == 4);  // min(big, budget=4)
    CHECK(suggest_workers(topo(8, 2), JobConfig()) == 2);
    CHECK(suggest_workers(topo(8, 6), JobConfig()) == 4);  // budget caps big clusters
    CHECK(suggest_workers(topo(4, 4, true), JobConfig()) == 0);  // small fallback: inline
    CHECK(suggest_workers(topo(8, 8, true), JobConfig()) == 4);  // big fallback still capped
    CHECK(suggest_workers(topo(8, 4), manual(2)) == 2);
    CHECK(suggest_workers(topo(8, 4), manual(99)) == 6);  // manual clamped to max
    CHECK(suggest_workers(topo(8, 4), manual(0)) == 0);
}

void test_inline_mode() {
    JobSystem js(topo(4, 4, true), manual(0));  // suggest path also yields 0 in Auto
    CHECK(js.worker_count() == 0);
    int v = 0;
    auto job = js.submit([&] { v = 42; });
    CHECK(static_cast<bool>(job));
    job.wait();
    CHECK(v == 42);
}

void test_parallel_counter() {
    JobSystem js(topo(8, 4), manual(4));
    CHECK(js.worker_count() == 4);
    std::atomic<int> n{0};
    std::vector<JobSystem::Job> jobs;
    for (int i = 0; i < 200; ++i) {
        jobs.push_back(js.submit([&] { ++n; }));
    }
    for (auto& j : jobs) {
        j.wait();
    }
    CHECK(n.load() == 200);
}

void test_fifo_single_worker() {
    JobSystem js(topo(8, 4), manual(1));
    std::mutex m;
    std::vector<int> order;
    std::vector<JobSystem::Job> jobs;
    for (int i = 0; i < 64; ++i) {
        jobs.push_back(js.submit([&, i] {
            std::lock_guard<std::mutex> lock(m);
            order.push_back(i);
        }));
    }
    for (auto& j : jobs) {
        j.wait();
    }
    CHECK(order.size() == 64);
    for (size_t i = 0; i < order.size(); ++i) {
        CHECK(order[i] == static_cast<int>(i));
    }
}

void test_priority_lane() {
    JobSystem js(topo(8, 4), manual(1));
    std::promise<void> gate;
    auto gate_future = gate.get_future().share();
    // Occupies the single worker while both lanes fill behind it.
    auto blocker = js.submit([&] { gate_future.wait(); });
    std::mutex m;
    std::vector<int> order;
    auto normal = js.submit([&] {
        std::lock_guard<std::mutex> lock(m);
        order.push_back(0);
    });
    auto high = js.submit(
        [&] {
            std::lock_guard<std::mutex> lock(m);
            order.push_back(1);
        },
        Priority::High);
    gate.set_value();
    blocker.wait();
    high.wait();
    normal.wait();
    CHECK(order.size() == 2 && order[0] == 1 && order[1] == 0);
}

void test_exception_propagates() {
    JobSystem js(topo(8, 4), manual(2));
    auto job = js.submit([] { throw std::runtime_error("boom"); });
    bool caught = false;
    try {
        job.wait();
    } catch (const std::runtime_error&) {
        caught = true;
    }
    CHECK(caught);
}

void test_shutdown_drains() {
    std::atomic<int> n{0};
    {
        JobSystem js(topo(8, 4), manual(2));
        for (int i = 0; i < 50; ++i) {
            js.submit([&] { ++n; });  // never waited: destructor must drain
        }
    }
    CHECK(n.load() == 50);
}

void test_affinity_called_per_worker() {
    JobConfig c = manual(3);
    std::atomic<int> calls{0};
    c.affinity = [&](uint32_t) { ++calls; };
    {
        JobSystem js(topo(8, 4), c);
        CHECK(js.worker_count() == 3);
        js.submit([] {}).wait();  // ensure workers are up before destruction
    }
    CHECK(calls.load() == 3);
}

void test_throwing_affinity_does_not_terminate() {
    // J2: a throwing affinity callback must not terminate the process.
    // Pre-fix the exception escapes the worker thread -> std::terminate.
    JobConfig c = manual(2);
    c.affinity = [](uint32_t) { throw std::runtime_error("pin failed"); };
    std::atomic<int> n{0};
    {
        JobSystem js(topo(8, 4), c);
        CHECK(js.worker_count() == 2);
        auto job = js.submit([&] { ++n; });
        job.wait();
        auto high = js.submit([&] { ++n; }, Priority::High);
        high.wait();
    }
    CHECK(n.load() == 2);
}

}  // namespace

int main() {
    test_suggest_workers();
    test_inline_mode();
    test_parallel_counter();
    test_fifo_single_worker();
    test_priority_lane();
    test_exception_propagates();
    test_shutdown_drains();
    test_affinity_called_per_worker();
    test_throwing_affinity_does_not_terminate();
    return ma::test::finish("test_job_system");
}
