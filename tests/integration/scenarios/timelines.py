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
        collect(a, ticks)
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
        collect(a, 20)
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
        """What passes between an armorer and who buys, but emeralds: of fourteen, two trades each of three: all three come but for once in a million."""
        out = set()
        for _ in range(14):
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
    # Where no chunk is, the biome is what the dimension's generator has there: the nether's, and not the overworld's.
    for colour, there in (("#330808", "pass"), ("#c0d8ff", "fail")):
        said = run_command(a, f'execute in the_nether if predicate {{type:environment_attribute_check,attribute:"visual/fog_color",value:"{colour}"}}')["said"]
        assert f"conditional.{there}" in json.dumps(said), (colour, said)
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
        w.stop()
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
            b.send("client_command", varint(0))
            home = by_portal(b)
            back = home["teleport"]["pos"]
            assert ((0, 0.0) in home["events"]) is not charged, home["events"]        # NO_RESPAWN_BLOCK_AVAILABLE
            b.send("player_loaded")         # (nothing kills who has no level yet)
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


@test()
def timelines_a_nether_with_a_sky_has_the_worlds_weather():
    """`dimension_type/the_nether.json` with a sky and no roof: it rains there when it rains in the overworld, for the weather is one for the
    server, whoever is asked for it; and each of the two levels counts it on with every tick, as vanilla's do."""
    nether = json.loads(_timelines_overworld())
    nether.update({"height": 256, "logical_height": 128, "min_y": 0, "timelines": "#in_nether", "infiniburn": "#infiniburn_nether"})
    del nether["default_clock"]
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"minecraft/dimension_type/the_nether.json": json.dumps(nether)})
        srv = w.start()
        a, b = srv.client(), srv.client()
        join(a, "Alice"), join(b, "Bob")
        a.expect("player_info_update")
        for cl in (a, b):
            cl.send("player_loaded")
        settle(a, b)
        make_op(srv, a, "Alice")
        b.order = []
        a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
        crossed(b, said=False)
        b.send("player_loaded")
        settle(a, b)
        run_command(a, "tick freeze")

        def turns(line: str, level: float, last: tuple) -> None:
            """The weather is set, the game goes on by as many ticks as the sky takes to follow, and both have seen it follow."""
            run_command(a, line)
            settle(a, b, ticks=8)           # (the other game has heard of it)
            b.weather_log.clear()
            step_game(a, 110)
            pass_ticks((a, b), lambda got: b.rain_level == level)
            assert (a.rain_level, b.rain_level) == (level, level), (a.rain_level, b.rain_level)
            assert last in b.weather_log, b.weather_log[-5:]
        turns("weather rain 1000", 1.0, (mc.START_RAINING, 0.0))
        turns("execute in minecraft:the_nether run weather clear 1000", 0.0, (mc.STOP_RAINING, 0.0))
        w.stop()
        with open(os.path.join(w.path, "world.json")) as f:
            kept = json.load(f)["weather"]
        assert kept["clear_weather_time"] == 1000 - 2 * 110 and not kept["raining"], kept


@test(gamemode="survival")
def timelines_an_anchor_is_used_by_who_dies_and_not_by_who_comes_back_whole(srv: Server):
    """Who dies in the overworld comes back beside an anchor in the nether, which has one charge less, once; who comes out of the end alive, through
    the credits, stands there and takes none; and one that `/spawnpoint` named needs no charge at all."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    hears(4, a)
    make_op(srv, a, "Alice")
    nether, beside = "minecraft:the_nether", (8.5, 70.0, 6.5)

    def goes(to: str, x: float, y: float, z: float) -> None:
        cross_over(a, f"execute in {to} run tp @s {x} {y} {z}")
        a.send("player_loaded")
        hears(4, a)

    def charges(n: int) -> bool:
        return said_one(a, f"execute in {nether} if block 8 70 7 respawn_anchor[charges={n}]")["translate"] == "commands.execute.conditional.pass"

    def dies() -> tuple:
        run_command(a, "kill @s")
        a.send("client_command", varint(0))
        back = by_portal(a, ticks=400)
        a.send("player_loaded")
        hears(4, a)
        return back["respawn"]["dimension"], back["teleport"]["pos"]
    goes(nether, 8.5, 70, 4.5)
    run_command(a, "fill 0 69 0 16 69 16 minecraft:obsidian")
    run_command(a, "setblock 8 70 7 respawn_anchor[charges=3]")
    click(a, (8, 70, 7), 1, seq=1)
    hears(4, a)
    goes("minecraft:overworld", 8.5, -60, 8.5)
    heard = len(a.sounds)
    assert dies() == (nether, beside)
    assert charges(2)
    assert [s[0] for s in a.sounds[heard:]].count(mc.SOUND["kBlockRespawnAnchorDeplete"]) == 1, a.sounds[heard:]
    # ---- out of the end, by its portal, alive
    goes("minecraft:the_end", 100.5, 49, 0.5)
    run_command(a, "fill 98 48 -2 102 48 4 minecraft:obsidian")
    run_command(a, "setblock 100 49 3 minecraft:end_portal")
    a.send("chat_command", mc.mc_str("tp 100.5 49 3.5"))
    events = []

    def won(got: list) -> bool:
        for _, name, r in got:
            if name == "game_event":
                events.append(r.u8())
            elif name == "player_position":
                accept_teleport(a, {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                                    "rot": (r.f32(), r.f32()), "relative": r.i32()})
        got.clear()
        return 4 in events                  # WIN_GAME
    pass_ticks((a,), won)
    a.send("client_command", varint(0))
    home = by_portal(a, ticks=400)
    assert (home["respawn"]["dimension"], home["teleport"]["pos"]) == (nether, beside), home
    a.send("player_loaded")
    hears(4, a)
    assert charges(2)
    # ---- one that is named by a command
    run_command(a, "setblock 8 70 7 respawn_anchor[charges=0]")
    run_command(a, f"execute in {nether} run spawnpoint @s 8 70 7")
    for _ in range(2):
        assert dies() == (nether, beside)
        assert charges(0)


@test()
def timelines_a_villagers_day_is_as_long_as_the_day_is():
    """Villager.shouldRestock counts the periods of the timeline `minecraft:day` (Timeline.getPeriodCount): with a pack whose day is forty-eight thousand
    ticks long, one that has restocked twice does not do so again half a day later, though the clock has gone by twenty-four thousand, but on the next."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"minecraft/timeline/day.json": json.dumps({"clock": "overworld", "period_ticks": 48000})})
        a = brain_start(w.start())
        run_command(a, "time set 50500")        # (its second day; and by the timeline of villagers, which is as it was, time to work)
        x, y, z = (math.floor(v) for v in SPAWN)
        run_command(a, f"setblock {x + 3} {y} {z} composter")
        v = _villager(a, _villager_data("farmer") + f",Xp:1,RestocksToday:2,LastRestock:{_game_time(a)}L" + _villager_remembers(job_site=(x + 3, y, z))
                      + _trader_offers(_trader_offer("stick*1", "bone*1", ",maxUses:4,uses:3,demand:5")))
        screen = _trader_click(a, v)
        for works, restocks, uses in ((1, "2", 3), (2, "2", 3), (3, "1", 0)):
            assert _until_by(a, lambda: [s[0] for s in a.sounds].count(mc.SOUND["kEntityVillagerWorkFarmer"]) == works, 1600, 10), "it does not work"
            assert _entity_tag(a, VILLAGER_ONE, "RestocksToday") == restocks, works
            assert [o["uses"] for o in screen["trades"]["offers"]] == [uses], works
            run_command(a, "time add 24000")
