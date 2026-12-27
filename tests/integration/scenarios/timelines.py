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


def _timelines_join(srv: Server) -> tuple[Client, dict]:
    """wet_start, and what the client was told as it was configured."""
    a = srv.client()
    told = join(a, "Alice")["config"]
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    run_command(a, "tick freeze")
    return a, told


@test()
def timelines_a_world_may_be_made_with_the_trades_of_a_feature():
    """`initial-enabled-packs=vanilla,trade_rebalance`: a world that is made so has the feature, tells its clients, and sells what that pack of
    the jar's says - an armorer of the third level a shield, a bell, or buys lava, and nothing of chainmail or diamonds. The pack cannot be
    switched off, and is on again when the world is opened with no such word. A pack that asks for the feature is taken there. In a world
    that was made without, neither can be switched on; and a feature that this server does not have is in no world."""
    kinds = {I["kLavaBucket"], I["kShield"], I["kBell"]}

    def sold(a: Client) -> set:
        """What passes between an armorer and who buys, but emeralds: of six, two trades each."""
        out = set()
        for _ in range(6):
            offers = _trades_sold(a, _villager_data("armorer", 3) + ",Xp:70")
            assert len(offers) == 2, offers
            out |= {asks[0] if gives[0] == I["kEmerald"] else gives[0] for asks, _, gives, _ in offers}
        return out
    with _PacksWorld() as w:
        _packs_write(w.path, "asks", {"a/function/f.mcfunction": ["say hello"]})
        meta = os.path.join(w.path, "datapacks", "asks", "pack.mcmeta")
        with open(meta) as f:
            said = json.load(f)
        with open(meta, "w") as f:
            json.dump({**said, "features": {"enabled": ["minecraft:trade_rebalance"]}}, f)
        srv = w.start(initial_enabled_packs="vanilla,trade_rebalance,minecart_improvements")
        a, told = _timelines_join(srv)
        assert "requires features minecraft:minecart_improvements" in srv.read_log()
        assert told["features"] == ["minecraft:vanilla", "minecraft:trade_rebalance"]
        assert sold(a) == kinds
        assert run_command(a, "datapack disable trade_rebalance")["said"][0] == failure(tr("commands.datapack.disable.failed.feature", "trade_rebalance"))
        assert run_command(a, "datapack enable minecart_improvements")["said"][0] == failure(
            tr("commands.datapack.enable.failed.no_flags", "minecart_improvements", "minecraft:minecart_improvements"))
        assert run_command(a, "function a:f")["said"][0] != failure(tr("arguments.function.unknown", "a:f"))
        w.stop()
        a, told = _timelines_join(w.start())
        assert told["features"] == ["minecraft:vanilla", "minecraft:trade_rebalance"] and sold(a) == kinds
        with open(os.path.join(w.path, "world.json")) as f:
            assert json.load(f)["data_packs"]["features"] == ["minecraft:trade_rebalance"]
    with _PacksWorld() as w:
        a, told = _timelines_join(w.start())
        assert told["features"] == ["minecraft:vanilla"] and not sold(a) <= kinds
        assert run_command(a, "datapack enable trade_rebalance")["said"][0] == failure(
            tr("commands.datapack.enable.failed.no_flags", "trade_rebalance", "minecraft:trade_rebalance"))


def _timelines_says(c: Client, attribute: str, value: str) -> bool:
    """`environment_attribute_check`, asked where the client's player stands."""
    return _tags_holds(c, f'predicate {{type:environment_attribute_check,attribute:"{attribute}",value:{value}}}')


def _timelines_number(c: Client, attribute: str, value: float) -> bool:
    """...and a number `environment_attribute`, held against one."""
    return _tags_holds(c, f'predicate {{type:float_value_check,value:{{type:environment_attribute,attribute:"{attribute}"}},test:{value}f}}')


@test()
def timelines_what_a_place_is_like_can_be_asked(srv: Server):
    """`environment_attribute_check` and the number `environment_attribute`, without a pack: at noon and in the middle of the night the light of the
    sky, whether monsters burn, what a villager is about, the moon by its day, a colour with what the hour makes of it; whether bees stay in as
    soon as it rains. What is not to be had is refused by its name."""
    a = wet_start(srv)
    run_command(a, "weather clear 1000000")
    run_command(a, "time set 6000")
    assert _timelines_says(a, "gameplay/monsters_burn", "true") and not _timelines_says(a, "gameplay/monsters_burn", "false")
    assert _timelines_number(a, "gameplay/sky_light_level", 15) and _timelines_says(a, "gameplay/villager_activity", "work")
    assert _timelines_says(a, "visual/fog_color", '"#c0d8ff"') and _timelines_says(a, "visual/moon_phase", "full_moon")
    assert _timelines_says(a, "gameplay/bees_stay_in_hive", "false")
    assert _timelines_says(a, "gameplay/bed_rule", '{can_sleep:when_dark,can_set_spawn:always,error_message:{translate:"block.minecraft.bed.no_sleep"}}')
    assert not _timelines_says(a, "gameplay/bed_rule", "{can_sleep:when_dark,can_set_spawn:always}")
    run_command(a, "time set 42000")
    assert _timelines_says(a, "gameplay/monsters_burn", "false") and _timelines_number(a, "gameplay/sky_light_level", 4.0000002)
    assert _timelines_says(a, "gameplay/villager_activity", "rest") and _timelines_says(a, "visual/moon_phase", "waning_gibbous")
    assert not _timelines_says(a, "visual/fog_color", '"#c0d8ff"')
    run_command(a, "time set 6000")
    run_command(a, "weather rain 1000000")
    step_game(a, 5)
    assert _timelines_says(a, "gameplay/bees_stay_in_hive", "true")
    for its, why in (('{type:environment_attribute_check,attribute:"gameplay/none",value:1b}',
                      "Unknown registry key in ResourceKey[minecraft:root / minecraft:environment_attribute]: minecraft:gameplay/none"),
                     ('{type:float_value_check,value:{type:environment_attribute,attribute:"gameplay/monsters_burn"},test:1}',
                      "minecraft:gameplay/monsters_burn cannot be converted to a float")):
        said = run_command(a, f"execute if predicate {its}")["said"]
        assert said[0] == failure(tr("argument.resource_or_id.failed_to_parse", why)), said


