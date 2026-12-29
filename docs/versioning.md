# Versions

`x.y.z+<Minecraft version>`: `0.1.0+26.4.1` is version 0.1.0 of the server, for Minecraft 26.4.1.

| Number | Goes up when |
|---|---|
| **x** | something stops working that did: the plugin interface, a setting, a world that is not brought over by itself |
| **y** | there is something new, or the server moves to another Minecraft version |
| **z** | there are only fixes |

- A new Minecraft version alone never raises `x`.
- While `x` is 0 nothing is promised: what breaks raises `y`. 1.0.0 is for when plugins work and their interface has settled.
- After the `+` is what SemVer calls build metadata: it does not order versions. A `-` would make it a pre-release, older
  than the plain `x.y.z`; it is kept for real ones (`1.0.0-rc.1+26.4.1`).
- One version for two Minecraft versions differs after the `+` only: `1.2.1+26.3`, `1.2.1+26.4.1`.
- Where a `+` is not allowed (a Docker tag) a `-` stands for it: `0.1.0-26.4.1`.
- A release's git tag is `v` and the whole version: `v0.1.0+26.4.1`. The tags `mc26.4`, `mc26.4.1` are something else: where
  the move to that Minecraft version was finished.

`x.y.z` is written in one place, `project(... VERSION x.y.z)` in `CMakeLists.txt`; Minecraft's comes from the generated tables
(`proto::gen::kVersionName`). The server says both in the first line of its log and to `--version`. `/version` is vanilla's
command and tells what vanilla's tells: Minecraft's version alone.
