// Custom Vulkan driver package manager (task DRV). See driver_manager.hpp.
#include "gfx/vk/driver_manager.hpp"

#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ma::gfx::vkdriver {

namespace fs = std::filesystem;

namespace {

// --- tiny flat-JSON field extractor (meta.json is a flat object) ---
bool extract_string(const std::string& json, const std::string& key, std::string& out) {
    const std::string qk = "\"" + key + "\"";
    size_t p = json.find(qk);
    if (p == std::string::npos) {
        return false;
    }
    p = json.find(':', p + qk.size());
    if (p == std::string::npos) {
        return false;
    }
    ++p;
    while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) {
        ++p;
    }
    if (p >= json.size() || json[p] != '"') {
        return false;
    }
    ++p;
    std::string v;
    while (p < json.size() && json[p] != '"') {
        if (json[p] == '\\' && p + 1 < json.size()) {
            const char e = json[p + 1];
            switch (e) {
                case '"': v += '"'; break;
                case '\\': v += '\\'; break;
                case 'n': v += '\n'; break;
                case 't': v += '\t'; break;
                case 'r': v += '\r'; break;
                default: v += e; break;
            }
            p += 2;
        } else {
            v += json[p++];
        }
        if (v.size() > kMaxMetaJsonBytes) {
            return false;
        }
    }
    if (p >= json.size()) {
        return false;
    }
    out = v;
    return true;
}

bool extract_int(const std::string& json, const std::string& key, int& out) {
    const std::string qk = "\"" + key + "\"";
    size_t p = json.find(qk);
    if (p == std::string::npos) {
        return false;
    }
    p = json.find(':', p + qk.size());
    if (p == std::string::npos) {
        return false;
    }
    ++p;
    while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) {
        ++p;
    }
    // Accept bare numbers and quoted numbers ("30").
    bool quoted = false;
    if (p < json.size() && json[p] == '"') {
        quoted = true;
        ++p;
    }
    size_t start = p;
    bool neg = false;
    if (p < json.size() && (json[p] == '-' || json[p] == '+')) {
        neg = json[p] == '-';
        ++p;
    }
    long val = 0;
    bool any = false;
    while (p < json.size() && std::isdigit(static_cast<unsigned char>(json[p]))) {
        any = true;
        val = val * 10 + (json[p] - '0');
        if (val > 1000000) {
            return false;
        }
        ++p;
    }
    if (!any) {
        return false;
    }
    if (quoted) {
        if (p >= json.size() || json[p] != '"') {
            return false;
        }
    }
    out = neg ? static_cast<int>(-val) : static_cast<int>(val);
    (void)start;
    return true;
}

bool valid_version(const std::string& v) {
    // Numeric version, dots optional: "1", "26.3.0", "512.530.0" (real
    // packages such as K11MCH1's Turnip ship packageVersion "1").
    if (v.empty() || v.size() > 64) {
        return false;
    }
    int dots = 0;
    bool need_digit = true;
    for (char c : v) {
        if (c >= '0' && c <= '9') {
            need_digit = false;
        } else if (c == '.' && !need_digit) {
            ++dots;
            need_digit = true;
        } else {
            return false;
        }
    }
    return !need_digit && dots >= 0;
}

std::string read_file(const std::string& path, uint64_t max_bytes, bool& too_big) {
    too_big = false;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return {};
    }
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    if (n < 0) {
        return {};
    }
    if (static_cast<uint64_t>(n) > max_bytes) {
        too_big = true;
        return {};
    }
    f.seekg(0);
    std::string s(static_cast<size_t>(n), '\0');
    f.read(s.data(), static_cast<std::streamsize>(n));
    return s;
}

uint64_t dir_size(const std::string& dir) {
    uint64_t total = 0;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(dir, ec)) {
        if (ec) {
            return total;
        }
        if (e.is_regular_file(ec)) {
            total += e.file_size(ec);
        }
    }
    return total;
}

}  // namespace