TIMELINES_PULSE = {
    "x/world_clock/mine.json": {},
    "x/timeline/pulse.json": {
        "clock": "x:mine", "period_ticks": 200, "time_markers": {"x:half": 100, "noon": {"ticks": 50, "show_in_commands": True}},
        "tracks": {
            "gameplay/sky_light_level": {"keyframes": [{"ticks": 0, "value": 0}, {"ticks": 100, "value": 15}], "ease": "constant"},
            "gameplay/monsters_burn": {"keyframes": [{"ticks": 0, "value": True}, {"ticks": 100, "value": False}], "modifier": "xor"},
            "gameplay/fast_lava": {"keyframes": [{"ticks": 0, "value": True}, {"ticks": 100, "value": False}]}}},
    "minecraft/tags/timeline/in_overworld.json": {"values": ["x:pulse"]}}


@test()
def timelines_a_clock_of_a_packs_own_runs_and_is_kept():
    """A pack brings a clock, a timeline by it, and lets that run in the overworld (`#in_overworld`): a client is told of both - of the timeline
    without the tracks that are the server's business - and of what the clock is at as it joins; `/time of x:mine` sets it, moves it to its
    marker, asks for its timeline and stops it, and everybody hears; what the attributes of the overworld are goes by it, and in the nether
    nothing does. With the next start it is at what it was; with the pack gone it is gone."""
    files = {path: json.dumps(what) for path, what in TIMELINES_PULSE.items()}
    with _PacksWorld() as w:
        _packs_write(w.path, "p", files)
        a, told = _timelines_join(w.start())
        assert told["registries"]["minecraft:world_clock"][-1] == "x:mine" and told["registries"]["minecraft:timeline"][-1] == "x:pulse"
        its = told["values"]["minecraft:timeline"]["x:pulse"]
        assert set(its["tracks"]) == {"minecraft:gameplay/sky_light_level", "minecraft:gameplay/fast_lava"}, its
        assert its["time_markers"] == {"x:half": 100, "minecraft:noon": {"ticks": 50, "show_in_commands": 1}} and its["period_ticks"] == 200, its
        assert set(a.clocks) == {0, 1, 2}, a.clocks
        assert said_one(a, "time of x:mine set 150") == tr("commands.time.set.absolute", "x:mine", 150)
        assert a.clocks[2][:2] == (150, 0.0)
        assert said_one(a, "time of x:mine query x:pulse")["with"][-1] in (150, "150")
        run_command(a, "time set 6000")
        assert _timelines_number(a, "gameplay/sky_light_level", 15) and _timelines_says(a, "gameplay/monsters_burn", "true")
        said = said_one(a, "time of x:mine set noon")
        assert said["translate"] == "commands.time.set.time_marker" and a.clocks[2][0] == 250, (said, a.clocks)
        assert _timelines_number(a, "gameplay/sky_light_level", 0) and _timelines_says(a, "gameplay/monsters_burn", "false")
        assert _timelines_says(a, "gameplay/fast_lava", "true")
        nether = 'execute in the_nether if predicate {type:environment_attribute_check,attribute:"visual/moon_phase",value:"full_moon"}'
        assert said_one(a, nether)["translate"] == "commands.execute.conditional.pass"
        # The sky is dark to whoever asks: a detector of daylight has nothing to say at noon.
        run_command(a, "setblock 3 -58 3 daylight_detector")
        step_game(a, 21)
        assert _tags_holds(a, "block 3 -58 3 daylight_detector[power=0]")
        run_command(a, "time of x:mine set 100")
        step_game(a, 21)
        assert _tags_holds(a, "block 3 -58 3 daylight_detector[power=15]")
        assert said_one(a, "time of x:mine pause")["translate"] == "commands.time.pause" and a.clocks[2][2] == 0.0
        at = a.clocks[2][0]
        w.stop()
        a, told = _timelines_join(w.start())
        assert a.clocks[2] == (at, 0.0, 0.0), a.clocks
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        a, told = _timelines_join(w.start())
        assert set(a.clocks) == {0, 1} and "x:pulse" not in told["registries"]["minecraft:timeline"]
        assert run_command(a, "time of x:mine pause")["said"][0]["color"] == "red"
        with open(os.path.join(w.path, "world.json")) as f:
            assert set(json.load(f)["time"]["clocks"]) == {"minecraft:overworld", "minecraft:the_end"}


