# Commands

One `Registry::add` line per way of writing the command, in the words and the order of
vanilla's class in `net.minecraft.server.commands` (the client reads the tree too); the handler is a
static function of `Game::Commands` (`server/commands.cpp`) and answers only through `Invocation::success`
/ `fail` with `Text::translatable(<vanilla's key>)`. An argument type vanilla has and this server lacks is
a parser in `command_args.cpp` written from its class, error keys and cursors included. What a command
cannot do yet is refused in words of our own, never half done. Extend `tools/vanilla/command_probe.py`
with the new command's cases and compare with the vanilla server before it is called done.

The website lists which of vanilla's commands exist (`site/commands.html`, from `site/data.js`): after adding one, run
`python3 tools/mcgen/roadmap.py`, which reads the first word of every `r.add(...)` and `r.alias(...)` in
`commands.cpp` - `tools/ci/checks.sh` fails on a list that is stale.
