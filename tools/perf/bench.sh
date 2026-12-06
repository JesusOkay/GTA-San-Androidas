#!/usr/bin/env bash
# bench.sh — reproducible state-gated benchmark runs (design docs/modern/14-benchmark.md §3.5, §5).
#
# Replaces frame-indexed run.sh/ab.sh routes: the --bench program gates every action on
# guest memory (menu closed, player ped, draws_stable), so logo-skip/driver/setting
# changes only move WHEN gates open, never WHAT is measured. Timeouts abort with
# [BENCH] TIMEOUT instead of measuring menus.
#
# == T1 guest addresses (PC 1.0 US, verified with llvm-objdump, image base 0x400000) ==
#   save          0x00619060 thiscall (helper 0x00c17034, slot)      # dis: movsbl slot; call 0x5d0e90; movl $0,0xc17034; ret $4
#   save-name     0x006190a0 stdcall (slot, buf) -> sprintf(buf,"%s%i%s",0xc16f18,slot+1,".b")
#                   pushes 0x86badc(".b") 0x86bad4("%s%i%s")         # .rdata strings verified
#   slot-check    0x006190d0 (slot) -> builds "%s%i.b" (0x86d2f4), fopen "rb" (0x859c6c)
#   menu filler   0x00619140 () fills 8 slot headers (loops ebx 0..7, fopen each)
#   ForceWeather     0x0072a4e0 cdecl(u16) -> movw %ax,0xc81318
#   ForceWeatherNow  0x0072a4f0 cdecl(u16) -> movw %ax,0xc81318/0xc81320/0xc8131c
#   SetGameClock     0x0052d150 cdecl(h,m,day) -> movb %cl,0xb70153; movb %dl,0xb70152
#   cam fixed        0x0050bec0 thiscall(cam 0xb6f028, pos, up)
#   cam take-control 0x0050c8b0 thiscall(cam, target, jumpcut, control)
#   cam restore      0x0050b930 thiscall(cam)
#   menu base 0x00ba6748 (+0x5c active u8; +0x15d page u8 INFERRED; +0x15f slot u8 INFERRED)
#   menu flat 0x00ba67a4 u8, player 0xb7cd98 u32, pause 0xb7cb49 u8, wanted 0xbaa420 u32,
#   ped density 0x8d2530 f32, veh density 0x8a5b20 f32, weather 0xc81318/1c/20 u16,
#   clock 0xb70153/52 u8 0xb7015c u32, save helper 0xc17034, mission 0xa476ac.
#   Global refs confirmed by byte-searching the first .text for each imm32; function
#   bodies confirmed with: llvm-objdump -d --start-address=VA --stop-address=VA+SIZE exe.
#   load_save uses the state-gated menu driver fallback (bench.cpp): no single in-game
#   load entry is invoked, so no load-function address is required for A/B validity.
#
# == Save-freeze procedure (orchestrator, needs the phone; run once per build) ==
#   1. Install the build under test, import the game, charger connected, SoC >= 60%,
#      2 min cooldown between runs, --es MA_FPS 0 --no-audio --ignore-focus-loss constant.
#   2. For each scene S1..S6: start a new game via the menu, use the trainer (F5) +
#      cheats/teleport to reach the scene intent (bench/scenes/*.bench header), then
#      trigger saveN via a key script (--keys ...:saveN). The host sink calls the same
#      0x619060 routine as the save menu.
#   3. Pull files/user/Documents/GTA San Andreas User Files/GTASAsfN.b via run-as,
#      verify with tools/save/sa_save.py, record sha256 + build hash + settings +
#      screenshot into bench/saves/README.md (T4), freeze as bench/saves/GTASAsfN.b.
#   4. Capture the world XYZ for S2's pin_cam via --watch-chain B7CD98'>'14'>'30 and
#      fill the pin_cam line in bench/scenes/S2-downtown.bench.
#   5. If a run logs [BENCH] TIMEOUT after an engine change, re-freeze first.
#
# Usage:
#   bench.sh --scene bench/scenes/S1-grove.bench --save bench/saves/GTASAsf1.b \
#            --apk /tmp/opencode/apks/angle.apk --out /tmp/opencode/perf --tag angle [--runs 3]
#   bench.sh --all --apk ... --out ...   # all six scenes × --runs (default 3)
# A/B: run once per APK variant, alternating installs; this script reinstalls the
# given APK before every run (same temp-guard pattern as ab.sh).
set -u
P=com.sanandroidas.game
SCENE=""; SAVE=""; APK=""; OUT=""; TAG=""; RUNS=3; ALL=0
while [ $# -gt 0 ]; do
  case "$1" in
    --scene) SCENE="$2"; shift 2;;
    --save) SAVE="$2"; shift 2;;
    --apk) APK="$2"; shift 2;;
    --out) OUT="$2"; shift 2;;
    --tag) TAG="$2"; shift 2;;
    --runs) RUNS="$2"; shift 2;;
    --all) ALL=1; shift;;
    *) echo "unknown arg $1" >&2; exit 64;;
  esac
