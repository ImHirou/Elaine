# Commands

One `Registry::add` line per way of writing the command, in the words and the order of
vanilla's class in `net.minecraft.server.commands` (the client reads the tree too); the handler is a
static function of `Game::Commands` (`server/commands/commands.cpp`) and answers only through `Invocation::success`
/ `fail` with `Text::translatable(<vanilla's key>)`. **What it returns is what the lambda behind `.executes` returns**: a command
block, `execute store`, `return run` go by it. An argument type vanilla has and this server lacks is
a parser in `command_args.cpp` written from its class, error keys and cursors included. What a command
cannot do yet is refused in words of our own, never half done.

**A handler is run by one dimension's game on what is there - and a line may be run by several**, one after the other, while all of
them stand still (`command-execution.md`; `server/commands/errands.cpp`): whom a
selector names may be in any dimension, so a handler takes its targets only from `Commands::entities`, `players`,
`entity`, `one_player` (those of them that are here, as slots) and `self`; reads somebody it is not about - a
destination, what somebody is turned to face - with `Commands::entity_read` (a `cmd::Named`: where it stands, how it
is turned, what it is called, wherever it is), and an argument that is only read is entered by its name in
`selectors_of` (`server/commands/kept_lines.cpp`); says "did it to N" through `Commands::feedback(in, count, single, multiple(n), failed)` and in
no other way (one sentence for all the games that ran the line: a sentence built by hand counts one dimension);
asks the size of a selector's whole list, not of its own slots, where that decides what is said (`Commands::given`); and reads the
command's level from `in.source.dimension`, never from the game it happens to run in. A handler never looks a player up by walking
`players_` to speak of the server: who is online is `players_` and `others_` (`/list`, `/op`).
A handler that is about what two dimensions have at once (blocks copied from one into the other) has the other game do its half:
`Game::have(dimension, work, what)` - a function of its own and a struct of plain things, done when it returns; what it had found of its
own world is looked up again behind that.

**Who runs a line, and who is told, are two** (`cmd::Source`, `CommandSourceStack`): `execute as` changes the first alone. A handler asks
`Game::entity_of(in.source)` / `player_of` for who it is (a row; none: nobody, or somewhere else), `Commands::self` where it is about
them (`getEntityOrException`, `getPlayerOrException`, with their errors), `text_name` and `shown_name` for what it is called (`getTextName`,
`getDisplayName`: also of one that is elsewhere, or that this very command has taken away), and says what it has to say by `Invocation` - or by
`command_message` and `command_chat` where vanilla says `sendSystemMessage`, `sendChatMessage`: those go to the player who *runs* it, and only
where that is none to who is told. It never reads who is told out of the source. Where "^" begins and what `facing` turns from is the
source's anchor (`from_eyes`): `Commands::position` and `Game::look_at` ask it.
`/bossbar` (`server/commands/bossbar.cpp`) is about a bar and not about the players it names: its `targets` are such a read
argument, so one game runs the line, whoever they are and wherever, and takes the whole list from `Invocation::named_for`.
So is `/scoreboard` about scores and `/team` about teams: whose, an argument of the type `score_holder(s)` says, and `score_holders()`
(`server/records/score_holders.hpp`) answers. A component that is typed may ask for a score, for whom a selector names or for somebody's data:
a handler takes it by `Game::Scores::resolved`, not by its tag (`records.md`, "A score in a text"; "/data", below).
`/item ... from` reads more of whom it names than a `cmd::Named` says, and gives it to others: what lies in their slots comes with the
answer (`Named::stacks`), the game that has the line puts it together - a block's too, and through the modifier - and sends it with the
line (`StacksThere`, `Invocation::stacks`; `Game::line_stacks`), so that everybody is given the same and what is wrong with it is said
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
names are `item/slot_range.hpp`; which of them a line means, and what is put into them, `server/items/slot_source.hpp`. (26.4: a `limit_slots` counts what comes to it, by itself and anew for each entity; `/item modify` asks empty slots too, and counts them; `override` from no slots at all empties.) **A loot
table, a condition, a modifier or a number that a line names or writes out** is an argument type of `ResourceOrIdArgument`'s (`loot_table`,
`loot_predicate`, `loot_modifier`, `int_provider`, `float_provider`; `parse_loot` in `command_args.cpp`): a name is held against what the packs
and the jar have as it is read (an identifier is looked for first, and may be of digits: a bare `7` or `2.5` is the name of nothing, as in vanilla - a number
is written `+7`, or out), and what is behind it is found when the line runs - by `Game::Tables` (`mining-and-loot.md`, "Tables that are
read while the server runs"). What such a value nests is looked at once for each level (a line is read again for every letter of it:
`command_suggestion`), no deeper than `resource_or_id` lets it; what it costs to carry out is counted down as it is carried out,
for all that a line asks out of one purse (`Tables::Line`, `LootContext::pay`; `mining-and-loot.md`, "What it may cost"), and a line that comes to the
end of it is refused - so what changes slots is tried on copies first (`/item modify`),
as a stack put together stops at `item::kMaxPatchBytes` and what is brought from elsewhere at `Slots::kMostPacked`. **What an item predicate
asks** (`stone[damage=3,count~{min:2}]`) is `item_predicate.cpp`; `ItemArg::test` takes a stack, never an item's number: it may ask for more
than that.