ParseResult parse_meta_json(const std::string& text, const std::string& id_hint) {
    ParseResult r;
    if (text.empty() || text.size() > kMaxMetaJsonBytes) {
        r.error = "meta.json empty or larger than 64 KiB";
        return r;
    }
    DriverMeta m;
    m.id = sanitize_package_id(id_hint);
    std::string name, desc, author, pkgver, vendor, drvver, lib;
    int min_api = 0;
    int schema = 1;
    (void)schema;
    if (!extract_string(text, "name", name) || name.empty() || name.size() > 128) {
        r.error = "meta.json: missing/invalid \"name\"";
        return r;
    }
    if (!extract_string(text, "description", desc) || desc.size() > 1024) {
        r.error = "meta.json: missing/invalid \"description\"";
        return r;
    }
    if (!extract_string(text, "author", author) || author.empty() || author.size() > 128) {
        r.error = "meta.json: missing/invalid \"author\"";
        return r;
    }
    if (!extract_string(text, "packageVersion", pkgver) || !valid_version(pkgver)) {
        r.error = "meta.json: missing/invalid \"packageVersion\" (want a number such as 1 or 26.3.0)";
        return r;
    }
    if (!extract_string(text, "vendor", vendor) || (vendor != "Qualcomm" && vendor != "Mesa")) {
        r.error = "meta.json: \"vendor\" must be \"Qualcomm\" or \"Mesa\"";
        return r;
    }
    // driverVersion is free text in real packages ("Vulkan 1.4.335", "v840"):
    // only require a short, printable, non-empty string.
    auto printable = [](const std::string& v) {
        return !v.empty() && v.size() <= 64 &&
               std::all_of(v.begin(), v.end(), [](char c) { return c >= 0x20 && c < 0x7f; });
    };
    if (!extract_string(text, "driverVersion", drvver) || !printable(drvver)) {
        r.error = "meta.json: missing/invalid \"driverVersion\"";
        return r;
    }
    if (!extract_string(text, "libraryName", lib) || lib.empty() || lib.size() > 128) {
        r.error = "meta.json: missing/invalid \"libraryName\"";
        return r;
    }
    // libraryName must be a bare .so file name (zip-slip style check).
    if (!zip_entry_safe(lib) || lib.find('/') != std::string::npos ||
        lib.size() < 4 || lib.compare(lib.size() - 3, 3, ".so") != 0) {
        r.error = "meta.json: \"libraryName\" must be a bare <name>.so file";
        return r;
    }
    if (!extract_int(text, "minApi", min_api) || min_api < kMinSupportedApi || min_api > 35) {
        r.error = "meta.json: \"minApi\" must be an integer 21..35";
        return r;
    }
    // Optional: schemaVersion defaults to 1, must be 1 when present.
    int s = 1;
    if (extract_int(text, "schemaVersion", s) && s != 1) {
        r.error = "meta.json: unsupported \"schemaVersion\" (want 1)";
        return r;
    }
    m.name = name;
    m.description = desc;
    m.author = author;
    m.packageVersion = pkgver;
    m.vendor = vendor;
    m.driverVersion = drvver;
    m.libraryName = lib;
    m.minApi = min_api;
    m.schemaVersion = 1;
    r.ok = true;
    r.meta = m;
    return r;
}

bool zip_entry_safe(const std::string& name) {
    if (name.empty() || name.size() > 256) {
        return false;
    }
    if (name[0] == '/' || name[0] == '\\') {
        return false;
    }
    if (name.size() >= 2 && name[1] == ':' && std::isalpha(static_cast<unsigned char>(name[0]))) {
        return false;  // drive letter
    }
    if (name.find('\\') != std::string::npos) {
        return false;
    }
    if (name.find('\0') != std::string::npos) {
        return false;
    }
    // Reject ".." path components and empty components (except trailing '/').
    size_t i = 0;
    while (i < name.size()) {
        size_t j = name.find('/', i);
        const bool last = j == std::string::npos;
        const std::string part = name.substr(i, last ? std::string::npos : j - i);
        if (!last && part.empty()) {
            return false;  // "//"
        }
        if (part == "..") {
            return false;
        }
        if (part == "." || part.empty()) {
            return false;
        }
        if (part.size() > 128) {
            return false;
        }
        if (last) {
            break;
        }
        i = j + 1;
    }
    return true;
}

