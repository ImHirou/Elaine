# Who may come in: the whitelist, the bans, the operators, and names

The server's door. A mistake here lets somebody in who is banned: where vanilla is careless this is closed, and says so below.

## Where things are

| Where | What |
|---|---|
| `src/server/access.hpp`, `access.cpp` | `Access` (the lists, and whether the whitelist is asked), `refusal` (`PlayerList.canPlayerLogin`), `Door`, an `Address`, vanilla's dates, the files read and written |
| `src/server/names.hpp`, `names.cpp` | `Names`: whose a name is (`CachedUserNameToIdResolver`), `usercache.json`, Mojang asked |
| `src/server/commands/access.hpp`, `access.cpp` | `Game::Gate`: `/ban`, `/ban-ip`, `/banlist`, `/pardon`, `/pardon-ip`, `/whitelist`, `/op`, `/deop`, and what each suggests |
| `src/server/login/prelogin.cpp` | `Prelogin::may_come_in`: the question, in the login state |
| `src/server/hub.cpp` | `on_access`, `reload_whitelist`, `keep_access`: who is put out elsewhere, the files, the door |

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

**Seats**: `bypassesPlayerLimit` stands in `ops.json` alone (`/op` gives none), so how many may pass a full server is known at the start:
`Settings::spare_seats`, and `Settings::seats()` is what everything that has a row a seat is made with. `max_players` is what is told and
counted against.

## Changing a list

One function, `Game::Gate::put` / `take` (`access_.apply`, then `tell_hub`), or for the whitelist its two lines. What follows from it:

- **Who is put out**: the command's game disconnects its own players behind the answer, as in vanilla; the hub everyone the roster has, wherever
  each is by then, itself on its way between two games or not yet arrived (`Hub::kick`). Whoever is gone already is nobody's.
- `kickUnlistedPlayers` (`enforce-whitelist`) is asked where vanilla asks it - `on`, `remove`, `reload`, `/deop` - and asks the list alone: an
  operator who is not on it is put out, and may come back.
- **A line of these is run by one game**: a selector in a `profile` argument is read and acted on nowhere (`selectors_of`), so `@a` is
  everybody online in every dimension, and one game says what was done.
- **The files** are written by a worker, once a pass at the most, and vanilla reads them: `whitelist.json`, `banned-players.json`,
  `banned-ips.json`, `usercache.json`, beside `ops.json` (`ops-file` says where). An entry that has run out is not there, and not written.

`/whitelist reload` is the hub's to do: a worker reads, what was changed meanwhile is done to what was read, and every game is given the
list whole (`kWhitelist`; a game keeps what it has changed itself and not heard back of: `Game::hear_whitelist`).

## Files somebody has been at

- A list of **bans** that is there and cannot be read - half of one, no JSON, no right to it: **the server does not start**. (Vanilla: a
  `JsonParseException` nobody catches; one that may not be opened it warns of and goes on, which is not done here.)
- A **whitelist** or `ops.json` that cannot be read is empty, which lets nobody in, and the log says so (`loadWhiteList`, `loadOps`). It is not
  written over: it is moved to `<name>.unreadable` first. A reload leaves what stood before the mistake, as vanilla's does.
- An entry without a UUID and a name is left out; a date that is none is "for ever" where a ban ends, and now where it began.

## `/whitelist on`, and the next start

Vanilla writes `white-list` into `server.properties`. This server writes none, and a whitelist that is off again after a restart is an open
door: so `access.json` keeps what was said last, and what the setting was then - `{"white-list": true, "over": false}`. It stands over the
setting for as long as that is what it was. Whoever changes `white-list` in `server.properties` afterwards has the last word, as in vanilla,
where both write one line. One that cannot be read is a whitelist that is on.

## Names

`GameProfileArgument`: `@...` is players by a selector; anything else is a name, a UUID too - and as a name that is nobody's (vanilla's; its
own examples have one). `Gate::known` is asked first: the cache (whoever has joined is in it, by any case of the name), who is online.

- **Online mode**: a name that is not known is Mojang's (`profile-server`, `/users/profiles/minecraft/<name>`: the name, and nothing else).
  Vanilla's server stands still for the answer. Here the line is held (`Held::question`, `Gate::ask_who` before its selectors are looked at) and
  run when it is there; everything else goes on, and so may a line that is typed behind it.
- **Offline mode**: a name is its own profile, as it is written; one that is on a list is that entry's, by any case.
- A test asks nobody: `run.py` gives every server a `profile-server` that refuses, and a scenario about names its own.

## Where this differs from vanilla

- **An IPv6 address that is banned stays out.** `IpBanList.getIpFromAddress` cuts what `SocketAddress.toString` says at its
  first colon - "[2001:db8:0:0:0:0:0:1]:1234", as a JVM writes it since Java 14 (known of it, not run here) - and looks for "[2001". Addresses are compared as sixteen bytes here, an IPv4 one as the IPv6 one that stands for it.
  (`/ban-ip` and `/pardon-ip` take a `word`, in which there is no colon: such an address is banned by its player's name, and pardoned in the file.)
- **A ban that has run out is over.** Vanilla throws at the first login behind it (`isBanned` finds what `get` has just thrown away), and until then
  `/ban` finds the player banned already and `/banlist` lists it.
- Offline, vanilla asks Mojang too, and where Mojang knows nobody takes the name in small letters: `/ban Zoe` bans "zoe". Here it bans Zoe.
- `white-list` is off where nothing says otherwise; vanilla 26.3's default is on.
- Files that are not there are made when there is something to write, not at the start. What somebody typed is kept to 8 KiB.

## Compared by

`compare.py records_probe -k bans -k ban_addresses -k whitelist -k operators` (`record_steps/access.py`); scenarios `access_*`; unit suites
`Access`, `Names`, `HubAccess`. `-k whitelist` has vanilla write its own `server.properties`, and write it back.
