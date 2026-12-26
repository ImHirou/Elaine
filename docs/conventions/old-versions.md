# What older versions wrote

A data pack's structures are `.nbt` files of the version their author built them in: of the 15457 of 105 packs 337 are of this version or a
newer one, the rest go back to 1.14. Vanilla lifts each to the present as it reads it (`TemplateSource.readStructure`: `DataFixTypes.STRUCTURE`),
and so does `src/nbt/upgrade`: from 1.14 (1948) to now, step by step, over the tag. It is a library with no ties to the rest of the server -
no state, no files, no clock - and any thread may call it. Nothing else is upgraded: chunks, players and the world's own files are in a
format of ours (`what-is-kept-on-disk.md`), and an imported world has to be of this version.

| Where | What |
|---|---|
| `nbt/upgrade/upgrade.hpp` | what others call: `structure` (a template whole, tag in, bytes out), and `block_state`, `block_entity`, `item`, `entity`, each over an `nbt::Tree`; `Said`, what was not understood |
| `steps.cpp` | the chain: a row a data fix and type, in the order `DataFixers.addFixers` has them, and the tables of names |
| `steps_*.cpp` | the steps, by what they are for: names and block states, entities, block entities, stacks with tags, components, texts |
| `schema.cpp` | the jar's schemas as tables: which entities and block entities a version has, and where in each tag the stacks, texts, entities, states lie; `Walk`, which goes there |
| `tags.hpp`, `json.hpp` | `Dynamic` over a `Tree`; JSON as Gson reads it |
| `tools/mcgen/gen_upgrade.py` -> `upgrade.hpp` | what the fixes have as long maps; and the lock: `PORTED`, `PASSED_OVER`, `DIGEST` |

## Rules

- **A step is named after the class of the jar it ports** and does what that does, in its order. Where the jar is careless with a tag nobody
  wrote (an exception, an empty list for what was no list) the step leaves the tag alone.
- **A step is handed a tag of its type as the schema before it has it, with everything that lies in it already fixed**: `DataFixerUpper`
  folds a type from the inside out. So a step looks at its own tag and never goes down into another of the same chain by itself.
- **What a thing is, is by its version's schema.** An entity or a block entity whose id its version does not have is none, and stays as it is
  whatever later versions know; so does a list of entities that holds one such (`ListCodec`: half a list is no list). `Walk` sees to it; a
  step that has to know asks `has_entity`.
- `only` names whom a step is for, `holds` what has to be there for it to do anything. Both are for speed and are looked up in a filter
  over all the names of the tag, so a step that needs neither runs for everything: give it one where there is one.
- **A file is a stranger's.** A count in it is no bound of a loop, a number is any number, a string is no longer than a tag's may be:
  a text in a text in a text doubles its backslashes each time.
- No step says anything itself but through `Said`.

## What is said

`Said` is a list of (kind, name, how often): a template older than the first step, an entity's or a block entity's id its version does not
have, a text that is no JSON, a number that is no effect. The log has of a pack one line a kind,
with the first such name. Nothing is an error: what is not understood is placed as it is, as vanilla does.

**Who calls it**: `server::Templates::read`, for every file of the world's `generated/` and of a pack, whoever wants it (`game-tests.md`, "By name").

## When the version moves

`mcgen.py generate` stops in `gen_upgrade.py`, which knows every fix that `DataFixers` registers:

1. A fix that is new: read it (`mcgen.py pseudo net.minecraft.util.datafix.fixes.<Class>`). If it is of what no structure holds, enter it in
   `PASSED_OVER` under its reason. Else port it into the `steps_*.cpp` of its type, enter its row in `steps.cpp` where `addFixers` has it - `kNew` if
   its constructor says `changesType` -, and its name in `PORTED`.
2. A schema that is new (`net.minecraft.util.datafix.schemas.V<version>`): its `registerEntities`, `registerBlockEntities` and `registerTypes` are rows of
   `schema.cpp` - a new id in `kEntities...` or `kBlockEntities...` from that version on, a new place in `kIn...`, an old one until then.
3. A fix that is not what it was (the digest): read what changed. A quirk of an old fix is seldom touched; it is the helpers that move.
4. A unit test with the tag before and after, written by hand (`tests/unit/packs/upgrade_test.cpp`), and a case in
   `tools/vanilla/record_steps/upgrade.py`. Then the probe, below.

## How it is tested

- `tests/unit/packs/upgrade_test.cpp`: each step with the tag before and after; a template over ten versions; tags of the wrong kind, tags as
  deep as they may be.
- **Against vanilla**: `compare.py records_probe -k upgrade`. The probe writes templates of its own making as old versions wrote them, one case or
  more a step, places each on both servers and asks for what stands there. Its part `upgrade_files` holds the library to vanilla by itself, without a
  server of ours: `python3 tools/vanilla/record_steps/upgrade.py write <old>` writes the templates, a
  small program puts each through `structure` into `<now>`, and `UPGRADE_FILES=<now> compare.py records_probe -k upgrade_files` places both on vanilla, which
  has to say the same of the two.
- The packs themselves (`.cache/packs`, never in git): every template goes through, and what comes out names no block, item, component or
  entity that this version does not have but those of mods.

## What differs from vanilla

- What an entity wore lies in vanilla beside `equipment` once more under its old name (`HandItems`, `body_armor_item`...), because `DataFixerUpper` writes back
  what it read and the new schema knows no such field; so do `shards` beside `sherds`. Nothing reads it, and `/data get` shows it only where an entity is
  kept as a tag: in a spawner, in a stack's `entity_data`. Here it is gone. It is all that `upgrade_files` tells apart (three of 221 cases).
- `AddFieldFix` (4424, the style of a waypoint's icon) hands back the icon in the place of the entity. Here the entity stays.
- A web address in a `clickEvent` is asked for its characters and its scheme, not taken apart as `java.net.URI` does: one with a host that is none
  is kept.
- Names of recipes (`StonecutterRecipeRenameFix`) are not followed: a furnace remembers only what it smelted.
