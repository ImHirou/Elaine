<p align="center"><img src="docs/logo.svg" width="96" alt=""></p>

# Elaine

**A Minecraft: Java Edition server written from scratch in C++, built for 500 players on one machine.**

[![CI](https://github.com/ImHirou/elaine/actions/workflows/ci.yml/badge.svg)](https://github.com/ImHirou/elaine/actions/workflows/ci.yml)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue.svg)](LICENSE)
[![Website](https://img.shields.io/badge/website-imhirou.github.io%2FElaine-7c93ff.svg)](https://imhirou.github.io/Elaine/)
[![Support me on Ko-fi](https://img.shields.io/badge/support%20me-Ko--fi-ff5e5b.svg?logo=ko-fi&logoColor=white)](https://ko-fi.com/mcelaine)

> NOT AN OFFICIAL MINECRAFT PRODUCT. NOT APPROVED BY OR ASSOCIATED WITH MOJANG OR MICROSOFT.

Not a fork, not a wrapper. An unmodified **26.3** client cannot tell it from vanilla: every system
is compared with a real vanilla server before it is called done.

## Roadmap

<!-- Written by tools/mcgen/roadmap.py from tools/mcgen/site_areas.py: change those, not this. -->

| ✅ Done                                | 🚧 In progress    | 🔜 Next       | ⬜ Later                    |
| ------------------------------------- | ---------------- | ------------ | -------------------------- |
| Protocol 26.3                         | Commands (56/89) | World border | Movement checks            |
| Encryption                            |                  |              | RCON                       |
| Chunks & light                        |                  |              | Proxy support              |
| World saving                          |                  |              | Secure chat                |
| Anvil worldtype import                |                  |              | 500 players in online mode |
| Physics                               |                  |              | Lua plugins                |
| Entity tracking                       |                  |              |                            |
| Inventory                             |                  |              |                            |
| Fluids                                |                  |              |                            |
| Game modes                            |                  |              |                            |
| Combat                                |                  |              |                            |
| Mob effects                           |                  |              |                            |
| Attributes                            |                  |              |                            |
| Day & night                           |                  |              |                            |
| Chat                                  |                  |              |                            |
| Terrain generation                    |                  |              |                            |
| Experience                            |                  |              |                            |
| Redstone                              |                  |              |                            |
| Health & hunger                       |                  |              |                            |
| Enchanting                            |                  |              |                            |
| Recipes                               |                  |              |                            |
| Nether                                |                  |              |                            |
| The End                               |                  |              |                            |
| Blocks                                |                  |              |                            |
| Item frames, paintings & armor stands |                  |              |                            |
| Enchantments                          |                  |              |                            |
| Weather                               |                  |              |                            |
| Fishing                               |                  |              |                            |
| Projectiles                           |                  |              |                            |
| Vehicles                              |                  |              |                            |
| Block entities                        |                  |              |                            |
| Villagers & trading                   |                  |              |                            |
| Mobs                                  |                  |              |                            |
| Advancements & statistics             |                  |              |                            |
| Scoreboards & teams                   |                  |              |                            |
| Whitelist & bans                      |                  |              |                            |
| Items                                 |                  |              |                            |

<!-- End of what roadmap.py writes. -->

Block by block: [docs/blocks-roadmap.md](docs/blocks-roadmap.md). The areas in progress, with what is missing in each: the
[website's roadmap](https://imhirou.github.io/Elaine/roadmap.html).

**Non-goals:** Bukkit/Paper plugins, Bedrock, client mods, several client versions at once,
gameplay changes (that is a plugin's job).

## Getting started

An x86-64 processor with AVX2 and AES-NI.

### Linux

Linux 6.0+, GCC 15+ or a recent Clang.

```sh
git clone https://github.com/ImHirou/elaine
cd elaine
./install.sh                                # packages, Mojang's jar, generated tables, build
build/release/elaine --online-mode=false    # join localhost with a 26.3 client
```

### Windows

Windows 10+. `install.ps1` installs MSYS2 and a JDK if they are missing.

```powershell
git clone https://github.com/ImHirou/elaine
cd elaine
powershell -ExecutionPolicy Bypass -File install.ps1
build\release\elaine.exe --online-mode=false
```

Both scripts download Mojang's server jar under [Mojang's terms](https://aka.ms/MinecraftEULA);
the protocol tables are generated from it and are not in this repository.

- Any `server.properties` key works as `--key=value`.
- The world is kept in `./world`; a vanilla world put there is imported.
- Stdin is the console: `op <name>` makes the first operator.
- Tests: `ctest --preset release`.

## License

[GPL-3.0-or-later](LICENSE). Plugins that use only the plugin interface may carry any licence:
[PLUGIN-EXCEPTION](PLUGIN-EXCEPTION).

This repository holds none of Minecraft's code, data or assets. "Minecraft" is a trademark of
Mojang Synergies AB.

## AI

As you can see in the Contributors list, much of this project was written with AI. But I test
every feature by hand, and I will always answer issues, pull requests and any other feedback myself.
