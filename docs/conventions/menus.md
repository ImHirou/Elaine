# Menus

`server::Menu` is every menu. A new one is a slot table (`at`, `kind_of`), its `quickMoveStack`,
and - if its container does more than store - a case in `Menu::set` / `remove` / `on_take`; the stacks
behind it are handed in per operation (`Containers`), never kept. What it shows is compared with vanilla
by `container_probe.py` before it is called done. A menu that makes a result of what lies in it (`AnvilMenu`: `server/anvil.cpp`) keeps its stacks in the `Menu` - they are nobody's but its player's - makes the result anew at every change of them (`SlotKind::kCombine`: `Menu::set`, `remove`, and a merge in `move_to`), and says what taking it does to the world as an `Effect` (`kAnvilTaken`: the levels, the block) - never by reaching for the game. What an enchantment or an item is to it is a row of the jar's (`loot::enchantment_*`, `loot::repairs`), not a list in code.
