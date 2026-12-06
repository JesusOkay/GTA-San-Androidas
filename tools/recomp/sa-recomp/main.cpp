#include "compile.hpp"
#include "lift.hpp"

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif
#include <spawn.h>
#include <sys/wait.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

extern char** environ;

namespace {

namespace fs = std::filesystem;

const char* g_argv0 = nullptr;

struct Args {
    std::string command;
    std::map<std::string, std::string> options;
    std::vector<std::string> positional;

    std::optional<std::string> get(const std::string& key) const {
        auto it = options.find(key);
        return it == options.end() ? std::nullopt : std::optional(it->second);
    }
};

Args parse_args(int argc, char** argv) {
    Args args;
    if (argc > 1) {
        args.command = argv[1];
    }
    for (int i = 2; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a.starts_with("--")) {
            auto eq = a.find('=');
            if (eq != std::string_view::npos) {
                args.options[std::string(a.substr(2, eq - 2))] = std::string(a.substr(eq + 1));
            } else if (i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--")) {
                args.options[std::string(a.substr(2))] = argv[++i];
            } else {
                args.options[std::string(a.substr(2))] = "";
            }
        } else {
            args.positional.emplace_back(a);
        }
    }
    return args;
}

size_t to_size(const std::optional<std::string>& s, size_t fallback) {
    if (!s) {
        return fallback;
    }
    size_t v = fallback;
    std::from_chars(s->data(), s->data() + s->size(), v);
    return v;
}

std::vector<uint32_t> parse_addresses(const std::optional<std::string>& s) {
    std::vector<uint32_t> out;
    if (!s) {
        return out;
    }
    std::string_view rest = *s;
    while (!rest.empty()) {
        auto comma = rest.find(',');
        auto item = rest.substr(0, comma);
        if (item.starts_with("0x")) {
            item.remove_prefix(2);
        }
        uint32_t v = 0;
        std::from_chars(item.data(), item.data() + item.size(), v, 16);
        out.push_back(v);
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
    }
    return out;
}

struct TargetOpts {
    ma::recomp::Target target = ma::recomp::Target::MacOS;
    std::string sysroot;
    unsigned api = ma::recomp::kAndroidApiDefault;
    std::string clang;
    std::vector<std::string> extra_objects;
    std::string host_lib;
};

std::expected<TargetOpts, std::string> parse_target_opts(const Args& args) {
    TargetOpts opts;
    auto parsed = ma::recomp::parse_target(args.get("target").value_or("macos"));
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    opts.target = *parsed;
    opts.sysroot = args.get("android-sysroot").value_or("");
    if (opts.sysroot.empty()) {
        if (const char* env = std::getenv("ANDROID_NDK_SYSROOT")) {
            opts.sysroot = env;
        }
    }
    opts.api = ma::recomp::kAndroidApiDefault;
    if (auto api = args.get("android-api")) {
        unsigned v = 0;
        auto [ptr, ec] = std::from_chars(api->data(), api->data() + api->size(), v);
        if (ec != std::errc{} || ptr != api->data() + api->size() || v == 0) {
            return std::unexpected(std::format("invalid --android-api \"{}\"", *api));
        }
        opts.api = v;
    }
    opts.clang = args.get("android-clang").value_or("");
    if (opts.clang.empty()) {
        if (const char* env = std::getenv("ANDROID_CLANG")) {
            opts.clang = env;
        }
    }
    opts.host_lib = args.get("host-lib").value_or("");
    if (auto extra = args.get("extra-obj")) {
        std::string_view rest = *extra;
        while (!rest.empty()) {
            auto comma = rest.find(',');
            opts.extra_objects.emplace_back(rest.substr(0, comma));
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        }
    }
    if (opts.target == ma::recomp::Target::AndroidAarch64 && opts.api < ma::recomp::kAndroidApiDefault) {
        return std::unexpected(std::format("android API level {} is below the minimum {} for AArch64", opts.api,
                                           ma::recomp::kAndroidApiDefault));
    }
    return opts;
}

