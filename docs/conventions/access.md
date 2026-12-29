# Who may come in: the whitelist, the bans, the operators, and names

The server's door. A mistake here lets somebody in who is banned: where vanilla is careless this is closed, and says so below.

## Where things are

| Where | What |
|---|---|
| `src/server/access.hpp`, `access.cpp` | `Access` (the lists, and whether the whitelist is asked), `refusal` (`PlayerList.canPlayerLogin`), `Door`, an `Address`, vanilla's dates, the files read and written |
| `src/server/names.hpp`, `names.cpp` | `Names`: whose a name is (`CachedUserNameToIdResolver`), `usercache.json`, Mojang asked |
| `src/server/commands/access.hpp`, `access.cpp` | `Game::Gate`: `/ban`, `/ban-ip`, `/banlist`, `/pardon`, `/pardon-ip`, `/whitelist`, `/op`, `/deop`, and what each suggests |
| `src/server/login/prelogin.cpp` | The login (below); `Prelogin::may_come_in`: the question, in the login state |
| `src/crypto/session_keys.hpp`, `src/server/login/intent.hpp` | The keys of a connection; what a client says behind the host of its handshake |
| `src/server/hub.cpp` | `on_access`, `reload_whitelist`, `keep_access`: who is put out elsewhere, the files, the door |

## How a login goes

`Prelogin::login` is `ServerLoginPacketListenerImpl`, on the connection's reactor; `Pre::Stage` its states. What each side says, and in
which form - the heart of it, for one byte too early or too late and nobody comes in:

| Server | Client | Deflated | Enciphered |
|---|---|---|---|
| | `hello` | no | no |
| `key`: a salt, "server", its public key | `key`: its own, and an HMAC of everything | no | no |
| (Mojang is asked) `apply_options` 1 | `options_applied` | no | no |
| (the door is asked) `setup_compression`, `login_finished` with option 2 | `login_acknowledged` | no | **from here on** |
| the configuration | | **from here on** | yes |

- An option begins **behind the packet that names it for the one direction, and behind the answer to it for the other**, and between the two the
  server says nothing. So the server switches both directions when it reads the answer (`Reactor::enable_encryption`, `set_compression`).
- Offline, and behind a proxy, the second and the third row are not there. With `network-compression-threshold=-1` there is no
  `setup_compression`, and `login_finished` has option 0.
- **The keys** are `crypto/session_keys.hpp`: X25519, HKDF-SHA256, a key and an IV for each direction, the HMAC that the client has to say, and
  the "serverId" that Mojang is asked by. One public key is shown to all who log in within `key-rotation-period-seconds` (60; 0: each its own).
  RSA is for chat alone.
- **What is refused is told in the form of its moment**: before `options_applied` in the clear (what Mojang says of somebody, too), behind it
  enciphered. `login_acknowledged` too soon switches compression on first and is refused after, for vanilla does it in that order.
- A key that cannot be read does not decode; one of X448, a point of small order, a wrong HMAC are "Protocol error".
- **Mojang says whose name it is by a UUID and properties**; the name stays the one that was said, whatever the answer calls it (authlib,
  `hasJoinedServer`). Whom `Reactor::lookup` does not find any more, for they have gone or were told to, its answer is nobody's.