done
[ -n "$OUT" ] || { echo "missing --out" >&2; exit 64; }
mkdir -p "$OUT"
temp() { adb shell dumpsys battery 2>/dev/null | awk '/temperature/{print $2/10}'; }
snap() { # snap <prefix>
  local p="$1"
  adb shell dumpsys meminfo "$P" 2>/dev/null | grep -E 'TOTAL|Native Heap' > "$p.mem" || true
  adb shell dumpsys battery 2>/dev/null | awk '/temperature/{print "battery_C="$2/10}' > "$p.thermal" || true
  adb shell dumpsys thermalservice 2>/dev/null | grep -m5 -i -e skin -e battery >> "$p.thermal" || true
}
one_run() { # scene save tag run
  local scene="$1" save="$2" tag="$3" run="$4"
  local base="$OUT/${tag}-$(basename "$scene" .bench)-r$run"
  local slot; slot=$(grep -m1 -oE 'load_save [1-8]' "$scene" | awk '{print $2}')
  [ -n "$slot" ] || { echo "no load_save in $scene" >&2; exit 1; }
  if [ -n "${APK:-}" ]; then adb install -r "$APK" >/dev/null 2>&1; fi
  echo "== $tag $scene run$run temp_before=$(temp)C"
  adb shell svc power stayon true >/dev/null 2>&1 || true
  adb logcat -c
  adb shell am force-stop "$P"; sleep 1
  if [ -n "$save" ] && [ -f "$save" ]; then
    adb shell run-as "$P" sh -c "'mkdir -p files/user/Documents/GTA\ San\ Andreas\ User\ Files'" || true
    adb exec-in run-as "$P" sh -c "'cat > files/user/Documents/GTA\ San\ Andreas\ User\ Files/GTASAsf${slot}.b'" < "$save" || \
      echo "WARN: save stage failed for slot $slot" >&2
  fi
  local csv="@files/bench.csv" json="@files/bench.json"
  local prog="@files/$(basename "$scene")"
  adb shell run-as "$P" rm -f files/bench.csv files/bench.json
  adb exec-in run-as "$P" sh -c "'cat > files/'$(basename "$scene")'" < "$scene"
  snap "$base-begin"
  adb shell "am start -n $P/.GameActivity --es MA_FPS 0 --es args '--bench $prog --bench-csv $csv --bench-json $json --ignore-focus-loss --no-audio'" >/dev/null
  local i
  for i in $(seq 1 72); do
    sleep 5
    [ "$i" = 16 ] && adb exec-out screencap -p > "$base-mid.png" || true
    adb shell pidof "$P" >/dev/null || break
  done
  adb logcat -d -s SanAndroidas:V > "$base.log" || true
  adb exec-out run-as "$P" cat files/bench.csv > "$base.csv" || true
  adb exec-out run-as "$P" cat files/bench.json > "$base.json" || true
  snap "$base-end"
  if grep -q '\[BENCH\] TIMEOUT' "$base.log"; then echo "FAIL: $base timeout" >&2; return 1; fi
  grep -h -E '\[PERF\]|\[PERF_JSON\]|\[BENCH\]' "$base.log" | tail -n 8 || true
  python3 - "$base.csv" "$base.json" "$base" >> "$OUT/bench.jsonl" <<'PY'
import csv, json, sys
csv_path, json_path, base = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    with open(json_path) as f:
        sections = json.load(f)
except Exception as e:
    sections = [{"_error": f"no json: {e}"}]
try:
    with open(csv_path) as f:
        rows = list(csv.DictReader(f))
    ms = [float(r["ms"]) for r in rows if r.get("ms")]
    import statistics as s
    extra = {"csv_rows": len(rows), "csv_mean_ms": round(s.mean(ms), 2) if ms else 0}
except Exception as e:
    extra = {"_csv_error": str(e)}
print(json.dumps({"base": base, "sections": sections, **extra}))
PY
}
if [ "$ALL" = 1 ]; then
  [ -n "${APK:-}" ] || { echo "missing --apk" >&2; exit 64; }
  [ -n "$TAG" ] || TAG="$(basename "$APK" .apk)"
  for s in bench/scenes/S1-grove.bench bench/scenes/S2-downtown.bench bench/scenes/S3-vegetation.bench \
           bench/scenes/S4-night-rain.bench bench/scenes/S5-chase.bench bench/scenes/S6-sandstorm.bench; do
    n=$(echo "$s" | grep -oE 'S[1-6]')
    slot="${n#S}"
    for i in $(seq 1 "$RUNS"); do one_run "$s" "bench/saves/GTASAsf${slot}.b" "$TAG" "$i" || true; sleep 120; done
  done
  echo "BENCH_ALL_DONE temp=$(temp)C"
else
  [ -n "$SCENE" ] || { echo "missing --scene (or --all)" >&2; exit 64; }
  [ -n "$TAG" ] || TAG="bench"
  for i in $(seq 1 "$RUNS"); do one_run "$SCENE" "$SAVE" "$TAG" "$i"; sleep 120; done
fi