std::string android_triple_with_api(const TargetOpts& opts) {
    return std::format("{}{}", ma::recomp::kAndroidTriple, opts.api);
}

fs::path self_path() {
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    _NSGetExecutablePath(buf.data(), &size);
    return fs::canonical(buf.c_str());
#else
    std::string link(4096, '\0');
    ssize_t n = readlink("/proc/self/exe", link.data(), link.size());
    if (n > 0) {
        link.resize(static_cast<size_t>(n));
        std::error_code ec;
        auto canonical = fs::canonical(link, ec);
        if (!ec) {
            return canonical;
        }
        return fs::path(link);
    }
    if (g_argv0 != nullptr) {
        std::error_code ec;
        auto canonical = fs::canonical(g_argv0, ec);
        if (!ec) {
            return canonical;
        }
    }
    return fs::current_path();
#endif
}

pid_t spawn(const std::vector<std::string>& argv) {
    std::vector<char*> raw;
    for (const auto& a : argv) {
        raw.push_back(const_cast<char*>(a.c_str()));
    }
    raw.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawn(&pid, raw[0], nullptr, nullptr, raw.data(), environ) != 0) {
        return -1;
    }
    return pid;
}

int wait_for(pid_t pid) {
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

int run(const std::vector<std::string>& argv) {
    pid_t pid = spawn(argv);
    return pid < 0 ? 127 : wait_for(pid);
}

bool g_json = false;

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += std::format("\\u{:04x}", static_cast<unsigned>(c));
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

void emit(const std::string& line) {
    if (g_json) {
        std::fputs(line.c_str(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    }
}

void emit_stage(std::string_view stage) { emit(std::format("{{\"event\":\"stage\",\"stage\":{}}}", json_string(stage))); }

void emit_progress(std::string_view stage, size_t done, size_t total) {
    emit(std::format("{{\"event\":\"progress\",\"stage\":{},\"done\":{},\"total\":{}}}", json_string(stage), done,
                     total));
}

void emit_error(std::string_view message, std::string_view fix = {}) {
    emit(std::format("{{\"event\":\"error\",\"message\":{},\"fix\":{}}}", json_string(message), json_string(fix)));
}

fs::path beside_self(const fs::path& relative) { return self_path().parent_path() / relative; }

std::vector<fs::path> semantics_dirs(const std::optional<std::string>& given) {
    if (given) {
        return {fs::path(*given)};
    }
    fs::path bundled = beside_self("../Resources/remill/semantics");
    if (fs::exists(bundled / "x86.bc")) {
        return {bundled};
    }
    return {};
}

std::optional<fs::path> find_linker(const std::optional<std::string>& given) {
    if (given) {
        return fs::path(*given);
    }
    if (fs::path bundled = beside_self("ld64.lld"); fs::exists(bundled)) {
        return bundled;
    }
    return std::nullopt;
}

int compile_parallel(const std::vector<fs::path>& inputs, const fs::path& runtime, size_t jobs, int opt,
                     const TargetOpts& target, size_t interpret_over = 0) {
    auto self = self_path().string();
    std::deque<fs::path> queue(inputs.begin(), inputs.end());
    std::map<pid_t, fs::path> running;
    size_t done = 0;
    int failures = 0;
    auto started = std::chrono::steady_clock::now();
    while (!queue.empty() || !running.empty()) {
        while (!queue.empty() && running.size() < jobs) {
            auto input = queue.front();
            queue.pop_front();
            auto output = fs::path(input).replace_extension(".o");
            std::vector<std::string> argv = {self,
                                             "compile",
                                             "--target",
                                             ma::recomp::target_info(target.target).name,
                                             "--android-api",
                                             std::to_string(target.api),
                                             "--runtime",
                                             runtime.string(),
                                             "--opt",
                                             std::to_string(opt),
                                             "--out",
                                             output.string()};
            if (auto tso = input.parent_path() / "tso.txt"; fs::exists(tso)) {
                argv.insert(argv.end(), {"--tso-file", tso.string()});
            }
            if (interpret_over != 0) {
                argv.insert(argv.end(), {"--interpret-over", std::to_string(interpret_over)});
            }
            argv.push_back(input.string());
            pid_t pid = spawn(argv);
            if (pid < 0) {
                std::println(stderr, "sa-recomp: cannot spawn compiler for {}", input.string());
                ++failures;
                continue;
            }
            running[pid] = input;
        }
        int status = 0;
        pid_t pid = wait(&status);
        if (pid < 0) {
            break;
        }
        auto it = running.find(pid);
        if (it == running.end()) {
            continue;
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            std::println(stderr, "\nsa-recomp: compiling {} failed", it->second.string());
            ++failures;
        }
        running.erase(it);
        ++done;
        auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        std::fprintf(stderr, "\rsa-recomp: compiled %zu/%zu modules (%.0fs)", done, inputs.size(), secs);
        emit_progress("compile", done, inputs.size());
    }
    std::fprintf(stderr, "\n");
    return failures;
}

int link_android(const fs::path& dir, const fs::path& output, const TargetOpts& target) {
    if (target.sysroot.empty()) {
        std::println(stderr, "sa-recomp: android-aarch64 linking needs --android-sysroot or ANDROID_NDK_SYSROOT");
        return 64;
    }
    std::vector<std::string> objects;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() == ".o") {
            objects.push_back(entry.path().string());
        }
    }
    std::ranges::sort(objects);
    objects.insert(objects.end(), target.extra_objects.begin(), target.extra_objects.end());
    if (objects.empty()) {
        std::println(stderr, "sa-recomp: no objects to link in {}", dir.string());
        return 1;
    }
    // Clang driver + LLD: --target selects the AArch64 Android triple, and
    // --sysroot points at the NDK sysroot so no host headers leak in.
    // Undefined symbols (guest imports such as ma_fixture_host_import and the
    // host-provided __remill_* hooks) stay undefined in the .so and resolve
    // from the host process at dlopen time.
    std::string driver = target.clang.empty() ? "clang" : target.clang;
    if (driver == "clang") {
        if (const char* ndk = std::getenv("ANDROID_NDK_ROOT")) {
            fs::path guess = fs::path(ndk) / "toolchains" / "llvm" / "prebuilt";
            std::error_code ec;
            for (const auto& host : fs::directory_iterator(guess, ec)) {
                fs::path candidate = host.path() / "bin" / "clang";
                if (fs::exists(candidate)) {
                    driver = candidate.string();
                    break;
                }
            }
        }
    }
    // Extra objects (host glue) may be C++. Link through the C++ driver with a
    // static libc++ so the .so carries its own C++ runtime: the C driver left
    // __cxa_guard_acquire undefined with no DT_NEEDED provider, which the real
    // bionic linker rejects at dlopen (static qemu runs could not see it).
    if (fs::path p(driver); p.filename() == "clang") {
        driver = (p.parent_path() / "clang++").string();
    }
    std::vector<std::string> argv = {driver,
                                     "--target=" + android_triple_with_api(target),
                                     "-fuse-ld=lld",
                                     "-shared",
                                     "-static-libstdc++",
                                     "-o",
                                     output.string(),
                                     "-Wl,-soname," + output.filename().string()};
    argv.insert(argv.end(), {"--sysroot", target.sysroot});
    argv.insert(argv.end(), objects.begin(), objects.end());
    // --host-lib libma_host.so: bionic resolves a dlopen'ed library only
    // against the global group and its own DT_NEEDED, never against the
    // library that called dlopen. Linking the host records DT_NEEDED so the
    // game's imports (ma_guest_base, __remill_*) bind to it at load time, and
    // --no-undefined turns any symbol the host does not export into a link
    // error here instead of a dlopen failure on the device.
    if (!target.host_lib.empty()) {
        argv.push_back(target.host_lib);
        argv.push_back("-Wl,--no-undefined");
    }
    return run(argv);
}

int link_dylib(const fs::path& dir, const fs::path& output, const std::optional<fs::path>& linker,
               const TargetOpts& target) {
    if (target.target == ma::recomp::Target::AndroidAarch64) {
        return link_android(dir, output, target);
    }
    std::vector<std::string> objects;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.path().extension() == ".o") {
            objects.push_back(entry.path().string());
        }
    }
    std::ranges::sort(objects);
    objects.insert(objects.end(), target.extra_objects.begin(), target.extra_objects.end());
    if (objects.empty()) {
        std::println(stderr, "sa-recomp: no objects to link in {}", dir.string());
        return 1;
    }
    std::vector<std::string> argv;
    if (linker) {
        fs::path stub = output.parent_path() / "libSystem.tbd";
        std::ofstream(stub) << "--- !tapi-tbd\ntbd-version: 4\ntargets: [ arm64-macos ]\n"
                               "install-name: '/usr/lib/libSystem.B.dylib'\ncurrent-version: 1351\n...\n";
        argv = {linker->string(), "-arch", "arm64", "-platform_version", "macos", "26.0", "26.0", "-dylib", "-o",
                output.string(), "-install_name", "@rpath/" + output.filename().string(), "-undefined",
                "dynamic_lookup", stub.string()};
    } else {
        argv = {"/usr/bin/xcrun", "clang", "-arch", "arm64", "-mmacosx-version-min=26.0", "-dynamiclib", "-o",
                output.string(), "-install_name", "@rpath/" + output.filename().string(),
                "-Wl,-undefined,dynamic_lookup", "-Wl,-no_warn_duplicate_libraries"};
    }
    argv.insert(argv.end(), objects.begin(), objects.end());
    return run(argv);
}

