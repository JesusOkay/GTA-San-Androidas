#!/bin/bash
# 05-measure.sh: repeatable on-device frame-time run (audit3/05-perf).
# The orchestrator executes this; the author must NOT run adb.
# Probe OFF (no MA_GLITCH_EVERY): the every-frame probe costs fps.
#
# Each run: force-stop, start GameActivity with the PROGRESS continuation
# keys plus --frame-times (to the app files dir) and --exit-after-frames,
# wait for the process to exit, pull the CSV via run-as, print stats.
# Run 1 is cold (shader compile likely); runs 2..N are warm.
#
# Usage: ./05-measure.sh [frames] [runs] [outdir]
#   frames default 2400 (~covers menu 600/900/1200 keys + ~1200 gameplay frames)
#   runs   default 3 (1 cold + 2 warm)
set -euo pipefail

PKG="org.macandreas.android"
ACT="org.macandreas.android/.GameActivity"
FRAMES="${1:-2400}"
RUNS="${2:-3}"
OUTDIR="${3:-/tmp/opencode/a3/05}"
WARMUP=600        # frames skipped for steady-state stats (menu/load)
TIMEOUT=420       # max seconds to wait per run
KEYS='600:return,900:return,1200:return'

mkdir -p "$OUTDIR"
command -v adb >/dev/null || { echo "need adb in PATH"; exit 1; }
adb devices -l | grep -q . || { echo "no adb device"; exit 1; }

for i in $(seq 1 "$RUNS"); do
  CSV="perf_run${i}.csv"
  TAG="run${i}"
  [ "$i" -eq 1 ] && TAG="run${i} (cold)" || TAG="run${i} (warm)"
  echo "=== $TAG: $FRAMES frames -> files/$CSV ==="
  adb logcat -c
  adb shell am force-stop "$PKG"
  sleep 1
  # shellcheck disable=SC2086
  adb shell am start -n "$ACT" \
    --es args "--keys $KEYS --ignore-focus-loss --frame-times @files/$CSV --exit-after-frames $FRAMES" \
    --es MA_GLITCH_PROBE 0 >/dev/null
  echo "started, waiting for exit (timeout ${TIMEOUT}s)..."
  deadline=$((SECONDS + TIMEOUT))
  while [ $SECONDS -lt $deadline ]; do
    if [ -z "$(adb shell pidof "$PKG" 2>/dev/null | tr -d '[:space:]')" ]; then
      break
    fi
    sleep 5
  done
  if [ -n "$(adb shell pidof "$PKG" 2>/dev/null | tr -d '[:space:]')" ]; then
    echo "TIMEOUT: $PKG still alive after ${TIMEOUT}s; force-stopping, run invalid"
    adb shell am force-stop "$PKG"
    exit 1
  fi
  sleep 2
  adb exec-out run-as "$PKG" cat "files/$CSV" > "$OUTDIR/$CSV"
  lines=$(wc -l < "$OUTDIR/$CSV")
  echo "pulled $OUTDIR/$CSV ($lines lines incl. header)"
  adb logcat -d -s MacAndreas:V 2>/dev/null | grep -E "\[PERF\]|\[D3D9\] exiting" | tail -3 || true
  sleep 3
done

echo
echo "=== stats (python3 stdlib; steady skips first $WARMUP frames) ==="
python3 - "$OUTDIR" "$RUNS" "$WARMUP" <<'PY'
import csv, sys, math

outdir, runs, warmup = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])

def pct(s, p):
    if not s:
        return 0.0
    i = min(len(s) - 1, math.ceil(p * len(s)) - 1)  # same rule as host/src/perf.cpp
    return s[i]

for i in range(1, runs + 1):
    path = f"{outdir}/perf_run{i}.csv"
    try:
        with open(path, newline="") as f:
            ms = [float(r["ms"]) for r in csv.DictReader(f)]
    except FileNotFoundError:
        print(f"run{i}: MISSING {path}")
        continue
    if not ms:
        print(f"run{i}: empty")
        continue
    for label, data in (("all", ms), (f"steady(n>{warmup})", ms[warmup:])):
        if not data:
            continue
        s = sorted(data)
        mean = sum(s) / len(s)
        o20 = sum(1 for v in s if v > 20.0)
        o33 = sum(1 for v in s if v > 33.33)
        print(f"run{i} {label}: n={len(data)} mean={mean:.2f}ms "
              f"({1000.0/mean:.1f}fps) p50={pct(s,0.50):.2f} p95={pct(s,0.95):.2f} "
              f"p99={pct(s,0.99):.2f} max={s[-1]:.1f} over20={o20} over33.3={o33}")
PY
echo "done."
