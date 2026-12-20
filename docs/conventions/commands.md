# Commands

One `Registry::add` line per way of writing the command, in the words and the order of
vanilla's class in `net.minecraft.server.commands` (the client reads the tree too); the handler is a
static function of `Game::Commands` (`server/commands.cpp`) and answers only through `Invocation::success`
/ `fail` with `Text::translatable(<vanilla's key>)`. An argument type vanilla has and this server lacks is
a parser in `command_args.cpp` written from its class, error keys and cursors included. What a command
cannot do yet is refused in words of our own, never half done. **A command runs in one dimension's game** and
finds who and what is there: a player it names who is online in another dimension is refused so (`Commands::not_found`,
which every way of naming targets ends in when it found nobody - `dimensions.md`, "Commands", until step 7), and a
handler never looks a player up by walking `players_` to speak of the server: who is online is `players_` and
`others_` (`/list`, `/op`). Where the order of the players shows - `/list`, a selector that is not bound to one
level (`@a`: `Game::select`) - it is `PlayerList.players`': the order they joined in, who came back from death
last (`Player::listed_ns`, never the rows' order, which a player that leaves changes). Extend
`tools/vanilla/command_probe.py`
with the new command's cases and compare with the vanilla server before it is called done.

**A node that goes on elsewhere** (Brigadier's `redirect`) is `Registry::alias` for another word of a command
(`tp`) and `Registry::redirect` for a line that continues at another node: `execute run` at the root, `execute in
<dimension>` at `execute` (`cmd::Chain` says which). What such a node does to the source is done in
`Game::run_command`, before the command behind it runs and in the order of the line - a handler is given the nodes
behind the last of them, and a `cmd::Source` whose `dimension` may be another than its game's. A handler that does
nothing of its own with that is never run for it: `Game::reaches_across` lists the ones that do (`/teleport`:
`dimensions.md`, "Commands"), and every other is refused in words of our own. The rest of `/execute` is entered
the same way when it is built; until then `run_command` says of each part that it is not here.

The website lists which of vanilla's commands exist (`site/commands.html`, from `site/data.js`): after adding one, run
`python3 tools/mcgen/roadmap.py`, which reads the first word of every `r.add(...)` and `r.alias(...)` in
`commands.cpp` - `tools/ci/checks.sh` fails on a list that is stale. (`/execute` is there in part - `r.redirect` -
and the list, which knows done and not done, does not have it.)

Who runs a line is a `cmd::Source`; what it is told is `Game::command_success` / `command_failure`, which follow
`CommandSourceStack.sendSuccess` / `sendFailure` and the game rules they ask (`send_command_feedback`,
`command_block_output`, `log_admin_commands`) - or `Game::command_message`, `sendSystemMessage`, which asks none
(`/version`). A source that is a command block (`Source::block` and where it stands)
has what it is told written into the block's `LastOutput` (server/command_blocks.cpp); a `silent` source is told
nothing (`CommandSource.NULL`). `Game::run_command` returns whether the line succeeded: a handler that called
`Invocation::fail` did not (vanilla's CommandSyntaxException) - a command block counts that. A game rule that is a field
and nothing more is a row of `kBoolRules` / `kIntRules` (one handler each); a rule that does more has its own.