**What a node suggests from a list the game has** - who is banned, who is no operator yet - is `<targets:profile=@banned>`: the word behind
the '@' is what `Game::ask_server` is asked by (`Registry::Asked::list`; `Game::Gate::suggest`), and each text is held against what is typed
as `SuggestionContext.suggest` does - or, of a list written `=@@scheduled`, as `suggestResource` does: which of the two is the jar's to say.
A fixed list (`<rate:float(1,10000)=20>`) goes to the client with the tree, which offers it by itself (`SuggestLiteralString`). **What a client is told
of a node** is `Registry::encode_tree`'s: the argument's type by its number in `minecraft:command_argument_type`, what that type says of itself
(`SerializableArgumentTypes`: the `TYPE` of each class), and who completes it by a number of `minecraft:command_suggestion_type` - a new `cmd::Type` gets its
line there, and in `parse_commands` of the test client. What is of a loot table says what it is checked in (`minecraft:context_key_set`):
`<loot_table:loot_table(fishing)>`, `<provider:float_provider(command_compute_entity)>`; left out it is the usual one (`usual_context`). **A command that names somebody who may not be here** takes a `profile` and asks
`Game::Gate::profiles`, never the roster (`access.md`, "Names").

**What an argument looks up it looks up as it is read** (26.4: `resource`, `resource_or_tag`; `resource_key` and `resource_or_tag_key` are gone): an advancement, a recipe, a structure
or a tag of them, a template pool, an effect or a tag of them - as a biome ever was. What there is none of is an error of the line, behind the name, and never the handler's to say; and so a function that
names one is not there. What a `/reload` reads is asked of the Library whose names the tree is given (`Registry::names_of`), for a reading that is under way is nobody's yet
(`server/packs/read/functions.cpp`). Which *tests* a pattern means, whether a recipe can be learnt and whether there is such a function is asked when the line runs, and shown with no place.

