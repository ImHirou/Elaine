# SPDX-License-Identifier: GPL-3.0-or-later
# What a pack says of time and of a place - clocks, timelines, the attributes of the environment (docs/conventions/time.md) -, and of the numbers
# and the features that nobody else has. What a vanilla server makes of the same packs is tools/vanilla/record_steps/timelines.py's.


@test()
def timelines_what_coal_burns_for_is_a_packs_to_say(srv: Server):
    """`cooking/time_coal`, `brewing/uses_default`, `compostable/low` said anew by a pack: behind a /reload coal, and charcoal which names the same, burns for forty ticks in a furnace
    and a stick for what it always did, blaze powder is good for three brews, and seeds are two layers whatever lies there. With the pack gone
    all is as before."""
    a, put, hit, hold = block_start(srv)
    at = (10, -60, 8)

    def data(block: str, ticks: int) -> str:
        """What the block entity says of itself so many ticks behind."""
        put(at, "air")
        put(at, block)
        settle(a, ticks=ticks)
        return plain_text(said_one(a, "data get block {} {} {}".format(*at))["with"][-1])

    def burns(fuel: str) -> int:
        said = data(f'furnace{{Items:[{{Slot:0b,id:"minecraft:potato",count:9}},{{Slot:1b,id:"minecraft:{fuel}",count:5}}]}}', 4)
        return int(re.search(r"lit_total_time: (\d+)", said)[1])

    def brews() -> int:
        data('brewing_stand{Items:[{Slot:0b,id:"minecraft:potion",count:1,components:{potion_contents:{potion:"water"}}},'
             '{Slot:3b,id:"minecraft:nether_wart",count:4},{Slot:4b,id:"minecraft:blaze_powder",count:5}]}', 4)
        return stand_fuel(a, at)

    def layers() -> int:
        """How full a composter is that had two layers and has been given two seeds by a hopper."""
        x, y, z = at
        put(at, "composter[level=2]")
        put((x, y + 1, z), 'hopper{Items:[{Slot:0b,id:"minecraft:wheat_seeds",count:2}]}')
        settle(a, ticks=20)
        now = next(n for n in range(9) if _tags_holds(a, f"block {x} {y} {z} composter[level={n}]"))
        put((x, y + 1, z), "air")
        return now
    assert (burns("coal"), burns("stick"), brews()) == (1600, 100, 19)
    _packs_write(srv.world, "p", {
        "minecraft/context_int_provider/cooking/time_coal.json": "40",
        "minecraft/context_int_provider/brewing/uses_default.json": '{"type":"add","inputs":[1,2]}',
        "minecraft/context_int_provider/compostable/low.json": "2"})
    _tags_read(a)
    assert (burns("coal"), burns("charcoal"), burns("stick"), brews()) == (40, 40, 100, 2)
    assert layers() == 6
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a)
    assert (burns("coal"), brews()) == (1600, 19)