std::string sanitize_package_id(const std::string& raw) {
    if (raw.empty() || raw.size() > 64) {
        return {};
    }
    for (char c : raw) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) {
            return {};
        }
    }
    if (raw == "." || raw == "..") {
        return {};
    }
    return raw;
}

bool is_aarch64_elf(const std::string& path, std::string& reason, std::string* soname_out, uint64_t max_bytes) {
    if (soname_out) {
        soname_out->clear();
    }
    std::error_code ec;
    const uint64_t sz = fs::file_size(path, ec);
    if (ec) {
        reason = "driver library missing: " + path;
        return false;
    }
    if (sz < 64 || sz > max_bytes) {
        reason = "driver library size out of range (64 B .. 120 MB)";
        return false;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        reason = "cannot open driver library";
        return false;
    }
    unsigned char e[64] = {};
    f.read(reinterpret_cast<char*>(e), 64);
    if (f.gcount() < 64 || e[0] != 0x7f || e[1] != 'E' || e[2] != 'L' || e[3] != 'F') {
        reason = "not an ELF file";
        return false;
    }
    if (e[4] != 2) {  // ELFCLASS64
        reason = "ELF is not 64-bit";
        return false;
    }
    if (e[5] != 1) {  // ELFDATA2LSB
        reason = "ELF is not little-endian";
        return false;
    }
    const uint16_t machine = static_cast<uint16_t>(e[18] | (e[19] << 8));
    if (machine != 183) {  // EM_AARCH64
        reason = "ELF machine is not AArch64";
        return false;
    }
    // Best-effort DT_SONAME check: walk program headers to find PT_DYNAMIC,
    // then DT_SONAME -> string table offset. Fail-open when the layout is
    // unexpected (existence + arch already enforced above).
    f.seekg(0);
    std::vector<unsigned char> buf(static_cast<size_t>(sz) > (4u << 20) ? (4u << 20) : static_cast<size_t>(sz));
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const size_t got = static_cast<size_t>(f.gcount());
    if (got >= 64 && soname_out) {
        const auto u16 = [&](size_t o) -> uint16_t {
            return static_cast<uint16_t>(buf[o] | (buf[o + 1] << 8));
        };
        const auto u64 = [&](size_t o) -> uint64_t {
            uint64_t v = 0;
            for (int i = 7; i >= 0; --i) {
                v = (v << 8) | buf[o + static_cast<size_t>(i)];
            }
            return v;
        };
        const uint64_t phoff = u64(32);
        const uint16_t phentsize = u16(54);
        const uint16_t phnum = u16(56);
        if (phentsize >= 56 && phnum > 0 && phnum < 64 && phoff < got) {
            for (uint16_t i = 0; i < phnum; ++i) {
                const uint64_t po = phoff + static_cast<uint64_t>(i) * phentsize;
                if (po + 56 > got) {
                    break;
                }
                const uint32_t ptype =
                    static_cast<uint32_t>(buf[po] | (buf[po + 1] << 8) | (buf[po + 2] << 16) | (buf[po + 3] << 24));
                if (ptype != 2) {  // PT_DYNAMIC
                    continue;
                }
                const uint64_t dyn_off = u64(po + 8);
                const uint64_t dyn_sz = u64(po + 32);
                if (dyn_off >= got || dyn_sz > (1u << 20) || dyn_off + dyn_sz > got) {
                    break;
                }
                uint64_t strtab = 0, strsz = 0;
                int64_t soname_idx = -1;
                for (uint64_t o = dyn_off; o + 16 <= dyn_off + dyn_sz && o + 16 <= got; o += 16) {
                    const int64_t tag = static_cast<int64_t>(u64(o));
                    const uint64_t val = u64(o + 8);
                    if (tag == 0) {
                        break;  // DT_NULL
                    } else if (tag == 14) {
                        soname_idx = static_cast<int64_t>(val);  // DT_SONAME
                    } else if (tag == 5) {
                        strtab = val;  // DT_STRTAB (virtual addr; approximate as file offset fails-open)
                    } else if (tag == 10) {
                        strsz = val;  // DT_STRSZ
                    }
                }
                // Only report SONAME when it can be read as a file offset;
                // virtual-address tables usually don't map 1:1, so fail open.
                if (soname_idx >= 0 && strtab != 0 && strtab < got && strsz > 0 &&
                    strtab + static_cast<uint64_t>(soname_idx) < got) {
                    const char* s =
                        reinterpret_cast<const char*>(buf.data() + static_cast<size_t>(strtab + soname_idx));
                    const size_t maxlen = static_cast<size_t>(got - static_cast<size_t>(strtab + soname_idx));
                    const size_t len = strnlen(s, maxlen > 256 ? 256 : maxlen);
                    if (len > 0 && len < 128 && s[len] == '\0') {
                        *soname_out = std::string(s, len);
                    }
                }
                break;
            }
        }
    }
    reason.clear();
    return true;
}

