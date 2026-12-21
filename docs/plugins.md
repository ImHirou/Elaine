# Lua plugins (planned - design for it now)

Plugins will run on **LuaJIT**, on a game's thread only: one state for each game - a dimension - loaded with the same
scripts (`docs/conventions/dimensions.md`, "Plugins"). Constraints this puts on today's code:

- Game state that plugins will read must be reachable as plain C data: POD structs and SoA arrays behind
  an `extern "C"` API, so LuaJIT FFI can read a column directly instead of making a C call per entity
  (`entity::Columns` is that view of the entity table).
- Entities, players and connections are referred to by generation-checked integer handles, never
  pointers that could dangle inside a script (`entity::Handle`: slot + generation in 53 bits, so it
  survives being a Lua number; two bits of the generation name the handle's dimension,
  `entity::handle_dimension`).
- Hooks must cost nothing when unused: one bit test per event type before any dispatch.
- Never call into Lua from a reactor or worker thread, and never let a Lua error unwind through C++
  frames (we compile without exceptions): every entry goes through `lua_pcall`.
- A plugin's command is registered like the server's own: `Game::commands().add(syntax, level, handler,
  user)` with a C function and a pointer (`server/commands/command.hpp`). The handler reads its arguments by name
  from a `cmd::Invocation` - numbers and strings as they are, entities as handles - so the Lua binding is
  one trampoline; nothing in the tree, the parsers or the `commands` packet knows who registered a node.

- The plugin interface is a legal boundary as well as a technical one: `PLUGIN-EXCEPTION` lets a plugin carry
  any licence as long as it touches the server only through that interface. So the interface is one
  documented thing - the FFI declarations a plugin needs are handed to it by the server, not copied out of
  `src/` - and nothing else of the server is reachable from a script.

- "The tick thread" will be three: `docs/conventions/dimensions.md` (designed, steps 1-2 of 9 built) gives every dimension a
  `Game` and a thread of its own, and a plugin **one LuaJIT state for each**. So nothing written today may assume one
  state, one command registry or one `Game`; a handle is good in its dimension only (and will say which); and what a
  script wants to keep for the whole server goes through the server's mail, never through a value two states share.

Java plugin (Bukkit/Paper) compatibility is explicitly out of scope for now.
