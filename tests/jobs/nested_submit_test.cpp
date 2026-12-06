// J1 regression: submitting from inside a worker must not deadlock, and a
// pool with nested jobs must shut down cleanly. Worker-originated submits
// run inline on the calling worker (see job_system.hpp), so waiting for a
// child from inside a job is safe (it serializes) instead of hanging.
#include "jobs/job_system.hpp"

#include "check.hpp"

#include <atomic>
#include <vector>

namespace {

using ma::host::jobs::CpuTopology;
using ma::host::jobs::JobConfig;
using ma::host::jobs::JobSystem;
using ma::host::jobs::WorkerMode;

JobConfig manual(uint32_t n) {
    JobConfig c;
    c.mode = WorkerMode::Manual;
    c.manual_workers = n;
    return c;
}

CpuTopology topo(uint32_t total, uint32_t big) {
    CpuTopology t;
    t.total_cores = total;
    t.big_cores = big;
    t.max_khz = 2000000;
    return t;
}

void test_nested_submit_single_worker() {
    // Pre-fix: the only worker runs the parent while the parent waits for a
    // queued child -> deadlock (this test then hangs; run under `timeout`).
    JobSystem js(topo(8, 4), manual(1));
    std::atomic<int> child_ran{0};
    auto parent = js.submit([&] {
        auto child = js.submit([&] { ++child_ran; });
        child.wait();
    });
    parent.wait();
    CHECK(child_ran.load() == 1);
}

void test_nested_submit_under_pressure() {
    // Pre-fix: every worker blocks in a bounded-queue submit while the queue
    // is full and nobody drains -> deadlock. 2 parents x 300 children each
    // overflows the 256-slot queue without inline nesting.
    JobSystem js(topo(8, 4), manual(2));
    std::atomic<int> ran{0};
    std::vector<JobSystem::Job> parents;
    for (int p = 0; p < 2; ++p) {
        parents.push_back(js.submit([&] {
            std::vector<JobSystem::Job> kids;
            for (int i = 0; i < 300; ++i) {
                kids.push_back(js.submit([&] { ++ran; }));
            }
            for (auto& k : kids) {
                k.wait();
            }
        }));
    }
    for (auto& p : parents) {
        p.wait();
    }
    CHECK(ran.load() == 600);
}

void test_shutdown_with_unwaited_nested() {
    // Destructor must drain and join even with nested jobs never waited on.
    std::atomic<int> ran{0};
    {
        JobSystem js(topo(8, 4), manual(2));
        for (int i = 0; i < 50; ++i) {
            js.submit([&, i] {
                if (i % 2 == 0) {
                    js.submit([&] { ++ran; });
                }
                ++ran;
            });
        }
    }
    CHECK(ran.load() == 75);
}

} // namespace

int main() {
    test_nested_submit_single_worker();
    test_nested_submit_under_pressure();
    test_shutdown_with_unwaited_nested();
    return ma::test::finish("nested_submit");
}