- **Every request to Mojang** - this one, names, profiles, the keys for chat - says which version of the game asks (`http::version_header`:
  `X-Client-Version`, new with 26.4's authlib), and nothing of who asks or on what machine. `run.py`'s Mojang answers nobody who says less, or more.

**Before that, the handshake** (`server/login/intent.hpp`): the host may have properties behind it, `host?_id=lobby&key=value` (which a
player types so, or as `lobby@host`: the client's `ServerAddress.parseString`). With
`allowed-connection-ids` who names none of those ids is closed without a word, a status ping too (`DedicatedServer.acceptsConnection`).
That is no proof of anything: whoever knows an id says it. `status-contact-details` is the status's `contact`.

## Whose it is

- **The lists are the hub's**, as `ops.json` was, and **each game has a copy** (`Game::access_`): what a command answers from and writes
  first. A change is a setting (`setting.hpp`: `kBanned`, `kBannedIp`, `kWhitelisted`, `kUseWhitelist`), each entry by its own key, so two
  games that ban in one loop have banned both. `Access::apply` is the one place that does what a word says, in the hub and in every game.
- **A reactor reads the `Door`**: the lists and the operators whole, as the hub had them at the end of the pass that changed them - a
  `shared_ptr` to what is never written again, behind a mutex that a login takes once and a change once. No packet of play comes near it.
- **The hub asks once more** as a join reaches it and as it is given its seat (vanilla: `handleConfigurationFinished`): a login lasts as long as
  its client likes, and a ban may come between. So the door may be a moment behind and nobody gets in by it.
- **Names** are the server's one, behind a mutex of their own beside `server::Shared`: a command needs the answer in the tick it is typed.
  Commands and joins alone ask it - nothing that ticks may.

## At the door

`canPlayerLogin`'s order, and its words: banned, not on the whitelist, banned by address, full. An operator passes the whitelist and nothing
else of it. `refusal` is the first three; the fourth is whoever's who counts (the reactor: who is online; the hub: with those on their way).
Vanilla tells it while the login is one - `login_disconnect`, JSON - and so is it here: `Refusal::json`; `text()` is the same for a connection
that is past that.

**Behind a proxy** (`proxies.md`) who somebody is, and the address, are what the proxy says and is believed in: `may_come_in` is asked behind that,
and "online mode" on this page is `Settings::authenticates()`.

**Seats**: `bypassesPlayerLimit` stands in `ops.json` alone (`/op` gives none), so how many may pass a full server is known at the start:
`Settings::spare_seats`, and `Settings::seats()` is what everything that has a row a seat is made with. `max_players` is what is told and
counted against.

## Changing a list

One function, `Game::Gate::put` / `take` (`access_.apply`, then `tell_hub`), or for the whitelist its two lines. What follows from it:

- **Who is put out** is told so at once and leaves the world as the tick comes to its connection (`Game::kick`, `let_go`; since 26.4 vanilla
  has it so): the rest of that tick's lines find it there, and "left the game" comes behind their answers. The command's game disconnects its
  own players behind the answer, as in vanilla; the hub everyone the roster has, wherever
  each is by then, itself on its way between two games or not yet arrived (`Hub::kick`). Whoever is gone already is nobody's.
- `kickUnlistedPlayers` (`enforce-whitelist`) is asked where vanilla asks it - `on`, `remove`, `reload`, `/deop` - and asks the list alone: an
  operator who is not on it is put out, and may come back.
- **A line of these is run by one game**: a selector in a `profile` argument is read and acted on nowhere (`selectors_of`), so `@a` is
  everybody online in every dimension, and one game says what was done.
- **The files** are written by a worker, once a pass at the most, and vanilla reads them: `whitelist.json`, `banned-players.json`,
  `banned-ips.json`, `usercache.json`, beside `ops.json` (`ops-file` says where). An entry that has run out is not there, and not written.

`/whitelist reload` is the hub's to do: a worker reads, what was changed meanwhile is done to what was read, and every game is given the
list whole (`kWhitelist`, always, where there is no file too; a game keeps what it has changed itself and not heard back of:
`Game::hear_whitelist`). Between the reload and that answer **nobody is put out by the list of before**: a game leaves it to the hub
(`Game::whitelist_is_old_`), the hub does it when it has read (`keep_access`). The hub passes the word of a reload on before it reads, so a
list that comes behind that word is the one that was asked for.

## Files somebody has been at

- A list of **bans** that is there and cannot be read - half of one, no JSON, no right to it: **the server does not start**. (Vanilla: a
  `JsonParseException` nobody catches; one that may not be opened it warns of and goes on, which is not done here.)
- A **whitelist** or `ops.json` that cannot be read is empty, which lets nobody in, and the log says so (`loadWhiteList`, `loadOps`). It is not
  written over: it is moved to `<name>.unreadable` first. A reload leaves what stood before the mistake, as vanilla's does.
- A byte order mark in front is skipped, as Gson does, and a byte that is no UTF-8 is U+FFFD, as `Files.newReader` has it (`file_text`): a
  file saved by Notepad is a list. A list of bans of no bytes at all is an empty one, as in vanilla, and the log warns of it.
- An entry without a UUID and a name is left out; a date that is none is "for ever" where a ban ends, and now where it began.

## `/whitelist on`, and the next start

Vanilla writes `white-list` into `server.properties`. This server writes none, and a whitelist that is off again after a restart is an open
door: so `access.json` keeps what was said last, and what the setting was then - `{"white-list": true, "over": false}`. It stands over the
setting for as long as that is what it was. Whoever changes `white-list` in `server.properties` afterwards has the last word, as in vanilla,
where both write one line - **and has it for good**: a start that finds the setting changed writes the file anew (`Access::door_is_old`), or
the command would speak again when the setting is changed back. One that cannot be read is a whitelist that is on.

The default is one word, `Settings::white_list`; `run.py` and every tool that starts this server say `--white-list=false` themselves.

## Names

`GameProfileArgument`: `@...` is players by a selector; anything else is a name, a UUID too - and as a name that is nobody's (vanilla's; its
own examples have one). `Gate::known` is asked first: the cache (whoever has joined is in it, by any case of the name), who is online.

- **Online mode**: a name that is not known is Mojang's (`profile-server`, `/users/profiles/minecraft/<name>`: the name, and nothing else).
  Vanilla's server stands still for the answer. Here the line is held (`Held::question`, before its selectors are looked at) and run when it
  is there; everything else goes on. "Lines that wait", below. An answer that has another name in it than was asked for is none.
- **Offline mode**: a name is its own profile, as it is written; one that is on a list is that entry's, by any case.
- A test asks nobody: `run.py` gives every server a `profile-server` that refuses, and a scenario about names its own.

## Lines that wait

- **They keep their order.** While one of the eight commands waits in a game for Mojang, every other of
  the eight that is typed there, by whomever, waits behind it (`Gate::in_turn`, `Game::waits_its_turn`), one about an address or a list too; they are
  run in the order they came (`Game::run_held`). Other commands go on, `/stop` and `/kick` among them. One name is asked for once, however many lines name it.
- **Between two dimensions there is no order**: each game has its own row, so `/op Bob` typed in the nether, which waits, and `/deop Bob`
  typed behind it on the console (the overworld's) may end with an operator. Every copy of the lists still ends the same: as the hub heard it.
- **Rights are asked again** when a line that waited is run (`Gate::still_may`): it has the lower of the level it was typed with and the one its
  player has now by `ops.json` - with none left it is no command, as if typed behind the `/deop`. One whose player has only gone is done (vanilla
  has done it before anybody can go), and what it answers goes where the console's does: to the log, and to the operators under that player's name (one that is in another dimension by
  then is told there). It is not done if its player is banned, by profile or by address, or has gone and is no operator any more. The log says each. The console stays
  what it is; a command block's level is below all of these.
- **A player has eight waiting at the most**, the console a thousand; the next is refused, and says so. (Mojang has ten seconds for each name and is
  asked two at a time: what one operator types can hold up another's `/ban` for forty seconds, not for ever.)
- **The server stops** (`Game::run_last_lines`, as a game leaves its loop, ahead of its last word to the hub): what waits, and what is in its mail,
  is done in order if whom it names is known by then - in the cache, online, an address. Nobody waits for Mojang any more: every other line
  is in the log, whole, as not done, and its player is told. A request that is under way is given up within a second (libcurl's; WinHTTP's is not).

## Where this differs from vanilla

- A line that waits for Mojang is not done if its player is banned or loses its rights before the answer, nor at a stop (above). Vanilla stands
  still, and has done it.

- **An IPv6 address that is banned stays out.** `IpBanList.getIpFromAddress` cuts what `SocketAddress.toString` says at its
  first colon - "[2001:db8:0:0:0:0:0:1]:1234", as a JVM writes it since Java 14 (known of it, not run here) - and looks for "[2001". Addresses are compared as sixteen bytes here, an IPv4 one as the IPv6 one that stands for it.
  (`/ban-ip` and `/pardon-ip` take a `word`, in which there is no colon: such an address is banned by its player's name, and pardoned in the file.)
- **A ban that has run out is over.** Vanilla throws at the first login behind it (`isBanned` finds what `get` has just thrown away), and until then
  `/ban` finds the player banned already and `/banlist` lists it.
- Offline, vanilla asks Mojang too, and where Mojang knows nobody takes the name in small letters: `/ban Zoe` bans "zoe". Here it bans Zoe.
- `white-list` is off where nothing says otherwise; vanilla's default is on.
- A public key is read only as every client writes it (44 bytes); Java takes the same key in longer spellings of its DER.
- The ping of clients older than 1.7 has no answer, and so `enable-legacy-status` no meaning.
- Files that are not there are made when there is something to write, not at the start. What somebody typed is kept to 8 KiB.

## Compared by

The login: `compare.py refusal_probe -k login -k handshake` (offline: what comes out of its turn), scenarios `login264_*`, `crypt_*`; unit suites
`SessionKeys` (against what the jar's own classes said), `LoginPackets`, `Intent`. The door:
`compare.py records_probe -k bans -k ban_addresses -k whitelist -k operators` (`record_steps/access.py`); scenarios `access_*`; unit suites
`Access`, `Names`, `HubAccess`. `-k whitelist` has vanilla write its own `server.properties`, and write it back.
