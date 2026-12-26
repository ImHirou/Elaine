# Options of this server's own: elaine.json

`server.properties` is vanilla's, with its keys and their meaning. What this server can do that vanilla has no word for stands in a file of
its own beside it, `elaine.json`: mostly, what it can leave out.

- The file is written at the first start, with every option at its default. One that is there is never changed: an option that a newer
  version brings goes by its default until you add it.
- `--options=<path>` names another file. Each option can be said on the command line too, by its path: `--dimensions.nether=false`; that
  stands over the file. (Not a secret: every user of the machine can read the command line of a program that runs.)
- A new one can be read by its owner alone. One that you have made yourself, with a secret in it, should be like that too.
- It is read once, at the start.
- A value that cannot be stops the start, and the log says which and what it may be. A name there is no option of is a warning.
- Comments (`//`, `/* */`) and a comma behind the last entry are taken.

**What is not here**: whatever a game rule does - the weather, the time of day, mobs that spawn, raids, phantoms, random ticks: `/gamerule`,
which the world keeps - and whatever `server.properties` has a key for.

**What is switched off costs nothing**: no thread, no memory for each player, nothing in a tick. The default is vanilla, whole.

## dimensions

| Option | Default | What it does |
|---|---|---|
| `dimensions.nether` | `true` | The nether. Without it there is no such dimension: portals do not light, no command knows it, and its thread and its memory are saved. |
| `dimensions.end` | `true` | The end, likewise: an end portal leads nowhere. |

What a world has kept of a dimension that is switched off stays on the disk as it is, and is there again when it is switched on. A player who
was saved there comes back at the world's spawn.

## players

| Option | Default | What it does |
|---|---|---|
| `players.statistics` | `true` | What each player has done, counted: the statistics screen, and the objectives of a scoreboard that count by it. |
| `players.advancements` | `true` | Advancements: their screen, the notes in the corner, the lines in the chat, what they give. |
| `players.recipe_book` | `true` | The recipe book: which recipes a player knows, and laying one into the grid by a click. |

What a player's file has of these is kept while they are off.

## proxy

Who stands in front of the server and says for whom it speaks. With a mode on, `online-mode` has to be `false` in `server.properties`: the proxy asks
Mojang who somebody is, and this server believes the proxy - and nobody else.

| Option | Default | What it does |
|---|---|---|
| `proxy.mode` | `"none"` | How the proxy says who comes: `"velocity"` (Velocity's "modern" forwarding, signed with a secret), `"bungeecord"` (BungeeCord's, which has no proof in it: only `proxy.trusted` may connect), `"bungeeguard"` (the same with a token), or `"none"`. |
| `proxy.online_mode` | `true` | Whether the proxy itself is in online mode. If it is not, say so: then a name in a command is not looked up at Mojang, and clients are told that they are on an offline server. |
| `proxy.secret` | `""` | Velocity's secret, for the modes `velocity` and `bungeeguard`. Not on the command line, where others can read it. |
| `proxy.secret_file` | `""` | ...or, better, the file that has it: Velocity's own `forwarding.secret`, or a copy of it. One of the two. |
| `proxy.tokens` | `[]` | BungeeGuard's tokens, for the mode `bungeeguard`: any of them is taken, and so is the secret, where there is one. Not on the command line either. |
| `proxy.trusted` | `["127.0.0.0/8", "::1"]` | The addresses and nets that are believed without proof: BungeeCord's machine (mode `bungeecord`), and whoever sends the header of `proxy.haproxy`. |
| `proxy.haproxy` | `false` | Every connection begins with HAProxy's PROXY header (version 1 or 2), which says the player's address. From `proxy.trusted` alone; whoever comes without one is closed, a status ping too. It says nothing of who somebody is: it goes with any mode, and with `online-mode=true`. |

What is wrong here stops the start, and the log says what: a secret or a token in a mode that would not ask for it, too. A secret is never in the log.

**Use `velocity` or `bungeeguard` if you can**: they have a proof. Whatever the mode, let nobody but the proxy reach the port (`server-ip`, a firewall).

**Velocity.** In `velocity.toml`:

```toml
player-info-forwarding-mode = "modern"
forwarding-secret-file = "forwarding.secret"
```

and here `online-mode=false` in `server.properties` and

```json
"proxy": { "mode": "velocity", "secret_file": "/srv/velocity/forwarding.secret" }
```

**BungeeGuard**, a plugin for BungeeCord: `ip_forward: true` in the proxy's `config.yml`, and here `online-mode=false` and the token that the plugin has:

```json
"proxy": { "mode": "bungeeguard", "tokens": ["the token"] }
```

Velocity has a mode of that name, without the plugin - `player-info-forwarding-mode = "bungeeguard"` -, whose token is its secret:

```json
"proxy": { "mode": "bungeeguard", "secret_file": "/srv/velocity/forwarding.secret" }
```

**BungeeCord** alone (and Velocity's `"legacy"`): `ip_forward: true` in its `config.yml`; here `online-mode=false` and

```json
"proxy": { "mode": "bungeecord", "trusted": ["10.0.0.5"] }
```

with the address the proxy has. There is no proof in this mode: **whoever can connect from a trusted address can be any player, and any operator.** So

- **every** proxy in `trusted` has `ip_forward: true` *before* this server listens. BungeeCord's default is `false`, and then it hands on what a player wrote
  himself: who he likes to be;
- the default of `trusted` is this machine, with every user and every program on it. If a tunnel (ssh, ngrok, playit) or Docker's userland proxy brings
  connections in, strangers come from there too: name the proxy's own address, or use one of the modes above.

**HAProxy**, in front of the server or of one of the above. In its `backend`:

```
server lobby 10.0.0.9:25565 send-proxy-v2 check
```

and here

```json
"proxy": { "haproxy": true, "trusted": ["10.0.0.4"] }
```
