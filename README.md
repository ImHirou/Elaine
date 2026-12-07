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

| ✅ Done                      | 🚧 In progress      | ⬜ Planned            |
| --------------------------- | ------------------- | -------------------- |
| Protocol 26.3               | Blocks (1068/1286)  | Mob AI               |
| Encryption                  | Commands (33)       | Mob spawning         |
| Chunks & light              | Block entities      | Redstone             |
| World saving                | Recipes (1235/1266) | Nether               |
| Anvil worldtype import      | Enchantments        | The End              |
| Physics                     |                     | Weather              |
| Entity tracking             |                     | Projectiles          |
| Inventory                   |                     | Vehicles             |
| Fluids                      |                     | Brewing & enchanting |
| Game modes                  |                     | Advancements         |
| Combat                      |                     | Secure chat          |
| Mob effects                 |                     | Lua plugins          |
| Attributes                  |                     | Proxy support        |
| Day & night                 |                     | Whitelist & bans     |
| Chat                        |                     | RCON                 |
| Windows support             |                     |                      |
| Terrain generation          |                     |                      |
| Structures (48/48)          |                     |                      |
| Loot tables & treasure maps |                     |                      |
| Experience                  |                     |                      |

Block by block: [docs/blocks-roadmap.md](docs/blocks-roadmap.md).

**Non-goals:** Bukkit/Paper plugins, Bedrock, client mods, several client versions at once,
gameplay changes (that is a plugin's job).

## Getting started

Linux 6.0+ on x86-64 (AVX2, AES-NI), GCC 15+ or a recent Clang.

```sh
git clone https://github.com/ImHirou/elaine
cd elaine
./install.sh                                # packages, Mojang's jar, generated tables, build
build/release/elaine --online-mode=false    # join localhost with a 26.3 client
```

`install.sh` downloads Mojang's server jar under [Mojang's terms](https://aka.ms/MinecraftEULA);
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