void usage() {
    std::println(stderr,
                 "usage:\n"
                 "  sa-recomp build   --exe <gta_sa.exe> --analysis <dir> --runtime <guest_intrinsics.bc> --out <dir>\n"
                 "                    [--jobs N] [--shard-size N] [--limit N] [--only 0xADDR,...] [--opt N] [--manifest <dir>]\n"
                 "                    [--semantics <dir>] [--linker <ld64.lld>] [--target macos|android-aarch64]\n"
                 "                    [--android-sysroot <ndk-sysroot>] [--android-api N] [--android-clang <clang>]\n"
                 "                    [--extra-obj <a.o>[,<b.o>...]] [--host-lib <libma_host.so>] [--json]\n"
                 "  sa-recomp lift    --exe <gta_sa.exe> --analysis <dir> --out <dir> [--shard-size N] [--limit N]\n"
                 "                    [--only 0xADDR,...] [--manifest <dir>] [--fixture-exe]\n"
                 "  sa-recomp compile --runtime <bc> --out <file.o> [--opt N] [--emit-ir] [--tso-file <tso.txt>] [--interpret-over N]\n"
                 "                    [--target macos|android-aarch64] <module.bc>\n"
                 "  sa-recomp link    --out <dir> [--linker <ld64.lld>] [--target macos|android-aarch64]\n"
                 "                    [--android-sysroot <ndk-sysroot>] [--android-api N] [--android-clang <clang>]\n"
                 "                    [--extra-obj <a.o>[,<b.o>...]] [--host-lib <libma_host.so>]\n"
                 "  --json prints one JSON event per line on stdout: stage, progress {{done,total}}, error {{message,fix}}, result");
}

