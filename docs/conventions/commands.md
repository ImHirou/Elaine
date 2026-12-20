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
`others_` (`/list`, `/op`). Extend `tools/vanilla/command_probe.py`
with the new command's cases and compare with the vanilla server before it is called done.

The website lists which of vanilla's commands exist (`site/commands.html`, from `site/data.js`): after adding one, run
`python3 tools/mcgen/roadmap.py`, which reads the first word of every `r.add(...)` and `r.alias(...)` in
`commands.cpp` - `tools/ci/checks.sh` fails on a list that is stale.

Who runs a line is a `cmd::Source`; what it is told is `Game::command_success` / `command_failure`, which follow
`CommandSourceStack.sendSuccess` / `sendFailure` and the game rules they ask (`send_command_feedback`,
`command_block_output`, `log_admin_commands`) - or `Game::command_message`, `sendSystemMessage`, which asks none
(`/version`). A source that is a command block (`Source::block` and where it stands)
has what it is told written into the block's `LastOutput` (server/command_blocks.cpp); a `silent` source is told
nothing (`CommandSource.NULL`). `Game::run_command` returns whether the line succeeded: a handler that called
`Invocation::fail` did not (vanilla's CommandSyntaxException) - a command block counts that. A game rule that is a field
and nothing more is a row of `kBoolRules` / `kIntRules` (one handler each); a rule that does more has its own.