ValidateResult validate_package_dir(const std::string& dir, int device_api) {
    ValidateResult r;
    const std::string id = sanitize_package_id(fs::path(dir).filename().string());
    if (id.empty()) {
        r.error = "bad package id: " + dir;
        return r;
    }
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        r.error = "package dir missing: " + dir;
        return r;
    }
    if (dir_size(dir) > kMaxPackageBytes) {
        r.error = "package larger than 300 MB";
        return r;
    }
    bool too_big = false;
    const std::string meta_text = read_file(dir + "/meta.json", kMaxMetaJsonBytes, too_big);
    if (too_big) {
        r.error = "meta.json larger than 64 KiB";
        return r;
    }
    if (meta_text.empty()) {
        r.error = "meta.json missing or unreadable";
        return r;
    }
    const ParseResult pr = parse_meta_json(meta_text, id);
    if (!pr.ok) {
        r.error = pr.error;
        return r;
    }
    if (pr.meta.minApi > device_api) {
        r.error = "package needs API " + std::to_string(pr.meta.minApi) + " (device " +
                  std::to_string(device_api) + ")";
        return r;
    }
    const std::string lib = dir + "/" + pr.meta.libraryName;
    std::string why;
    std::string soname;
    if (!is_aarch64_elf(lib, why, &soname)) {
        r.error = why + ": " + pr.meta.libraryName;
        return r;
    }
    if (!soname.empty() && soname != pr.meta.libraryName) {
        r.error = "SONAME mismatch: meta.json says " + pr.meta.libraryName + " but ELF says " + soname;
        return r;
    }
    r.ok = true;
    r.meta = pr.meta;
    r.meta.id = id;
    return r;
}

std::vector<DriverMeta> list_packages(const std::string& root, int device_api) {
    std::vector<DriverMeta> out;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        return out;
    }
    for (const auto& e : fs::directory_iterator(root, ec)) {
        if (ec) {
            break;
        }
        if (!e.is_directory(ec)) {
            continue;
        }
        ValidateResult v = validate_package_dir(e.path().string(), device_api);
        if (v.ok) {
            out.push_back(v.meta);
        }
    }
    std::sort(out.begin(), out.end(), [](const DriverMeta& a, const DriverMeta& b) { return a.id < b.id; });
    return out;
}

std::string selected_driver(const std::string& root) {
    bool too_big = false;
    std::string s = read_file(root + "/selected", 128, too_big);
    if (too_big || s.empty()) {
        return "system";
    }
    // Trim whitespace/newlines.
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    s = s.substr(a, b - a);
    if (s.empty() || s == "system") {
        return "system";
    }
    return sanitize_package_id(s).empty() ? "system" : s;
}

