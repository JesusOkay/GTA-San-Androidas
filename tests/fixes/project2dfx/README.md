# Project2DFX fix records

One file per ported or replaced Project2DFX group (ROADMAP M10). Each records what the group does, what the
port changes and the verification result. The group decisions are in `mods/project2dfx/triage.yaml`; manifest
entries are in `manifest/project2dfx.yaml` and natives in `host/src/native/project2dfx.cpp`.

Scripted checks:
- `tools/route/m10_project2dfx.py`: the light data, lamp collection, distant coronas at night from two pinned
  views, traffic lights only at noon, the `project2dfx.distant_lights` switch and a capture comparison.