int cmd_lift(const Args& args, ma::recomp::LiftResult* out) {
    auto exe = args.get("exe");
    auto analysis = args.get("analysis");
    auto dir = args.get("out");
    if (!exe || !analysis || !dir) {
        usage();
        return 64;
    }
    ma::recomp::LiftOptions options;
    options.exe = *exe;
    options.analysis_dir = *analysis;
    options.out_dir = fs::path(*dir) / "shards";
    options.traces_per_shard = to_size(args.get("shard-size"), 400);
    options.limit = to_size(args.get("limit"), 0);
    options.only = parse_addresses(args.get("only"));
    options.allow_fixture_exe = args.options.contains("fixture-exe");
    if (auto manifest = args.get("manifest")) {
        options.manifest_dir = *manifest;
    }
    options.semantics_dirs = semantics_dirs(args.get("semantics"));
    for (const auto& dir : options.semantics_dirs) {
        if (!fs::exists(dir / "x86.bc")) {
            auto message = std::format("no x86.bc in {}", dir.string());
            std::println(stderr, "sa-recomp: {}", message);
            emit_error(message, "Reinstall MacAndreas; its Resources/remill/semantics folder is incomplete.");
            return 1;
        }
    }
    size_t last_percent = 101;
    options.progress = [&](size_t done, size_t total) {
        size_t percent = total == 0 ? 100 : done * 100 / total;
        if (percent != last_percent) {
            last_percent = percent;
            emit_progress("lift", done, total);
        }
    };
    if (fs::exists(options.out_dir)) {
        fs::remove_all(options.out_dir);
    }
    emit_stage("lift");
    auto result = ma::recomp::lift_program(options);
    if (!result) {
        std::println(stderr, "sa-recomp: {}", result.error());
        emit_error(result.error());
        return 1;
    }
    std::println(stderr, "sa-recomp: {} roots, {} traces lifted, {} unresolved trace stubs, {} shards", result->roots,
                 result->traces, result->stubs, result->shards.size());
    if (!result->unresolved_jumps.empty()) {
        auto path = fs::path(*dir) / "unresolved_jumps.txt";
        std::ofstream list(path);
        for (uint32_t site : result->unresolved_jumps) {
            list << std::format("0x{:08x}\n", site);
        }
        std::println(stderr, "sa-recomp: {} computed jumps still unresolved, listed in {}", result->unresolved_jumps.size(),
                     path.string());
    }
    if (out) {
        *out = *result;
    }
    return 0;
}