bool set_selected_driver(const std::string& root, const std::string& id) {
    std::error_code ec;
    fs::create_directories(root, ec);
    if (id == "system") {
        std::ofstream f(root + "/selected", std::ios::binary | std::ios::trunc);
        if (!f) {
            return false;
        }
        f << "system\n";
        return true;
    }
    if (sanitize_package_id(id).empty()) {
        return false;
    }
    // Only selectable when the package validates (prevents boot loops).
    if (!validate_package_dir(root + "/" + id).ok) {
        return false;
    }
    std::ofstream f(root + "/selected", std::ios::binary | std::ios::trunc);
    if (!f) {
        return false;
    }
    f << id << "\n";
    return true;
}

bool remove_package(const std::string& root, const std::string& id) {
    if (sanitize_package_id(id).empty()) {
        return false;
    }
    // Never delete the selected package out from under the loader.
    if (selected_driver(root) == id) {
        return false;
    }
    std::error_code ec;
    const uintmax_t n = fs::remove_all(root + "/" + id, ec);
    return !ec && n > 0;
}

std::string info_string(const DriverMeta& m) {
    std::ostringstream o;
    o << m.name << " " << m.packageVersion << " (" << m.vendor << " " << m.driverVersion << ", minApi "
      << m.minApi << ", by " << m.author << ")";
    return o.str();
}

static std::string attempt_path(const std::string& root) { return root + "/attempt.json"; }

bool mark_attempt(const std::string& root, const std::string& pkg) {
    if (sanitize_package_id(pkg).empty()) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    std::ofstream f(attempt_path(root), std::ios::binary | std::ios::trunc);
    if (!f) {
        return false;
    }
    // pid: the marker is only evidence of a crash when a DIFFERENT process
    // left it. The Java side (DriverManager.earlyInit) and this native loader
    // both mark the same attempt inside one process before the driver loads.
    f << "{\"pkgId\":\"" << pkg << "\",\"pid\":\"" << static_cast<long>(getpid()) << "\"}\n";
    return true;
}

bool clear_attempt(const std::string& root) {
    std::error_code ec;
    if (!fs::exists(attempt_path(root), ec)) {
        return true;  // idempotent: no marker is the steady state
    }
    return fs::remove(attempt_path(root), ec);
}

bool has_attempt(const std::string& root, std::string* pkg_out) {
    bool too_big = false;
    const std::string s = read_file(attempt_path(root), 512, too_big);
    if (too_big || s.empty()) {
        return false;
    }
    std::string id;
    if (!extract_string(s, "pkgId", id) || sanitize_package_id(id).empty()) {
        return false;
    }
    if (pkg_out) {
        *pkg_out = id;
    }
    return true;
}

CrashCheck check_crash_loop(const std::string& root) {
    CrashCheck c;
    std::string pkg;
    if (!has_attempt(root, &pkg)) {
        return c;  // no marker: normal boot
    }
    {
        bool too_big = false;
        const std::string s = read_file(attempt_path(root), 512, too_big);
        std::string pid;
        if (extract_string(s, "pid", pid) && pid == std::to_string(static_cast<long>(getpid()))) {
            return c;  // written by this very process (Java earlyInit): not a previous crash
        }
    }
    // Quarantine the suspect package so the next boot cannot pick it again.
    std::error_code ec;
    std::string bad = root + "/" + pkg + ".bad";
    if (fs::exists(bad, ec)) {
        for (int i = 2; i < 100; ++i) {
            const std::string alt = bad + "." + std::to_string(i);
            if (!fs::exists(alt, ec)) {
                bad = alt;
                break;
            }
        }
    }
    fs::rename(root + "/" + pkg, bad, ec);
    std::error_code ec2;
    fs::remove(attempt_path(root), ec2);
    // Force the saved selection back to system when it pointed at the bad pkg.
    if (selected_driver(root) == pkg) {
        std::ofstream f(root + "/selected", std::ios::binary | std::ios::trunc);
        if (f) {
            f << "system\n";
        }
    }
    c.fallback = true;
    c.pkg = pkg;
    c.reason = "[VKDRIVER] previous boot with '" + pkg + "' did not clear its marker; quarantined and " +
               "fell back to the system driver";
    return c;
}

}  // namespace ma::gfx::vkdriver
