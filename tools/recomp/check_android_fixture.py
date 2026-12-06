#!/usr/bin/env python3
"""Validate the Android fixture without needing Remill, the NDK or a device.

Checks:
 1. ma_android_fixture.exe is a well-formed PE32 x86 whose entry code and
    import table match the contract in tests/recomp/README-android.md.
 2. analysis/ matches the PE (entry present, sha256 in meta.json).
 3. Contract literals in tests/recomp/fixture_wrapper.cpp,
    tests/recomp/android_fixture_host.cpp and
    tests/recomp/android_fixture_static_run.cpp stay in sync.
 4. With --so <lib>: readelf says AArch64 ELF shared object with the expected
    SONAME and exported guest entry/checker symbols.

Exit 0 iff everything checked passes.
"""

import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
from pathlib import Path

ENTRY_VA = 0x00401000
IAT_VA = 0x00402030
IMPORT_DLL = "ma_fixture.dll"
IMPORT_NAME = "ma_fixture_host_import"
EXPECTED_CODE = bytes([
    0x55, 0x89, 0xE5, 0x6A, 0x07, 0xFF, 0x15, 0x30, 0x20, 0x40, 0x00,
    0x83, 0xC4, 0x04, 0x5D, 0xC3,
])

failures = 0


def check(ok: bool, message: str) -> None:
    global failures
    print(("ok  " if ok else "FAIL") + f" {message}")
    if not ok:
        failures += 1


def parse_pe(path: Path):
    data = path.read_bytes()
    if data[:2] != b"MZ":
        return None, "missing MZ"
    (pe,) = struct.unpack_from("<I", data, 0x3C)
    if data[pe:pe + 4] != b"PE\x00\x00":
        return None, "missing PE signature"
    machine, nsect = struct.unpack_from("<HH", data, pe + 4)
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    entry = struct.unpack_from("<I", data, opt + 16)[0]
    image_base = struct.unpack_from("<I", data, opt + 28)[0]
    ndirs = struct.unpack_from("<I", data, opt + 92)[0]
    imports = struct.unpack_from("<II", data, opt + 96 + 8) if ndirs > 1 else (0, 0)
    sections = []
    table = opt + opt_size
    for i in range(nsect):
        s = table + 40 * i
        name = data[s:s + 8].split(b"\x00")[0].decode()
        vsize, va, raw_size, raw_ptr, chars = struct.unpack_from("<IIII", data, s + 8)[:4] + \
            struct.unpack_from("<I", data, s + 36)
        sections.append({"name": name, "vsize": vsize, "va": va, "raw_size": raw_size,
                         "raw_ptr": raw_ptr, "chars": chars})
    return {"data": data, "machine": machine, "magic": magic, "entry": entry,
            "base": image_base, "imports": imports, "sections": sections}, ""


def rva_to_offset(image, rva: int):
    for s in image["sections"]:
        if s["va"] <= rva < s["va"] + max(s["vsize"], s["raw_size"]):
            delta = rva - s["va"]
            if delta < s["raw_size"]:
                return s["raw_ptr"] + delta
    return None


def cstr(data: bytes, off: int) -> str:
    end = data.index(b"\x00", off)
    return data[off:end].decode()


def check_pe(exe: Path) -> None:
    image, err = parse_pe(exe)
    check(image is not None, f"parse {exe.name} ({err})")
    if image is None:
        return
    check(image["machine"] == 0x14C, f"machine is i386 (got {image['machine']:#x})")
    check(image["magic"] == 0x10B, "optional header is PE32")
    check(image["base"] + image["entry"] == ENTRY_VA, f"entry va is 0x{ENTRY_VA:08x}")
    text = next((s for s in image["sections"] if s["name"] == ".text"), None)
    check(text is not None and (text["chars"] & 0x20000000), ".text is executable")
    code = image["data"][text["raw_ptr"]:text["raw_ptr"] + len(EXPECTED_CODE)]
    check(code == EXPECTED_CODE, "entry code matches the fixture guest")
    rva, _ = image["imports"]
    check(rva != 0, "import directory present")
    desc = rva_to_offset(image, rva)
    oft, _, _, name_rva, iat_rva = struct.unpack_from("<IIIII", image["data"], desc)
    check(image["base"] + iat_rva == IAT_VA, f"IAT va is 0x{IAT_VA:08x}")
    check(cstr(image["data"], rva_to_offset(image, name_rva)).lower() == IMPORT_DLL,
          f"import dll is {IMPORT_DLL}")
    ilt = struct.unpack_from("<I", image["data"], rva_to_offset(image, oft))[0]
    hint_off = rva_to_offset(image, ilt)
    got_name = cstr(image["data"], hint_off + 2)
    check(got_name == IMPORT_NAME, f"import name is {IMPORT_NAME}")