int cmd_compile(const Args& args) {
    auto output = args.get("out");
    if (!output || args.positional.size() != 1) {
        usage();
        return 64;
    }
    ma::recomp::CompileOptions options;
    options.input = args.positional[0];
    options.output = *output;
    options.runtime_bc = args.get("runtime").value_or("");
    auto parsed_target = parse_target_opts(args);
    if (!parsed_target) {
        std::println(stderr, "sa-recomp: {}", parsed_target.error());
        return 64;
    }
    options.target = parsed_target->target;
    options.android_api = parsed_target->api;
    options.opt_level = static_cast<int>(to_size(args.get("opt"), 2));
    options.emit_ir = args.options.contains("emit-ir");
    options.interpret_over = to_size(args.get("interpret-over"), 0);
    if (auto tso = args.get("tso-file")) {
        std::ifstream list(*tso);
        std::string line;
        std::string joined;
        while (std::getline(list, line)) {
            if (!line.empty()) {
                joined += (joined.empty() ? "" : ",") + line;
            }
        }
        options.tso = parse_addresses(joined);
    }
    auto result = ma::recomp::compile_module(options);
    if (!result) {
        std::println(stderr, "sa-recomp: {}", result.error());
        return 1;
    }
    return 0;
}

int cmd_link(const Args& args) {
    auto dir = args.get("out");
    if (!dir) {
        usage();
        return 64;
    }
    auto target = parse_target_opts(args);
    if (!target) {
        std::println(stderr, "sa-recomp: {}", target.error());
        return 64;
    }
    const ma::recomp::TargetInfo& info = ma::recomp::target_info(target->target);
    auto output = fs::path(*dir) / info.lib_name;
    emit_stage("link");
    auto linker = target->target == ma::recomp::Target::MacOS ? find_linker(args.get("linker")) : std::nullopt;
    int rc = link_dylib(fs::path(*dir) / "shards", output, linker, *target);
    if (rc == 0) {
        std::println(stderr, "sa-recomp: wrote {}", output.string());
        emit(std::format("{{\"event\":\"result\",\"dylib\":{}}}", json_string(output.string())));
    } else if (target->target == ma::recomp::Target::MacOS) {
        emit_error(std::format("linking failed ({} exited with {})", linker ? linker->filename().string() : "xcrun clang", rc),
                   linker ? "" : "Install the Xcode Command Line Tools, or use a MacAndreas build that bundles ld64.lld.");
    } else {
        emit_error(std::format("linking failed ({} exited with {})", target->clang.empty() ? "clang" : target->clang, rc),
                   "Set --android-clang or ANDROID_NDK_ROOT to an NDK clang, and --android-sysroot to its sysroot.");
    }
    return rc;
}