**What a line names of loot is held against the context it is named for** (`LootContextParamSets`; `ValidationWrapper`, 26.4): the node says which, `<loot_table:loot_table(fishing)>`, and where it says nothing it is the one
that is usual for its type (`usual_context`). `LootValidation` (`server/items/loot_validation.hpp`) goes through all that the table, the modifier, the number or the slot source has in it, names and what is behind them:
one that asks for a key the context has not - `apply_bonus` for a tool, in a chest - refuses the line, `argument.resource.validation_failed`, without a place; the log says what it was. A *condition* that asks for one is not
wrong: it never holds there, and what hangs on it alone is not looked at. **A new kind of any of the five that asks for something has its case there**, beside the one in its reader. Not while somebody types (`Registry::suggest`),
and of a function as it is read, of a macro as it is filled in (`commands.function.error.validation`, behind all of its lines).
What it says is `ProblemReporter.Collector.getReport`'s line for the first thing that is wrong, with the path to it (`Into`, by the names that the class's `validate` hands on: a new field has its own). **Left out**: the lines for what else
is wrong and the warnings, which vanilla has beside it in the order of a hash map, and `->{#a:tag@...}` of what a tag brought.
**What has a name is gone through once** for each set of keys and version of the packs (`KnownLoot`, the Registry's), with a purse of its own, and its price is remembered; a line has one purse for all its stages (`LootLine`) and pays that price
once for each name it says, so what comes of it does not hang on what was asked before. Beyond that it is refused, which vanilla does not do. On a `/reload` each step is the packs' (`Allowance`, by `Registry::names_of`).

**A node that asks for more than its command does** (`ArgumentBuilder.requires` further along a line) is written with the level in front:
`random value <range:int_range> [@2<sequence:identifier=@random_sequences>]`. Whoever has less has no such node: it is not read, not
suggested, not in the tree they are sent. Two lines that share the node say the same level, or one of them none behind the other; else it is an
error at the start.

**A node that goes on elsewhere** (Brigadier's `redirect` and `fork`) is `Registry::alias` for another word of a command
(`tp`) and `Registry::redirect` for a line that continues at another node: `execute run` at the root, `execute as <targets>`
at `execute`. What it does to who runs the rest is its `cmd::Onward` - which `cmd::Stage`, whether it forks -, carried out by the run
(`command-execution.md`, "A run"): a handler is given the nodes behind the last of them, and a `cmd::Source` whose `dimension` may
be another than its game's: then the line is run there. A command the run carries out itself (`function`, `return`) is entered with
`Registry::end`. All three are in `server/commands/execute_tree.cpp`.

**What a pack runs is run by who hears nothing, thousands of times a tick.** So a handler that puts what it did into words asks
`Invocation::heard()` first (`Commands::feedback` does; a text of a name and a hover is a microsecond, a score that goes up a tenth of one);
what is wrong with one of a line that has forked nobody is told either (`Invocation::forked`: `fail` says nothing then). A handler that is
about what the server has one of, and asks nothing of its level, is one of `KeptLine::of_server`: it is run where the run is, and no
other dimension stands still for it. **What `fail` is given is said when the command is over**, behind whoever asked what it came to
(`execute store`, a command block): vanilla throws it. What a handler says by itself before that is heard first.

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

Every command of a dedicated server is here, and `tools/mcgen/roadmap.py` stops where one of vanilla's is not registered: it reads the first
word of every `r.add(...)`, `r.alias(...)`, `r.redirect(...)` and `r.end(...)` in `server/commands/*.cpp`, which is why that is a word written
out. Those that no such server has, with the reason, are its `NOT_A_SERVERS` (`/jfr`, `/publish`, `/unpublish`).

What a source is told is `Game::command_success` / `command_failure`, which follow
`CommandSourceStack.sendSuccess` / `sendFailure` and the game rules they ask (`send_command_feedback`,
`command_block_output`, `log_admin_commands`) - or `Game::command_message`, `sendSystemMessage`, which asks none
(`/version`). A command block that is told (`Source::kBlock`, `kCart`)
has it written into its `LastOutput` (server/blocks/command_blocks.cpp); of a sign, and of a command block that keeps no output,
nobody is (`CommandSource.NULL`: `Source::kNobody`); the remote console (`kRemote`) is told all of it in one piece when the last copy of its
source has gone (`remote-console.md`): **a `cmd::Source` is kept for as long as it may still be told something, and no longer.** A console that
`was_player` is somebody's who has left since: that is told where the console is, and the operators read of it as of any player's.
`Game::run_command` returns what the line came to (`Outcome`) to who says that it asks (`wanted`): a handler that called
`Invocation::fail` did not succeed (vanilla's CommandSyntaxException) - a command block counts how often it did, once for each source of a line
that has forked. From inside a command there is nothing to return: the line comes behind that command. **A game rule** is a row of
`kGameRules` (`server/game_rules.hpp`: its name, its `Setting`, what it may be and is made as), a field of `Game` in the same place of
`Game::kRuleFields`, and - where a change of it does something at once - a line of `Game::put_game_rule`; there is one handler for all -
and the screen of an operator's client, which asks for all of them and sets some, goes by the same rows (`send_game_rules`, `on_set_game_rules`);
it is told of each by its name, and since 26.4.1 names it by its number in the registry, which is no row of ours (`game_rule_numbered`).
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

## /data

`server/commands/data.cpp` is the command (`DataCommands`: merge, get, modify, remove), `data_access.*` what it reads and writes -
`Game::DataAccess`, which `/execute if data`, `/execute store` and a function's arguments go by too -, `nbt/tree.*` a tag that is changed where it
lies, `nbt/edit.*` what a path does to one (`NbtPathArgument.NbtPath`), `storages.*` the storages. A `DataTarget` says what is meant. **`read`** says what a path
names in it - how many, and of one how much it is, which costs no copy (`Want::kSize`: `/execute if data`, the result of `/data get`), or the tags themselves
(`kTags`) -; **`change`** has something done to it along a path, as one; **`store`** is `/execute store`'s. `get` and `set` take and put all of it: not for who wants a part.

- **A path changes a tag as vanilla's nodes do**, half done where vanilla leaves it half done: what a path leads through is made on the way
  (`getOrCreate`), and a change that then comes to nothing leaves it. Of an entity or a block nobody sees that; a storage is changed itself. **Where the
  end is ours** - a tag weighs 16 MiB at the most (`Edit::kMost`; `Tree::weight` says what is counted, and the sum is kept, not worked out) - nothing of the change
  has been done: `Edit` notes each step and takes it back. Whoever adds a kind of step to it adds how it is undone (`Edit::done`).
- **A block entity** is loaded by `load_block_entity` (`server/save/saved_tags.cpp`), the function that reads the tag of `/setblock`; what follows - the
  chunk is to be written, comparators look again, whoever sees it is sent the block and its data - is `DataAccess::set_block`'s, whatever kind it is.
  A menu on it reads the entry it has open, so nothing has to be told. A new kind of block entity needs its case there and nothing here.
- **An entity that lives** is loaded over by `DataAccess::set_entity`: the same two functions that read a summoned one's tag
  (`read_entity_tag`, `apply_entity_tag`), with `EntityTag::live`. All of the tag is read before anything is done: what this server does not read is
  refused, and nothing has changed. **What a tag is the whole of is replaced** - a key that is missing is its default, as in `Entity.load` -, and what no
  tag says of it stays: `Game::keep_untold` has the list, and **whoever gives an entity a new thing to show that no tag has enters it there** (a bit of
  `Cold::monster`, a field of `Cold`). A hook `loaded` (`ClassHooks`) is run for it as for a new one: it sets everything it reads, whatever was there.
  What a class keeps beside its row and its maker sets of a tag (a stack, a fuse, how long it has fallen) has its case in `set_entity`, beside the
  one in `make_tagged`.
- **Who sees it is told what is another, and no more**: the values of its data before and after are compared (`Tracker::values`, `changed_since`),
  so no loader has to know that somebody is looking. What is sent as something else than data (its equipment, its lead, its attributes) the
  functions that set it send. It is put where the tag says by `DataAccess::put`, which knows every grid an entity may stand in, and it is woken.
- Its UUID, and whom it carries (`Passengers`), are not the tag's to change. A player is refused, once there is something to write.
- **What a load leaves alone is left alone**: whom a cloud has reached, who is seen of an effect the tag has no more. What it takes away or turns on may take
  an entity out of the world or put one there (the knot of a lead, what a turtle drops that is grown), and rows move: `apply_entity_tag` asks for the row again
  behind each. A list that an entity is entered in with a time (`growing_`, `laying_`) is not entered again by who stands in it and is looked at in time.
- **A storage** (`Shared::storages()`) is an `nbt::Tree` behind the mutex all of them share. Who changes one works with it held (`Storages::change`), and
  what is done there asks nothing of a game; who reads one copies what its path names, and not the storage. So a number in a storage of megabytes is changed
  in half a microsecond, as one in a small one (2026-12-26: 0.4 to 0.6 us by name or index, at 4 KB, 400 KB and 4 MB; `list[{id:..}]` 80 to 100 ns an element it
  looks at; a build at -O3 on a machine that was busy). The save takes them one at a time: whoever wants one meanwhile waits for one to be written (10 ms at 4 MB).
  One weighs at most 16 MiB, all of them 48: ours, and said in words. They are suggested from the namespaces that were asked for since the server began, as
  vanilla opens a namespace's file when it is named.
- **`modify ... compute`** puts a number there that `/compute` works out (`Game::Tables::computed`, server/commands/loot.cpp): an int or a float, of the context the line names - and
  nought where `/compute` says that there is no such number (`getInt`, `getFloat`, and not their `Unsafe`). A line that goes to another dimension takes the number along.
- **An answer that nobody hears is not made** (`Invocation::heard`, vanilla's Supplier): in a function a text of a large tag would cost more than the command.
  What is too large for one message is said to be, in words of ours, and `/data get` has succeeded with its size all the same.
- **Across dimensions**: `target` is whom the line is about, `source` is only read. An entity that is a source and elsewhere comes as its tag
  (`Named::stacks`); a line whose target is elsewhere has its source found where the line is read, whatever that is - a block of that level, a storage -,
  and takes it along (`Game::line_stacks`, `Invocation::stacks`: a list of tags).

**In a text** (`text/component.*`: `SelectorContents`, `NbtContents`; `server/commands/data_text.cpp`): a component keeps a selector and a path as they are
written, and is none where they cannot be read (`text::set_compilers`). Where a text is resolved - and nowhere else - `Game::Scores::resolve` puts something in
their place: the names, the tag in its colours, `plain`, or `interpret`ed as a text of its own, whose own scores, selectors and data are resolved as
well, twelve deep. **What one text may cost has an end** (`DataBudget`: ours; a book is one text, a sign is one): 64 KiB of tags are shown, an entity or a block is
read once however often it is asked for, and what is looked at on the way is counted (`left`, of `nbt::find` and `matches`) - a player in creative mode writes a
book of ten thousand such pages. A text of a command shows entities of every dimension, one of a sign or a book those of its own.

`tools/vanilla/record_steps/data.py` (the forms, the errors, the paths, the texts) and `data_kinds.py` (what there is of each kind, behind a merge) have the
steps against vanilla (`compare.py records_probe -k data`), `component_probe.py` what a component with one of them is read as.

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
  through `Game::Structures::place` (`server/structures.hpp`), block by block as `StructureTemplate.placeInWorld` does; which it is, by its name,
  `Shared::templates()` says (`game-tests.md`).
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

## /debug and /perf

What a server's owner sends when something is slow, or does not do what its pack says. The words, the results and the refusals are vanilla's
(`DebugCommand`, `PerfCommand`); what is measured is this server.

**`/debug function`** (`server/commands/debug.cpp`) takes its line into its own hands (`run::End::kTrace`): the functions are called as `/function` calls
them, with `run::Tracer` following the run until all of it is over - what stands behind the line in the function that has it, too. The file,
`debug/debug-trace-<when>.txt` where the server runs, is DebugCommand.Tracer's to the letter (`trace_file.hpp`, which has nothing of the server in it), the odd
things with it: an error has no end of its line.
- What a line says goes to its source, and that is the file: `cmd::Source::kTrace`, told in the game that has the run (`home`), whichever does the command.
  Who asks what the command came to (`execute store`) is told of each of its lines, for the source keeps its callback; of the function as a whole nobody is told.
  It is heard whatever the game rules say, informs no operator, and the functions it calls stay as loud as it is (`alwaysAccepts`; `Run::inner`).
- What is wrong is told to the tracer by `Run::wrong` and `say_wrong`, of a silent source too (`Invocation::traced`) - and never what is wrong with a stage or a command of a line that
  has forked: brigadier keeps that to itself (`ContextChain`). Whoever leaves an error unsaid because nobody hears it asks `Run::traced()` first; `quick.cpp` is passed by while one is followed.

- **What is answered later.** Vanilla has done a command when it returns. So a line that is followed is one whose result somebody takes (`Invocation::wanted`): its searches are done at once (`/locate`, the maps of a loot table), and
  `/datapack list` says what is known without a look at the folder. A line that has to wait - for Mojang, for chunks (`/spreadplayers`), for the disk (`/save-all`, `/datapack create`) - says that in
  the file ("[L]"), and who asked for the trace is told what came of it. **Whoever puts a source by for later keeps `Game::for_later` of it**, and says there whether vanilla would have had the answer at once.
- **A file is one run's**: where the name is taken it has a number behind it (vanilla's second trace of a second takes the place of the first; two dimensions here may be at one each at the same time). It ends at
  64 MiB with a line that says so: each error of a line that has forked lies a step deeper than the one before, as in vanilla, and ten thousand of those are 200 MB of blanks. The function itself runs on.

**`/debug start`, `stop`** say how many ticks there were in how long, and write nothing: since 26.x `TimeProfiler` keeps no more. **`/perf start`, `stop`** (`server/commands/perf.cpp`)
record for ten seconds, or until they are told to stop, into `debug/profiling/<when>-<world>-<version>.zip`.
- **The overworld's game leads** (`Game::Profiling`): a tick of the server is a loop of its. A recording begins and ends as one of them does (`MinecraftServer.runServer`), and the other
  games follow with their next loops. When it is over each hands over what it has, whole (`profile::Recorder::hand`); the loop it is at as that happens is a part
  of it, however long that takes, for the slow one is the one that is asked for. One that has not come in ten seconds is named in the report, with how long it has been at that loop.
  A worker makes the archive.
- **A phase of the loop** is a value of `profile::Phase` and an `over(Phase::kX)` in `Game::run` where it ends: whoever puts something new into the loop puts it in front of the right one. While nothing is
  recorded that is a test of a pointer each, and a look at one word a loop.
- What the reactors, the workers and the hub did is what the system says of their threads (`base::thread_times`: how long each ran, and how long it was ready and no processor was free), asked as it begins and as it ends.
- The files: `server/profiling.txt` is to be read (a table for each dimension: mean, the ninety-fifth of a hundred, the worst; its five slowest loops and what they did; what it holds), `profiling.json` is the same for a
  program, `metrics/ticking-<dimension>.csv` has every loop (`ticking-overworld.csv`; `ticking-x/arena.csv` of a data pack's `x:arena`), `system.txt` and `gamerules.txt` the rest. **Nothing in them says who plays**, where anybody stands, or what `server.properties` has: somebody sends this to somebody.
  **But the world's seed is in `system.txt`**, and the names of its packs, as in vanilla's; and the archive is called by all that `level-name` says, a path too.
- Not in it, and in vanilla's: the JVM (heap, threads' stacks, class path, native modules), its profiler's tree of methods, `deviations/`, lists of all chunks and entities, `server.properties.txt`, `stats.txt`, the load of each processor;
  of `system.txt` the packs that are not on, the feature flags, the lifecycle of the world's generation, suppressed exceptions, the server's id.
- Who asks by RCON is told that it has begun; that it is over and where the file lies the log says (an answer by RCON goes out with the last copy of its source: ten seconds later).

Scenarios `trace_*`; units `TraceFile.*`, `RunTrace.*`, `Profile.*`, `Recorder.*`; against vanilla `records_probe.py -k trace` (`record_steps/trace.py`: the files of traces, line for line).
