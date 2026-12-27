# Plugins (planned: WebAssembly - design for it now)

Plugins will be **WebAssembly modules**, whatever language they were written in. Which runtime carries them, what the interface looks like and
how a plugin is packed is not decided; nothing of it is built. What is decided binds today's code:

- **An instance of a module is a game's**: one for each dimension's `Game`, on that game's thread, and called from no other - never from a
  reactor, a worker or the hub (`docs/conventions/dimensions.md`, "Plugins"). So nothing written today may assume one instance, one command registry
  or one `Game`; and what a plugin wants to keep for the whole server goes through the server's mail, never through a value that two instances share.
- **A module has a linear memory of its own and sees none of the server's.** No pointer of ours means anything to it: what it reads is copied
  into its memory, what it writes is read out of there, and an offset or a length it hands over is a number from outside (bounded before it is used,
  as a packet's is). So game state that plugins will read must be plain data that a copy is enough for: POD structs and SoA arrays, no
  pointers in them (`entity::Columns` is that view of the entity table). A call across the border costs, so what is many is asked for in one call, many rows at once.
- **Entities, players and connections are generation-checked integer handles of 64 bits** (`entity::Handle`: slot and generation; two bits of
  the generation name the handle's dimension, `entity::handle_dimension`), which a module holds as an `i64`. One is good in its dimension only,
  and one whose entity has gone resolves to nothing.
- **Hooks cost nothing when unused**: one bit test per event type before any dispatch, and nothing is put together for one that nobody hears.
- **What goes wrong in a module ends its call, not the server**: a trap is a return value on our side (we compile without exceptions). How one
  that runs for ever is ended is a question to the runtime that is chosen.
- **A plugin's command is registered like the server's own**: `Game::commands().add(syntax, level, handler, user)` with a C function and a
  pointer (`server/commands/command.hpp`). The handler reads its arguments by name from a `cmd::Invocation` - numbers and strings as they are,
  entities as handles - so the binding is one trampoline; nothing in the tree, the parsers or the `commands` packet knows who registered a node.
- **The plugin interface is a legal boundary as well as a technical one**: `PLUGIN-EXCEPTION` lets a plugin carry any licence as long as it touches
  the server only through that interface. So the interface is one documented thing - what a module may import is handed to it by the server, not
  copied out of `src/` - and nothing else of the server is reachable from a module.

What waits for it already: a `custom` click of a text or a dialog (`server/custom_click.hpp`) is read and nobody acts on it, as in vanilla.

Java plugin (Bukkit/Paper) compatibility is explicitly out of scope.
