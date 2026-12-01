# Analysis data: gta_sa.exe 1.0 US

Address-only facts about the 1.0 US executable, produced by Ghidra 12.2 headless
auto-analysis via `tools/recomp/ghidra/export.sh`. These files contain no code bytes and no
disassembly; `tools/repo-guard` enforces that.

| File | Contents |
|---|---|
| `meta.json` | Exe SHA-256, Ghidra version, image base, counts, per-section instruction coverage |
| `functions.json` | Function entry, body ranges, section, calling convention, stack purge, noreturn, thunk target |
| `jumptables.json` | Computed jump sites with table address and recovered targets |
| `indirect_calls.json` | Computed call sites (register, memory and IAT calls) |
| `address_taken.json` | Function entries referenced as data, split by code and data origin |

Regenerate with:

```bash
tools/recomp/ghidra/export.sh "<game dir>/gta_sa.exe"
```

The export is deterministic: two runs produce byte-identical files.

Raw Ghidra output is the starting point, not ground truth. Hand corrections go in
`overrides.yaml` (added in M1), never as edits to the generated files.
