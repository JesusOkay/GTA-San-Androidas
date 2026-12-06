#!/usr/bin/env python3
"""Generate the redistributable Android fixture: a synthetic PE32 x86 binary.

The fixture carries no game data. It is a minimal hand-assembled PE32 whose
single guest function is lifted through the real sa-recomp lift/compile/link
path (use ``--fixture-exe`` on lift; game verification in sa-verify is
untouched).

Guest behaviour (x86-32, image base 0x00400000, entry 0x00401000)::

    push ebp
    mov ebp, esp
    push 7
    call dword ptr [0x00402030]   ; IAT slot -> ma_fixture_host_import
    add esp, 4
    pop ebp
    ret

The host import ``ma_fixture_host_import(uint32_t)`` returns ``arg * 6``,
so the fixture returns 42 after exactly one import call with argument 7.

Layout contract (duplicated in tests/recomp/fixture_wrapper.cpp and
tests/recomp/android_fixture_host.cpp; tools/recomp/check_android_fixture.py
verifies they stay in sync):

- ENTRY_VA        = 0x00401000
- IAT_VA          = 0x00402030  (slot of ma_fixture_host_import)
- IMPORT_ARG      = 7
- EXPECTED_RESULT = 42
- IMPORT_THUNK    = 0xF0000000  (sentinel the wrapper writes into the IAT)
- STACK_TOP       = 0x00300000

Outputs (under --out DIR):

- ma_android_fixture.exe          the synthetic PE32
- analysis/meta.json              {"exe_sha256": ...} matching the PE
- analysis/functions.json         single function at 0x00401000
- analysis/jumptables.json        no computed jumps
- analysis/extra_roots.txt        empty
"""

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

ENTRY_VA = 0x00401000
IAT_VA = 0x00402030
IMPORT_DLL = "ma_fixture.dll"
IMPORT_NAME = "ma_fixture_host_import"

# 55 | 89 E5 | 6A 07 | FF 15 30 20 40 00 | 83 C4 04 | 5D | C3
CODE = bytes([
    0x55,
    0x89, 0xE5,
    0x6A, 0x07,
    0xFF, 0x15, 0x30, 0x20, 0x40, 0x00,
    0x83, 0xC4, 0x04,
    0x5D,
    0xC3,
])

IMAGE_BASE = 0x00400000
TEXT_RVA = 0x1000
IDATA_RVA = 0x2000
FILE_ALIGN = 0x200


def build_idata() -> bytes:
    blob = bytearray(0x200)
    name = IMPORT_NAME.encode() + b"\x00"
    dll = IMPORT_DLL.encode() + b"\x00"
    hint_name_rva = 0x2038
    dll_rva = hint_name_rva + 2 + len(name)
    # Import directory table at RVA 0x2000.
    struct.pack_into("<IIIII", blob, 0x000, 0x2028, 0, 0, dll_rva, 0x2030)
    # ILT at RVA 0x2028: Hint/Name RVA, terminator.
    struct.pack_into("<II", blob, 0x028, hint_name_rva, 0)
    # IAT at RVA 0x2030: initially identical to the ILT (unbound).
    struct.pack_into("<II", blob, 0x030, hint_name_rva, 0)
    # Hint/Name at RVA 0x2038.
    struct.pack_into("<H", blob, 0x038, 0)
    blob[0x03A:0x03A + len(name)] = name
    dll_off = 0x03A + len(name)
    blob[dll_off:dll_off + len(dll)] = dll
    assert 0x2000 + dll_off == dll_rva
    assert dll_off + len(dll) <= 0x200, "idata overflow"
    return bytes(blob)


def build_pe() -> bytes:
    idata = build_idata()
    assert len(CODE) <= 0x200
    opt_size = 0xE0
    # DOS header.
    dos = bytearray(0x40)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x40)
    # PE signature + COFF header.
    coff = b"PE\x00\x00" + struct.pack(
        "<HHIIIHH", 0x014C, 2, 0x67A1B2C3, 0, 0, opt_size, 0x010F)
    # Optional header PE32.
    opt = bytearray(opt_size)
    struct.pack_into("<H", opt, 0, 0x10B)
    struct.pack_into("<I", opt, 16, TEXT_RVA)  # entry_rva
    struct.pack_into("<I", opt, 20, TEXT_RVA)  # base_of_code
    struct.pack_into("<I", opt, 24, IDATA_RVA)  # base_of_data
    struct.pack_into("<I", opt, 28, IMAGE_BASE)
    struct.pack_into("<I", opt, 32, 0x1000)  # section_alignment
    struct.pack_into("<I", opt, 36, FILE_ALIGN)
    struct.pack_into("<I", opt, 56, 0x3000)  # size_of_image
    struct.pack_into("<I", opt, 60, 0x200)  # size_of_headers
    struct.pack_into("<H", opt, 68, 3)  # subsystem: console
    struct.pack_into("<I", opt, 92, 16)  # number_of_rva_and_sizes
    struct.pack_into("<II", opt, 96 + 1 * 8, IDATA_RVA, 40)  # imports
    # Section headers.
    sect = bytearray()
    sect += struct.pack("<8sIIIIIIHHI", b".text\x00\x00\x00", len(CODE), TEXT_RVA, 0x200, 0x200, 0, 0, 0, 0,
                        0x60000020)
    sect += struct.pack("<8sIIIIIIHHI", b".idata\x00\x00", 0x60, IDATA_RVA, 0x200, 0x400, 0, 0, 0, 0,
                        0xC0000040)
    headers = bytes(dos) + coff + bytes(opt) + bytes(sect)
    assert len(headers) <= 0x200, len(headers)
    image = bytearray(0x600)
    image[0:len(headers)] = headers
    image[0x200:0x200 + len(CODE)] = CODE
    image[0x400:0x400 + len(idata)] = idata
    return bytes(image)


def write_analysis(pe: bytes, analysis_dir: Path) -> None:
    analysis_dir.mkdir(parents=True, exist_ok=True)
    digest = hashlib.sha256(pe).hexdigest()
    (analysis_dir / "meta.json").write_text(json.dumps({"exe_sha256": digest}, indent=2) + "\n")
    functions = {
        "functions": [
            {
                "entry": f"0x{ENTRY_VA:08x}",
                "ranges": [[f"0x{ENTRY_VA:08x}", f"0x{ENTRY_VA + len(CODE) - 1:08x}"]],
                "section": ".text",
            }
        ]
    }
    (analysis_dir / "functions.json").write_text(json.dumps(functions, indent=2) + "\n")
    (analysis_dir / "jumptables.json").write_text(json.dumps({"computed_jumps": []}, indent=2) + "\n")
    (analysis_dir / "extra_roots.txt").write_text("")


def main() -> int:
    parser = argparse.ArgumentParser(description="Build the synthetic Android fixture PE32 + analysis.")
    parser.add_argument("--out", type=Path, required=True, help="output directory")
    args = parser.parse_args()
    pe = build_pe()
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    (out / "ma_android_fixture.exe").write_bytes(pe)
    write_analysis(pe, out / "analysis")
    print(f"wrote {out / 'ma_android_fixture.exe'} ({len(pe)} bytes, sha256 {hashlib.sha256(pe).hexdigest()})")
    print(f"entry=0x{ENTRY_VA:08x} iat=0x{IAT_VA:08x} import={IMPORT_DLL}!{IMPORT_NAME}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
