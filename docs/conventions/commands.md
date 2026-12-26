# Commands

One `Registry::add` line per way of writing the command, in the words and the order of
vanilla's class in `net.minecraft.server.commands` (the client reads the tree too); the handler is a
static function of `Game::Commands` (`server/commands/commands.cpp`) and answers only through `Invocation::success`
/ `fail` with `Text::translatable(<vanilla's key>)`. An argument type vanilla has and this server lacks is
a parser in `command_args.cpp` written from its class, error keys and cursors included. What a command
cannot do yet is refused in words of our own, never half done. **A handler is run by one dimension's game on
what is there - and a line may be run by several** (`dimensions.md`, "Commands"; `server/commands/errands.cpp`): whom a
selector names may be in any dimension, so a handler takes its targets only from `Commands::entities`, `players`,
`entity`, `one_player` (those of them that are here, as slots) and `self`; reads somebody it is not about - a
destination, what somebody is turned to face - with `Commands::entity_read` (a `cmd::Named`: where it stands, how it
is turned, what it is called, wherever it is), and an argument that is only read is entered by its name in
`Game::selectors_of`; says "did it to N" through `Commands::feedback(in, count, single, multiple(n), failed)` and in
no other way (one sentence for all the games that ran the line: a sentence built by hand counts one dimension);
asks the size of a selector's whole list, not of its own slots, where that decides what is said; and reads the
command's level from `in.source.dimension`, never from the game it happens to run in. Its source may be of another
game (`Game::remote`): it is answered through `Invocation` / `command_success` alone, and named by
`Source::shown`. A handler never looks a player up by walking `players_` to speak of the server: who is online is
`players_` and `others_` (`/list`, `/op`).
`/bossbar` (`server/commands/bossbar.cpp`) is about a bar and not about the players it names: its `targets` are such a read
argument, so one game runs the line, whoever they are and wherever, and takes the whole list from `Invocation::named_for`.
So is `/scoreboard` about scores and `/team` about teams: whose, an argument of the type `score_holder(s)` says, and `score_holders()`
(`server/records/score_holders.hpp`) answers. A component that is typed may hold a score: a handler takes it by `Game::Scores::resolved`, not
by its tag (`records.md`, "A score in a text").
`/item ... from` reads more of whom it names than a `cmd::Named` says, and gives it to others: what lies in their slots comes with the
answer (`Named::stacks`), the game that has the line puts it together - a block's too, and through the modifier - and sends it with the
line (`Errand::stacks`, `Invocation::stacks`; `Game::line_stacks`), so that everybody is given the same and what is wrong with it is said
once. Where "nobody was counted" is two failures (nobody has the slot, nobody took it), the second sum of `feedback` tells them apart
(`amount`, `none`).
Where the order of the players shows - `/list`, a selector that is not bound to one
level (`@a`: `Game::select`) - it is `PlayerList.players`': the order they joined in, who came back from death
last (`Player::listed_ns`, never the rows' order, which a player that leaves changes). One thing a selector does not name:
the parts of a dragon, each of which is a target beside it to vanilla where the selector has a box (`end.md`, "Left out"). Extend
`tools/vanilla/command_probe.py`
with the new command's cases and compare with the vanilla server before it is called done.

**A slot by its number** - `Entity.getSlot`, `Container.getSlot` - is `Game::Slots` (`server/items/slots.hpp`) and nothing else: whose it
is, what lies in it, and all that setting it sets off, a refusal among it. A class of mob with stacks of its own enters them by its hook
(`ClassHooks::slots`: its slots from 300 on), any other class of entity or of block entity that has slots is a case in `slots.cpp`. Their
names are `item/slot_range.hpp`; which of them a line means, and what is put into them, `server/items/slot_source.hpp`. **A loot modifier
or a condition that somebody types** is read by `server/items/item_modifier.cpp`, which refuses by its name what it has no case for: a
new case is written from its class, with a line in `tests/unit/item_command_test.cpp` and one in the probe's `item` part. What such a
value nests is looked at once for each level (a line is read again for every letter of it: `command_suggestion`), no deeper than
`resource_or_id` lets it; and what it may cost to carry out is known, and refused, before anything is done (`ItemModifier::rounds`,
`item::kMaxPatchBytes` while a stack is put together, `Slots::kMostPacked`).

**What a node suggests from a list the game has** - who is banned, who is no operator yet - is `<targets:profile=@banned>`: the word behind
the '@' is what `Game::ask_server` is asked by (`Registry::Asked::list`; `Game::Gate::suggest`), and each text is held against what is typed
as `SharedSuggestionProvider.suggest` does. **A command that names somebody who may not be here** takes a `profile` and asks
`Game::Gate::profiles`, never the roster (`access.md`, "Names").

**A node that asks for more than its command does** (`ArgumentBuilder.requires` further along a line) is written with the level in front:
`random value <range:int_range> [@2<sequence:identifier=@random_sequences>]`. Whoever has less has no such node: it is not read, not
suggested, not in the tree they are sent. Two lines that share the node say the same level, or one of them none behind the other; else it is an
error at the start.

**A node that goes on elsewhere** (Brigadier's `redirect`) is `Registry::alias` for another word of a command
(`tp`) and `Registry::redirect` for a line that continues at another node: `execute run` at the root, `execute in
<dimension>` at `execute` (`cmd::Chain` says which). What such a node does to the source is done in
`Game::read_line`, before the command behind it runs and in the order of the line - a handler is given the nodes
behind the last of them, and a `cmd::Source` whose `dimension` may be another than its game's: then the line is
sent to that dimension's game and run there (`Errand::kRun`) - but for the handlers `Game::reaches_across` lists,
which do something of their own with a level that is not theirs (`/teleport` sends its targets there). The rest of
`/execute` is entered the same way when it is built; until then `read_line` says of each part that it is not here.

The website lists which of vanilla's commands exist (`site/commands.html`, from `site/data.js`): after adding one, run
`python3 tools/mcgen/roadmap.py`, which reads the first word of every `r.add(...)` and `r.alias(...)` in
`commands.cpp` - `tools/ci/checks.sh` fails on a list that is stale. (`/execute` is there in part - `r.redirect` -
and the list, which knows done and not done, does not have it.)

Who runs a line is a `cmd::Source`; what it is told is `Game::command_success` / `command_failure`, which follow
`CommandSourceStack.sendSuccess` / `sendFailure` and the game rules they ask (`send_command_feedback`,
`command_block_output`, `log_admin_commands`) - or `Game::command_message`, `sendSystemMessage`, which asks none
(`/version`). A source that is a command block (`Source::block` and where it stands)
has what it is told written into the block's `LastOutput` (server/blocks/command_blocks.cpp); a `silent` source is told
nothing (`CommandSource.NULL`); one with a `listener` is the remote console, which is told all of it in one piece when the last copy of its
source has gone (`remote-console.md`): **a `cmd::Source` is kept for as long as it may still be told something, and no longer.** One without a player is the console's, or - `was_player` - of somebody
who has left since: that is told where the console is, and the operators read of it as of any player's. `Game::run_command` returns whether the line succeeded: a handler that called
`Invocation::fail` did not (vanilla's CommandSyntaxException) - a command block counts that; a line that was held
or sent on for another dimension has not succeeded yet when it returns, and is counted as none. **A game rule** is a row of
`kGameRules` (`server/game_rules.hpp`: its name, its `Setting`, what it may be and is made as), a field of `Game` in the same place of
`Game::kRuleFields`, and - where a change of it does something at once - a line of `Game::put_game_rule`; there is one handler for all -
and the screen of an operator's client, which asks for all of them and sets some, goes by the same rows (`send_game_rules`, `on_set_game_rules`).
Whoever goes by a rule reads its field (`g.mob_griefing_`): every dimension's game has its own copy. It is entered together with
everything vanilla asks it for: a rule that is told and does nothing is worse than none. What somebody has set is kept in `world.json`
and stands over `server.properties`, which says what a rule is until then (a key of ours for those the tests want otherwise:
`respawn-radius`, `advance-time`...). What a client is told of a rule as it changes and no level tells it is a case of `Game::tell_game_rule`, which
whoever was between two games then hears as well (`say_to`). Who reads a rule in vanilla is not to be guessed: every class of the jar whose constant pool
names the field `GameRules.X` is - and a method that asks for it may have callers of its own (`Player.getBaseExperienceReward`: the
death, and the catalyst that hears of it).

**What a handler returns** is what `.executes` returns in vanilla - `execute store result` writes it, `return run` hands
it on -, not "how many", though that is most of it. Held to the jar for every command that is here (2026-12-26).
`CommandResponseTracker.sendFeedback` returns the sum of what was tracked and not how many were: the items `/clear` took,
the advancements that changed, the recipes, a score that was set times those it was set for. A switch, a name, a colour of
a team, a bar or an objective returns nought and has succeeded. Of a line that is run by several games the result is the
sum of what each returns: there is no command with targets in several dimensions of which it is anything else. A handler
that answers later than it runs (`/locate structure`, whose search is a worker's) has no result to return: where one is
asked for (`Invocation::wanted`, set by who runs the line) it does its work at once.

## /tag, /enchant, /random, /spreadplayers, /fetchprofile, /stopwatch

A file each in `server/commands/`, over one header, `assorted.hpp` (`Game::Assorted`), which also has what waits of them.

- **Tags** are `entity::Cold::tags`, written by `Assorted::add_tag` / `remove_tag` alone (1024 at the most, as vanilla; 256 KiB together, which
  is this server's); a player's are in its file and cross with it. `tag ... list` reads whom it names, so they come with the answer of the
  other games (`Named::tags`) and one game says it all. Vanilla's `list` counts who has any: of nobody it says "the 0 entities", never a name.
- **`/enchant`** changes the stack where it lies (`Slots::OfEntity::changed_within`): nothing is heard, whoever sees it is told with the next tick.
- **Sequences** are `Shared::Held::sequence`, begun by `Shared::begun` from the world's defaults (`SequenceSeeds`: what `random reset * <seed>` sets),
  both in `world.json`. No reference to one is kept over anything that may run a command.
- **`/spreadplayers`**: the arithmetic is `spread.hpp`'s, which knows no world and can stop anywhere; whoever changes it runs `SmallSpread.*`. The
  line is run by the game of its level, reads its targets, puts there who is here, and sends the others by a line of its own (`tp <uuid> ...`). Done
  at once if every chunk it asks about is in the world and it is not too much for a tick; else it waits (`Assorted::Waits`, tended where the
  console's lines are run) for a minute at the most. All of these lines together have two milliseconds of a tick, by the clock
  (`kNsATick`), those that are begun among them; sixteen wait in a dimension, and the next is refused before it costs anything. One that has
  waited looks at its ground once more before anybody is sent.
- **`/fetchprofile`** asks `Shared::profiles()` (`server/profiles.hpp`: a thread each for the session and the profile server, made with the first
  question, ten minutes and 256 answers kept, one question for whoever is asked for however many want to know) and returns 1, as vanilla; the answer is looked for once a loop while one is waited for.
- **Stopwatches** (`stopwatches.hpp`) go by the clock, behind a mutex of their own; how long each has run is in `world.json`.

What comes later than its line is told through `Assorted::answer`, which finds a player who has gone to another dimension meanwhile; what still
waits when the server stops is said to be not done (`Assorted::stop`). Where they
differ from vanilla: a spread over chunks that are not there, or of very many, is answered later and counts as no success for a command block or a
`store`, and is given up as too crowded after a minute, or after 1024 chunks and eight for each place (vanilla stands still, for as long as it takes);
suggestions of tags are those of this dimension; what Mojang could not be asked is asked again after five seconds (vanilla remembers "nobody" for ten minutes).

Compared by `compare.py records_probe -k small`; scenarios `small_*`; units `Small*`.

**The commands of the land** (`Game::Land`: `server/commands/land.hpp` says which file has which class of vanilla's). What they share is
there, and a new command that names a place asks it there:
- *Is the place there?* `Land::loaded_block` is `getLoadedBlockPos` (an argument), `placed_at` that or where the source is, `chunks_there`
  `hasChunksAt` over a box. In vanilla a chunk that is loaded ticks or can; here one that is on its way out does not: `open_chunks`
  (`Dimension::ticking`) before the first block of it is set. How many blocks one line may change is `max_block_modifications_`, for all of them.
- *Two dimensions* (`/clone from .. to ..`): each step is a function that works on one game, run by `Land::in_game` - here, or by the other
  dimension's game while this one waits. What goes over is states, tags and ticks: never a stack, never a row of somebody's world. Its answer
  is asked at every step - the other game may stop or stand between two -, and nothing is taken away before what it becomes is there.
- `/clone` keeps vanilla's order, which shows: whole blocks, then those with a block entity, then the rest; a barrier everywhere first, from the
  last to the first; block entities filled when all blocks stand; then the neighbours; the scheduled ticks last (`Dimension::copy_ticks`, `paste_ticks`).
- `/fillbiome` changes a chunk through `Dimension::refill_biomes` and nothing else does: whatever is known of a chunk by its biomes (is it cold
  somewhere, what may spawn) is asked again behind it, and `Game::resend_biomes` tells who has the chunk.
- `/forceload`: `Game::force_chunk` is the one way a chunk is forced or is not (`ForcedChunks`: for every chunk in reach of a forced one, how many hold
  it and for what - asked by `ticketed`, `simulate_adopted`; empty, it costs a test). A chunk that is forced is there when the line is over.
  Beside it blocks tick and no entity does: who asks whether an entity ticks where it is asks `Chunk::entity_ticking`, never `ticking` alone
  (`Chunk::still`, kept by `note_still`; the same holds of what is only there because saving is off).
- `/place`: what world generation places goes through `Game::live_run_whole` (`world-generation.md`, "In a world that is there"), a template
  through `Game::Structures::place` (`server/structures.hpp`), block by block as `StructureTemplate.placeInWorld` does - for whatever else has
  a template to place in a world somebody lives in.
- `/place` may be told any place (`execute positioned`): `Land::placed_at` refuses what is beyond the world, `near_world` holds the height for whoever looks for ground from there.
- `/save-all` is a word that goes round: the game it is typed in, the hub, every game (`begin_saves`, `tend_saves`), the hub, and back. No game waits for a disk; "Saved the
  game" is said when the last is done, some loops after "Saving the game (this may take a moment!)". With `flush` that is when all that was handed over by then is synced: the
  chunks that are loaded, those that have left and waited for others of their region (`ChunkStore::flush` / `flushed`), a level's own files, the hub's (`Files::written` / `settled`) -
  each asked by a number it was given, so that what is written behind it holds nobody up. Each save is a thing of its own (`Saves::One`, `Hub::Saving`): two at once are answered
  each. What cannot be written is said at once, for that save alone (`failures` grew), and kept to be tried again: by itself, or with the next (`Files::retry`). A server that is
  paused loops for it (`Game::unsettled` asks `saving()`); one that only reads its world refuses it.
- `/save-off` is `Game::autosave_`: whatever writes a level's own files on a schedule asks `writes_level()` (`save_time`, `tend_chunks`, `save_fight`), and a new such file must too. The maps are the
  server's and are written as ever, and so are players: no file of theirs waits for a chunk then (`vehicle_let_go`).
Held to vanilla by `records_probe.py -k land` (`record_steps/land.py`); what a line does to who looks on, over a restart, in two dimensions: `tests/integration/scenarios/land.py`.
