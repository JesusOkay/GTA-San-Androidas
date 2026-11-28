#!/usr/bin/env python3
import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path

from m4_route import GAME, Route

IMAGE_DIFF = Path(__file__).resolve().parents[1] / "verify" / "image_diff.py"
sys.path.insert(0, str(IMAGE_DIFF.parent))
from image_diff import read_png

SET_GAME_CLOCK = 0x52D150
LOD_MULTIPLIER = 0xB6F118
VANILLA_DISTANCES = ["project2dfx.view_distance=0", "project2dfx.draw_distance=1", "project2dfx.detail_distance=1"]
DISTANCE_LINES = [("view distance", "[P2] view distance: the far clip and fog start are pushed out"),
                  ("draw distance", "[P2] draw distance: the camera's LOD distance multiplier is scaled"),
                  ("detail distance", "[P2] detail distance: small objects and vegetation get a longer draw distance"),
                  ("object fade at the detail cap", "[P2] object distance: object alpha fades at the detail distance cap"),
                  ]
PROCEDURAL_LINE = "[P2] procedural objects: procobj.dat's near cutoff is ignored"
VIEWS = {
    "downtown": ((2495.0, -1680.0, 140.0), (1500.0, -1150.0, 40.0)),
    "santa-maria": ((1990.0, -1300.0, 160.0), (400.0, -1800.0, 10.0)),
}
SETTLE = 240
BRIGHT = 200


def route(hour, view):
    r = Route()
    t = r.new_game()
    calls = [f"{t + 10}:0x{SET_GAME_CLOCK:x}:cdecl:{hour},0,0"]
    eye, target = VIEWS[view]
    r.pins = [f"{t + 20}:{eye[0]:g},{eye[1]:g},{eye[2]:g}:{target[0]:g},{target[1]:g},{target[2]:g}"]
    capture = t + 20 + SETTLE
    return r, capture + 10, calls, capture


def run(args, tag, hour, view, sets):
    r, end, calls, capture = route(hour, view)
    out = Path(f"out/route10_{tag}")
    out.mkdir(parents=True, exist_ok=True)
    log = out / "host.log"
    cmd = [args.host, "--game", args.game, "--native", args.native, "--manifest", "manifest", "--skip-intro",
           "--ignore-focus-loss", "--ignore-user-input", "--no-audio", "--keys", r.keys(),
           "--exit-after-frames", str(end), "--capture-dir", str(out), "--capture-frames", str(capture),
           "--watch", f"{LOD_MULTIPLIER:x}"]
    for c in calls:
        cmd += ["--call", c]
    for p in r.pins:
        cmd += ["--pin-camera", p]
    for s in sets + args.set:
        cmd += ["--set", s]
    with open(log, "w") as f:
        code = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT).returncode
    return code, log.read_text(errors="replace"), out / f"frame_{capture:05d}.png"


def bright_pixels(png):
    if not png.exists():
        return None
    img = read_png(png)
    n = 0
    for i in range(0, len(img.rgb), 3):
        if img.rgb[i] + img.rgb[i + 1] + img.rgb[i + 2] >= 3 * BRIGHT:
            n += 1
    return n


def brightness(png):
    if not png.exists():
        return None
    return sum(read_png(png).rgb)


def watched_float(text, addr):
    found = None
    for m in re.finditer(rf"\[WATCH\] frame (\d+) 0x{addr:08x} = 0x([0-9a-f]+)", text):
        found = struct.unpack("<f", struct.pack("<I", int(m.group(2), 16)))[0]
    return found


def drawn_counts(text):
    return [(int(m.group(1)), int(m.group(2)), int(m.group(3)))
            for m in re.finditer(r"\[P2\] LOD lights: render (\d+), (\d+) coronas registered, (\d+) drawn", text)]


