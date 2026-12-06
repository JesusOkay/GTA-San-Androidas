// Topology parser tests with fake sysfs trees (no device needed).
#include "jobs/topology.hpp"

#include "check.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ma::host::jobs::CpuTopology;
using ma::host::jobs::read_topology;

struct Spec {
    long cap = -1;  // -1 = file absent
    long khz = -1;
};

fs::path make_tree(const std::vector<Spec>& cores, const char* name) {
    const fs::path root = fs::temp_directory_path() / ("ma_jobs_topo_" + std::string(name));
    fs::remove_all(root);
    for (size_t i = 0; i < cores.size(); ++i) {
        const fs::path cpu = root / ("cpu" + std::to_string(i));
        fs::create_directories(cpu / "cpufreq");
        if (cores[i].cap >= 0) {
            std::ofstream(cpu / "cpu_capacity") << cores[i].cap << "\n";
        }
        if (cores[i].khz >= 0) {
            std::ofstream(cpu / "cpufreq" / "cpuinfo_max_freq") << cores[i].khz << "\n";
        }
    }
    // Decoy entries the parser must ignore.
    std::ofstream(root / "README") << "not a cpu\n";
    return root;
}

void test_snapdragon_4_3_1() {
    // 8-core 4 big + 3 mid + 1 little (Snapdragon-style), capacities + freqs.
    const std::vector<Spec> cores = {{1024, 2400000}, {1024, 2400000}, {1024, 2400000}, {1024, 2400000},
                                    {768, 2000000},  {768, 2000000},  {768, 2000000},
                                    {512, 1800000}};
    const CpuTopology t = read_topology(make_tree(cores, "431").string());
    CHECK(t.total_cores == 8);
    CHECK(t.big_cores == 4);
    CHECK(t.max_khz == 2400000);
    CHECK(!t.from_fallback);
}

void test_4_4() {
    const std::vector<Spec> cores = {{1024, -1}, {1024, -1}, {1024, -1}, {1024, -1}, {512, -1}, {512, -1}, {512, -1}, {512, -1}};
    const CpuTopology t = read_topology(make_tree(cores, "44").string());
    CHECK(t.total_cores == 8);
    CHECK(t.big_cores == 4);
    CHECK(t.max_khz == 0);
    CHECK(!t.from_fallback);
}

void test_single_cluster() {
    const std::vector<Spec> cores = {{1024, 2000000}, {1024, 2000000}, {1024, 2000000}, {1024, 2000000}};
    const CpuTopology t = read_topology(make_tree(cores, "single").string());
    CHECK(t.total_cores == 4);
    CHECK(t.big_cores == 4);
    CHECK(!t.from_fallback);
}

void test_freq_only() {
    const std::vector<Spec> cores = {{-1, 2800000}, {-1, 2800000}, {-1, 2800000}, {-1, 2800000},
                                    {-1, 1900000}, {-1, 1900000}, {-1, 1900000}, {-1, 1900000}};
    const CpuTopology t = read_topology(make_tree(cores, "freq").string());
    CHECK(t.total_cores == 8);
    CHECK(t.big_cores == 4);
    CHECK(t.max_khz == 2800000);
    CHECK(!t.from_fallback);
}

void test_missing_files() {
    const CpuTopology t = read_topology("/nonexistent/ma_jobs_no_such_dir");
    CHECK(t.from_fallback);
    CHECK(t.total_cores >= 1 && t.total_cores <= 8);
    CHECK(t.big_cores == t.total_cores);
}

void test_empty_dir() {
    const fs::path root = fs::temp_directory_path() / "ma_jobs_topo_empty";
    fs::remove_all(root);
    fs::create_directories(root);
    const CpuTopology t = read_topology(root.string());
    CHECK(t.from_fallback && t.big_cores == t.total_cores && t.total_cores >= 1);
}

void test_cluster_boundary() {
    // 950 is within 10% of 1024 (9500 >= 9216): same cluster.
    CpuTopology t = read_topology(make_tree({{1024, -1}, {950, -1}}, "edge_in").string());
    CHECK(t.total_cores == 2 && t.big_cores == 2);
    // 900 is not (9000 < 9216): second cluster.
    t = read_topology(make_tree({{1024, -1}, {900, -1}}, "edge_out").string());
    CHECK(t.total_cores == 2 && t.big_cores == 1);
}

void test_garbage_capacity() {
    // Unparseable cpu_capacity is ignored (core falls to the slowest cluster).
    const fs::path root = make_tree({{1024, -1}, {768, -1}}, "garbage");
    std::ofstream(root / "cpu0" / "cpu_capacity") << "banana\n";
    const CpuTopology t = read_topology(root.string());
    CHECK(t.total_cores == 2 && t.big_cores == 1);
}

void test_max_khz_uses_fastest_cluster() {
    // J3: big cores expose capacity only (little cores expose freq too):
    // max_khz must not report the slower cluster's freq as the device max.
    // Pre-fix this reads 1800000 (the little max).
    const std::vector<Spec> cores = {{1024, -1}, {1024, -1}, {1024, -1}, {1024, -1},
                                    {512, 1800000},  {512, 1800000},  {512, 1800000},  {512, 1800000}};
    const CpuTopology t = read_topology(make_tree(cores, "fastcap").string());
    CHECK(t.total_cores == 8);
    CHECK(t.big_cores == 4);
    CHECK(t.max_khz == 0); // fastest cluster exposes no freq: unknown, not the little max
}

}  // namespace

int main() {
    test_snapdragon_4_3_1();
    test_4_4();
    test_single_cluster();
    test_freq_only();
    test_missing_files();
    test_empty_dir();
    test_cluster_boundary();
    test_garbage_capacity();
    test_max_khz_uses_fastest_cluster();
    return ma::test::finish("test_topology");
}