int cmd_recompile(const Args& args) {
    auto runtime = args.get("runtime");
    auto dir = args.get("out");
    if (!runtime || !dir) {
        usage();
        return 64;
    }
    auto target = parse_target_opts(args);
    if (!target) {
        std::println(stderr, "sa-recomp: {}", target.error());
        return 64;
    }
    std::vector<fs::path> inputs;
    for (const auto& entry : fs::directory_iterator(fs::path(*dir) / "shards")) {
        if (entry.path().extension() == ".bc") {
            inputs.push_back(entry.path());
        }
    }
    std::ranges::sort(inputs);
    size_t jobs = to_size(args.get("jobs"), std::max(1u, std::thread::hardware_concurrency()));
    int opt = static_cast<int>(to_size(args.get("opt"), 2));
    if (int failures = compile_parallel(inputs, *runtime, jobs, opt, *target, to_size(args.get("interpret-over"), 0));
        failures != 0) {
        std::println(stderr, "sa-recomp: {} module(s) failed to compile", failures);
        return 1;
    }
    return cmd_link(args);
}

int cmd_build(const Args& args) {
    auto runtime = args.get("runtime");
    if (!runtime) {
        usage();
        return 64;
    }
    auto target = parse_target_opts(args);
    if (!target) {
        std::println(stderr, "sa-recomp: {}", target.error());
        return 64;
    }
    ma::recomp::LiftResult lifted;
    if (int rc = cmd_lift(args, &lifted); rc != 0) {
        return rc;
    }
    std::vector<fs::path> inputs = lifted.shards;
    inputs.push_back(lifted.functable);
    size_t jobs = to_size(args.get("jobs"), std::max(1u, std::thread::hardware_concurrency()));
    int opt = static_cast<int>(to_size(args.get("opt"), 2));
    emit_stage("compile");
    if (int failures = compile_parallel(inputs, *runtime, jobs, opt, *target, to_size(args.get("interpret-over"), 0));
        failures != 0) {
        std::println(stderr, "sa-recomp: {} module(s) failed to compile", failures);
        emit_error(std::format("{} module(s) failed to compile", failures));
        return 1;
    }
    return cmd_link(args);
}

}

int main(int argc, char** argv) {
    g_argv0 = argc > 0 ? argv[0] : nullptr;
    Args args = parse_args(argc, argv);
    g_json = args.options.contains("json");
    if (args.command == "build") {
        return cmd_build(args);
    }
    if (args.command == "lift") {
        return cmd_lift(args, nullptr);
    }
    if (args.command == "compile") {
        return cmd_compile(args);
    }
    if (args.command == "link") {
        return cmd_link(args);
    }
    if (args.command == "recompile") {
        return cmd_recompile(args);
    }
    usage();
    return 64;
}
