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

**A node that goes on elsewhere** (Brigadier's `redirect`) is `Registry::alias` for another word of a command
(`tp`) and `Registry::redirect` for a line that continues at another node: `execute run` at the root, `execute in
<dimension>` at `execute` (`cmd::Chain` says which). What such a node does to the source is done in
`Game::read_line`, before the command behind it runs and in the order of the line - a handler is given the nodes
behind the last of them, and a `cmd::Source` whose `dimension` may be another than its game's: then the line is
sent to that dimension's game and run there (`Errand::kRun`) - but for the handlers `Game::reaches_across` lists,
which do something of their own with a level that is not theirs (`/teleport` sends its targets there). The rest of
`/execute` is entered the same way when it is built; until then `read_line` says of each part that it is not here.

**What a command shows** - `/title`, `/posteffect`, `/dialog`, `/particle` (`server/commands/shown.hpp`; a file each). The first three do
something to one player after another: a `Shown::Deed` says what is done to each and what is said of one and of many, and
`Commands::show` carries it out on those who are here; a new command that shows something to its targets is another Deed. A
particle is of one level: `viewers` is read, not acted on (`selectors_of`), and the game of the line's level alone asks who of them is
near. What is the same for all of them is encoded once (`Shown::send_same`).
- **A particle with its options** is `server/save/particle_tags.*`, for the argument, a cloud's tag and whatever comes: `read_particle_options`
  has a case for each class of options there is (`gen_effects.PARTICLE_OPTIONS`: a class that is new stops the generator), and a packet
  takes it ready-made (`cb::LevelParticles::made`).
- **A dialog** is `item/dialog.*`, both ways at once as `text::transcode` is a component's: `dialog_from_nbt` where a `Holder<Dialog>`
  stands (a click event's, by `text::set_dialogs`), `inline_dialog_from_nbt` where one is written out. A field is written in the order of
  its codec's `group()`, "type" last, and one that is as its default is left out: `nbt::write_map_order` makes vanilla's bytes of that. A
  new type, body, input or action is a case there, with a line in `tests/unit/commands/show_test.cpp` and one in the probe.
- **A player's post effects** are changed by the command alone and told by `send_post_effects`: whole, with the tick they changed in, and
  to whoever joins, comes back or is in a new level, though there be none.
- What a client makes of a dialog's button that runs a command, and of a click in a text, is `chat_command`, with its player's rights
  (`ClientPacketListener.sendUnattendedCommand`): at once where the line is in order; when the player has said yes, where it cannot be
  read, or not without permissions (`FLAG_RESTRICTED` in the tree); and never where it has a message argument (`/msg`, `/say`, `/me`): that
  would have to be signed, so the player is offered it for the chat box. A `run_command` on a **sign** is another matter: the server
  runs it, as a game master. A `custom` button is `custom_click_action`, which `server/custom_click.hpp` reads as vanilla bounds it and
  nobody acts on: it is there for plugins.
- **What a client makes or counts by has an end here**, where vanilla has none: `columns` of a dialog (`kMostColumns`), the particles of a line
  (`kMostParticles`), the water of a geyser (`kMostWater`) - far above what anybody uses, and refused in words of our own. Whoever writes
  such a thing shows it to somebody else: a new number is looked up in the client's jar first.
- What is wrong with a particle or a dialog is said in words of our own behind vanilla's key; DataFixerUpper's are not ours to repeat.
- Compared by `records_probe.py -k show_` (`tools/vanilla/record_steps/show.py`).

The website lists which of vanilla's commands exist (`site/commands.html`, from `site/data.js`): after adding one, run
`python3 tools/mcgen/roadmap.py`, which reads the first word of every `r.add(...)` and `r.alias(...)` in
`commands.cpp` - `tools/ci/checks.sh` fails on a list that is stale. (`/execute` is there in part - `r.redirect` -
and the list, which knows done and not done, does not have it.)

Who runs a line is a `cmd::Source`; what it is told is `Game::command_success` / `command_failure`, which follow
`CommandSourceStack.sendSuccess` / `sendFailure` and the game rules they ask (`send_command_feedback`,
`command_block_output`, `log_admin_commands`) - or `Game::command_message`, `sendSystemMessage`, which asks none
(`/version`). A source that is a command block (`Source::block` and where it stands)
has what it is told written into the block's `LastOutput` (server/blocks/command_blocks.cpp); a `silent` source is told
nothing (`CommandSource.NULL`). `Game::run_command` returns whether the line succeeded: a handler that called
`Invocation::fail` did not (vanilla's CommandSyntaxException) - a command block counts that; a line that was held
or sent on for another dimension has not succeeded yet when it returns, and is counted as none. **A game rule** is a row of
`kGameRules` (`server/game_rules.hpp`: its name, its `Setting`, what it may be and is made as), a field of `Game` in the same place of
`Game::kRuleFields`, and - where a change of it does something at once - a line of `Game::put_game_rule`; there is one handler for all.
Whoever goes by a rule reads its field (`g.mob_griefing_`): every dimension's game has its own copy. It is entered together with
everything vanilla asks it for: a rule that is told and does nothing is worse than none. What somebody has set is kept in `world.json`
and stands over `server.properties`, which says what a rule is until then.