def _timelines_overworld(**attributes) -> str:
    """dimension_type/overworld.json: the jar's, but for some attributes ("gameplay_bed_rule": gameplay/bed_rule)."""
    return json.dumps({
        "ambient_light": 0.0, "coordinate_scale": 1.0, "default_clock": "overworld", "has_ceiling": False, "has_ender_dragon_fight": False,
        "has_skylight": True, "height": 384, "infiniburn": "#infiniburn_overworld", "logical_height": 384, "min_y": -64,
        "monster_spawn_block_light_limit": 0, "monster_spawn_light_level": {"type": "uniform", "max_inclusive": 7, "min_inclusive": 0},
        "timelines": "#in_overworld", "attributes": {name.replace("_", "/", 1): what for name, what in attributes.items()}})


@test()
def timelines_a_dimension_is_what_its_type_says():
    """`dimension_type/overworld.json` of a pack: a bed is not slept in and says what the pack has it say, a wet sponge is dry at once,
    and an anchor that is charged is a place to come back to: a click says so once, who dies stands beside it, it has a charge less, and
    is heard to be used - and with none left it is no such place any more."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"minecraft/dimension_type/overworld.json": _timelines_overworld(
            gameplay_bed_rule={"can_sleep": "never", "can_set_spawn": "never", "error_message": "Not here"},
            gameplay_water_evaporates=True, gameplay_respawn_anchor_works=True)})
        srv = w.start(gamemode="survival")
        a, b, ida, idb = hurt_start(srv)
        x, y, z = int(SPAWN[0]) + 2, int(SPAWN[1]), int(SPAWN[2])
        seq = iter(range(1, 100))
        a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
        run_command(a, "time set 18000")
        run_command(a, f"setblock {x} {y} {z + 2} red_bed[facing=south]")
        run_command(a, f"setblock {x} {y} {z + 3} red_bed[facing=south,part=head]")
        mark = len(b.chat)
        click(b, (x, y, z + 2), 1, seq=next(seq))
        settle(a, b)
        assert [m[1] for m in b.chat[mark:]] == ["Not here"], b.chat[mark:]
        run_command(a, f"setblock {x + 1} {y} {z + 1} wet_sponge")
        assert _tags_holds(a, f"block {x + 1} {y} {z + 1} sponge")
        # ---- the anchor
        anchor = (x, y, z - 2)
        run_command(a, "setblock {} {} {} respawn_anchor[charges=1]".format(*anchor))
        _bob_gets(a, b, "stick", 1)
        mark, heard = len(b.chat), len(b.sounds)
        for _ in range(2):
            click(b, anchor, 1, seq=next(seq))
            settle(a, b)
        assert [m[1] for m in b.chat[mark:]] == [tr("block.minecraft.set_spawn")], b.chat[mark:]
        assert [s[0] for s in b.sounds[heard:]] == [mc.SOUND["kBlockRespawnAnchorSetSpawn"]], b.sounds[heard:]
        for charged in (True, False):
            run_command(a, "kill Bob")
            settle(b)
            heard = len(b.sounds)
            back = come_back(b)["teleport"]["pos"]
            settle(a, b)
            beside = back == (anchor[0] + 0.5, float(anchor[1]), anchor[2] - 0.5)
            assert beside is charged, (back, charged)
            assert ((mc.SOUND["kBlockRespawnAnchorDeplete"], 4, tuple(map(float, anchor))) in [s[:3] for s in b.sounds[heard:]]) is charged, b.sounds[heard:]
            assert _tags_holds(a, "block {} {} {} respawn_anchor[charges=0]".format(*anchor))


@test(gamemode="survival")
def timelines_an_anchor_works_in_the_nether(srv: Server):
    """A respawn anchor in the nether is charged and clicked: it does not blow up, and is where its player comes back to."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 4.5 0 0")
    a.send("player_loaded")
    settle(a)
    run_command(a, "fill 0 69 0 16 69 16 minecraft:obsidian")
    run_command(a, "setblock 8 70 7 respawn_anchor[charges=2]")
    booms, chat = len(a.explosions), len(a.chat)
    click(a, (8, 70, 7), 1, seq=1)
    collect(a)
    assert len(a.explosions) == booms and [m[1] for m in a.chat[chat:]] == [tr("block.minecraft.set_spawn")], a.chat[chat:]
    a.mark_chat_read()
    run_command(a, "kill @s")
    back = come_back(a)["teleport"]["pos"]
    assert back == (8.5, 70.0, 6.5) and a.dimension == "minecraft:the_nether", (back, a.dimension)
    a.send("player_loaded")
    settle(a)
    assert _tags_holds(a, "block 8 70 7 respawn_anchor[charges=1]")
