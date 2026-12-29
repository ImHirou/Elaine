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

## Making a release

One release for each Minecraft version that is kept: `master` for the newest, the branch `mc/<version>` for an older one (`mc/26.3`,
`mc/26.4`). Each has a tag of its own and two archives, `elaine-<x.y.z>-<Minecraft version>-{linux,windows}-x86_64`.

```sh
tools/release/build.sh                                     # this tree: build/binaries/<Minecraft version>/, build/release-files/
tools/release/build.sh .claude/worktrees/release/26.3      # the same of a worktree of mc/26.3 (its generated tables made: mcgen.py generate)
tools/release/build.sh <tree> linux                        # a part of it: linux, windows, pack
```

- **The Linux binary has its libraries inside** (`tools/release/static_libs.sh`: OpenSSL, curl, liburing, libdeflate, yyjson, from
  their released sources, by sha256; libstdc++ too), and asks for glibc 2.38 and a kernel of 6.0. One that `cmake --preset release` links
  starts on the distribution it was built on and on no other. `build.sh` stops where the binary needs anything else.
- What is inside is ours to keep new: a security fix of OpenSSL or curl is a new line in `static_libs.sh` and a new `z`.
- Certificates are the system's: `/etc/ssl`, or where `SSL_CERT_FILE` says.
- **What is uploaded is what was tested**: the integration tests are run on `build/binaries/<version>/elaine` itself, from that version's tree.
- An archive holds `LICENSE`, `PLUGIN-EXCEPTION` and the licences of what is inside (`tools/release/notices.sh`). The sources of a
  release are its tag, so the tag is pushed before the archives are.
