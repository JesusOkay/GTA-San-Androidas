# Implementation-phase rules (all implementation agents, in addition to BRIEF.md)

FIRST: invoke the ponytail skill with argument `ultra` (or read /home/jesus/.claude/plugins/cache/ponytail/ponytail/5.3.3/skills/ponytail/SKILL.md and follow it at level ultra).

- Shared checkout with uncommitted user work: NEVER git checkout/reset/stash/clean/commit/apply/restore.
- You may CREATE only the new files your task lists. You may EDIT only the existing files your task explicitly lists, and only the regions it names. Every other file is read-only (other agents own them).
- Build registration (wave 1, library-only tasks): put build rules in a fragment file named in your task and report the include() line. Wave 2+ tasks that change compiled code MAY edit host/CMakeLists.txt and tests/CMakeLists.txt ONLY to add their own new file names / one add_test block, with a single exact-string Edit (never rewrite the file).
- SHARED FILES (d3d9.cpp, renderer_gles.cpp, renderer.hpp, natives.cpp, CMakeLists): other agents edit OTHER regions of the same file at the same time. Edit ONLY the regions your task names, ONLY with exact old_string -> new_string replacements (never write the whole file, never reformat), and re-read the region right before each edit. If a region you need belongs to another task, stop and report instead of editing it.
- mods/settings.yaml, GameActivity.java (except where your task owns it): do not edit; list the settings keys (key, type, default, choices, title, notes) you need in your report and the orchestrator adds them.
- Build and test ONLY in your own dirs: Linux `cmake --preset linux-dev -B /tmp/opencode/modern/<ID>/build-linux -DMACANDREAS_REMILL_PREFIX=/home/jesus/.src/MacAndreas/.cache/remill-linux`; Android `ANDROID_NDK_ROOT=$HOME/Android/Sdk/ndk/29.0.14206865 cmake --preset android-arm64 -B /tmp/opencode/modern/<ID>/build-android -DMACANDREAS_REMILL_PREFIX=/home/jesus/.src/MacAndreas/.cache/remill-linux -DMA_ANDROID_ANGLE_DIR=/home/jesus/.src/MacAndreas/.cache/angle-device` then `cmake --build` that dir. Never build in build/android-arm64 or build/linux-dev. Tests must pass, also under -fsanitize=address,undefined (and thread for concurrent code) where practical.
- Default behaviour must stay byte-identical when your feature is off (feature flag defaults to off/classic).
- No adb, no phone. If your work needs a device check, write the exact command and expected log line.
- Code style: match the repo (C++23, 4-space indent, 120 cols, namespaces ma::host::...). No new third-party dependencies without the orchestrator's approval.
- Report at the end: files created/edited, the include() lines needed, test commands and their actual output, what is Implemented/Compiled/Tested (never claim Validated-on-hardware), known limits.