def main():
    p = argparse.ArgumentParser(description="M10 Project2DFX route: distant lights at night from pinned views")
    p.add_argument("--host", default="build/dev/host/sa-host")
    p.add_argument("--native", default="build/dev/native/libgta_sa_native.dylib")
    p.add_argument("--game", default=GAME)
    p.add_argument("--set", action="append", default=[], help="extra --set KEY=VALUE for every run")
    args = p.parse_args()

    failures = 0
    runs = [("night_on", 23, "downtown", []),
            ("night_off", 23, "downtown", ["project2dfx.distant_lights=false"]),
            ("night_no_pools", 23, "downtown", ["project2dfx.distant_light_shadows=false", "project2dfx.searchlights=false"]),
            ("night_on_west", 23, "santa-maria", []),
            ("day_on", 12, "downtown", []),
            ("day_vanilla_distances", 12, "downtown", VANILLA_DISTANCES),
            ("night_traffic_lights", 23, "downtown", ["project2dfx.distant_traffic=lights"]),
            ("day_no_traffic", 12, "downtown", ["project2dfx.distant_traffic=off"])]
    results = {}
    for tag, hour, view, sets in runs:
        code, text, png = run(args, tag, hour, view, sets)
        results[tag] = (code, text, png)
        if code != 0:
            print(f"FAIL: {tag}: sa-host exited with {code} (out/route10_{tag}/host.log)")
            failures += 1

    code, text, _ = results["night_on"]
    m = re.search(r"\[P2\] LOD lights: (\d+) lights for (\d+) models read", text)
    if m and int(m.group(1)) > 0:
        print(f"ok: SALodLights.dat: {m.group(1)} lights for {m.group(2)} models")
    else:
        print("FAIL: SALodLights.dat was not read")
        failures += 1
    m = re.search(r"\[P2\] LOD lights: (\d+) lamps registered \((\d+) traffic lights, (\d+) entities, (\d+) light pools, "
                  r"(\d+) searchlights\)", text)
    if m and int(m.group(1)) > 0:
        print(f"ok: {m.group(1)} lamps from {m.group(3)} map entities: {m.group(2)} traffic lights, {m.group(4)} with "
              f"light pools, {m.group(5)} searchlights")
    else:
        print("FAIL: no lamps were collected while the level loaded")
        failures += 1

    peaks = {}
    for tag in ("night_on", "night_on_west", "day_on"):
        counts = drawn_counts(results[tag][1])
        peaks[tag] = max((d for _, _, d in counts), default=0)
    for tag in ("night_on", "night_on_west"):
        if peaks[tag] > 0 and "[P2] LOD lights: distant coronas drawn" in results[tag][1]:
            print(f"ok: {tag}: up to {peaks[tag]} distant coronas drawn at 23:00 from the {dict((r[0], r[2]) for r in runs)[tag]} view")
        else:
            print(f"FAIL: {tag}: no distant coronas were drawn at night")
            failures += 1
    if peaks["day_on"] < peaks["night_on"]:
        print(f"ok: day_on: at 12:00 up to {peaks['day_on']} coronas (traffic lights only) against {peaks['night_on']} at night")
    else:
        print(f"FAIL: day_on: {peaks['day_on']} coronas at noon, {peaks['night_on']} at night")
        failures += 1
    if "[P2] LOD lights: distant coronas" in results["night_off"][1]:
        print("FAIL: night_off: distant coronas were registered with project2dfx.distant_lights=false")
        failures += 1
    else:
        print("ok: night_off: no distant coronas with project2dfx.distant_lights=false")

    for tag, line, what in (("night_on", "[P2] light pools: distant light pools drawn", "distant light pools"),
                            ("night_on", "[P2] searchlights: cones drawn", "searchlight cones")):
        if line in results[tag][1]:
            print(f"ok: {tag}: {what} drawn")
        else:
            print(f"FAIL: {tag}: no {what} drawn")
            failures += 1
    off_text = results["night_no_pools"][1]
    if "[P2] light pools:" in off_text or "[P2] searchlights:" in off_text:
        print("FAIL: night_no_pools: pools or searchlights drawn with their settings off")
        failures += 1
    else:
        print("ok: night_no_pools: no pools or searchlights with their settings off")
    lit = brightness(results["night_on"][2])
    unlit = brightness(results["night_no_pools"][2])
    if lit is not None and unlit is not None and lit > unlit:
        print(f"ok: night capture: {100.0 * (lit - unlit) / unlit:.2f}% brighter with pools and searchlights "
              f"(out/route10_night_on, out/route10_night_no_pools)")
    else:
        print(f"FAIL: night capture: brightness {lit} with pools and searchlights, {unlit} without")
        failures += 1

    on = bright_pixels(results["night_on"][2])
    off = bright_pixels(results["night_off"][2])
    if on is None or off is None:
        print("FAIL: a night capture is missing")
        failures += 1
    elif on > off:
        print(f"ok: night capture: {on} bright pixels with distant lights, {off} without "
              f"(out/route10_night_on, out/route10_night_off)")
    else:
        print(f"FAIL: night capture: {on} bright pixels with distant lights, {off} without")
        failures += 1

    day, vanilla = results["day_on"][1], results["day_vanilla_distances"][1]
    for name, line in DISTANCE_LINES:
        if line in day and line not in vanilla:
            print(f"ok: day_on: {name} (not with the game's distances)")
        elif line in day:
            print(f"ok: day_on: {name} (also reached with the game's distances)")
        else:
            print(f"FAIL: day_on: {name} not reached")
            failures += 1
    if PROCEDURAL_LINE in day:
        print("ok: day_on: procedural objects without a near cutoff")
    else:
        print("note: day_on: no procedural objects are made from the high view, so their hook is not reached")
    m = re.search(r"far clip ([\d.]+) -> ([\d.]+)\)", day)
    if m and abs(float(m.group(2)) - float(m.group(1)) - 500.0) < 0.5:
        print(f"ok: day_on: the timecycle's far clip {m.group(1)} is pushed to {m.group(2)} (+500)")
    else:
        print(f"FAIL: day_on: the far clip was not pushed out by 500 ({m.group(0) if m else 'no log'})")
        failures += 1
    lod, lod_vanilla = watched_float(day, LOD_MULTIPLIER), watched_float(vanilla, LOD_MULTIPLIER)
    if lod and lod_vanilla and abs(lod / lod_vanilla - 1.5) < 0.01:
        print(f"ok: day_on: LOD distance multiplier {lod:.3f} against {lod_vanilla:.3f} (x1.5)")
    else:
        print(f"FAIL: day_on: LOD distance multiplier {lod} against {lod_vanilla}")
        failures += 1

    traffic_on = results["day_on"][1]
    m = re.search(r"\[P2\] distant traffic: (\d+) cars and boats on the paths", traffic_on)
    if m:
        print(f"ok: day_on: {m.group(1)} distant cars and boats simulated on the paths around the camera")
    else:
        print("FAIL: day_on: no distant traffic was simulated")
        failures += 1
    m = re.search(r"\[P2\] distant traffic: (\d+) cars and boats drawn as models \(camera FOV ([\d.]+)\)", traffic_on)
    if m and 30.0 < float(m.group(2)) < 120.0:
        print(f"ok: day_on: {m.group(1)} distant cars and boats drawn as models (camera FOV {m.group(2)})")
    else:
        print(f"FAIL: day_on: distant cars were not drawn as models ({m.group(0) if m else 'no log'})")
        failures += 1
    lights = results["night_traffic_lights"][1]
    if "[P2] distant traffic: " in lights and "cars shown as lights" in lights and "drawn as models" not in lights:
        print("ok: night_traffic_lights: distant cars shown as lights only")
    else:
        print("FAIL: night_traffic_lights: distant cars were not shown as lights only")
        failures += 1
    if "[P2] distant traffic:" in results["day_no_traffic"][1]:
        print("FAIL: day_no_traffic: distant traffic with project2dfx.distant_traffic=off")
        failures += 1
    else:
        print("ok: day_no_traffic: no distant traffic with project2dfx.distant_traffic=off")

    for tag in results:
        if re.search(r"\[INTERP\] 0x", results[tag][1]):
            print(f"FAIL: {tag}: interpreter entries")
            failures += 1

    print("PASS" if failures == 0 else f"{failures} failure(s)")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