def check_analysis(fixture_dir: Path, exe: Path) -> None:
    digest = hashlib.sha256(exe.read_bytes()).hexdigest()
    meta = json.loads((fixture_dir / "analysis" / "meta.json").read_text())
    check(meta.get("exe_sha256") == digest, "meta.json sha256 matches the PE")
    functions = json.loads((fixture_dir / "analysis" / "functions.json").read_text())
    entries = [f.get("entry") for f in functions.get("functions", [])]
    check(f"0x{ENTRY_VA:08x}" in entries, "analysis lists the fixture entry")
    jumps = json.loads((fixture_dir / "analysis" / "jumptables.json").read_text())
    check(jumps.get("computed_jumps") == [], "no computed jumps in analysis")


def check_sources(repo: Path) -> None:
    wrapper = (repo / "tests" / "recomp" / "fixture_wrapper.cpp").read_text()
    host = (repo / "tests" / "recomp" / "android_fixture_host.cpp").read_text()
    static = (repo / "tests" / "recomp" / "android_fixture_static_run.cpp").read_text()
    for name, text in (("wrapper", wrapper),):
        check("0x00401000" in text, f"{name} knows the entry address")
    for name, text in (("wrapper", wrapper),):
        check("0x00402030" in text, f"{name} knows the IAT slot")
        check("0xF0000000" in text, f"{name} installs the import thunk sentinel")
        check("0x00300000" in text, f"{name} sets the guest stack top")
    for name, text in (("host", host), ("static", static)):
        check("value * 6" in text, f"{name} import returns value*6")
        check("kExpectedResult = 42" in text, f"{name} expects result 42")
        check("kExpectedArg = 7" in text, f"{name} expects import arg 7")
        check("ma_android_fixture_check" in text if name == "host" else "ma_fixture_run" in text,
              f"{name} exposes its contract symbol")
    check("ma_fixture_host_import" in wrapper, "wrapper forwards to the host import")
    check("sub_00401000" in wrapper, "wrapper calls the lifted trace")


import os


def readelf(*args: str) -> str:
    env = dict(os.environ, LC_ALL="C")
    return subprocess.run(["readelf", "-W", *args], capture_output=True, text=True, env=env).stdout


def check_so(path: Path) -> None:
    try:
        h = readelf("-h", str(path))
    except FileNotFoundError as e:
        check(False, f"readelf -h failed: {e}")
        return
    check("Machine:                           AArch64" in h, "ELF machine is AArch64")
    check("Type:                              DYN (Shared object file)" in h, "ELF is a shared object")
    d = readelf("-d", str(path))
    check("libgta_sa_native.so" in d, "SONAME is libgta_sa_native.so")
    s = readelf("--dyn-syms", str(path))
    imports = [line for line in s.splitlines() if "ma_fixture_host_import" in line]
    check(len(imports) == 1, "ma_fixture_host_import is present for guest-to-host resolution")
    defined = [line for line in s.splitlines() if "ma_fixture_run" in line and "UND" not in line]
    check(len(defined) >= 1, "ma_fixture_run is exported")
    checks = [line for line in s.splitlines() if "ma_android_fixture_check" in line and "UND" not in line]
    check(len(checks) >= 1, "ma_android_fixture_check is exported")


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate the Android fixture.")
    parser.add_argument("--fixture", type=Path, required=True, help="fixture dir from make_android_fixture.py")
    parser.add_argument("--repo", type=Path, required=True, help="repo root (worktree)")
    parser.add_argument("--so", type=Path, help="built libgta_sa_native.so for ELF checks")
    args = parser.parse_args()
    exe = args.fixture / "ma_android_fixture.exe"
    check(exe.is_file(), f"{exe} exists")
    if exe.is_file():
        check_pe(exe)
        check_analysis(args.fixture, exe)
    check_sources(args.repo)
    if args.so:
        check(args.so.is_file(), f"{args.so} exists")
        if args.so.is_file():
            check_so(args.so)
    print("PASS" if failures == 0 else f"{failures} FAILURE(S)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
