# Menus

`server::Menu` is every menu. A new one is a slot table (`at`, `kind_of`), its `quickMoveStack`,
and - if its container does more than store - a case in `Menu::set` / `remove` / `on_take`; the stacks
behind it are handed in per operation (`Containers`), never kept. What it shows is compared with vanilla
by `container_probe.py` before it is called done.
