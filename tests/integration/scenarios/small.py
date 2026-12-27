# SPDX-License-Identifier: GPL-3.0-or-later
# /tag, /enchant, /random, /spreadplayers, /fetchprofile, /stopwatch (src/server/commands/assorted.hpp and what lies beside it). What
# their arguments are read as, and the spread by itself, is tests/unit/commands/small_test.cpp's; the same lines are compared with a
# vanilla server by tools/vanilla/record_steps/small.py.


def _small_words(m) -> str:
    """What a command answers, in words: its key without "commands.", and each argument; a failure with a "!" in front."""
    if not isinstance(m, dict):
        return str(m)
    if m.get("color") == "red" and m.get("extra") and not m.get("text"):
        return "! " + _small_words(m["extra"][0])
    if key := m.get("translate"):
        return " ".join([key.removeprefix("commands.")] + [_small_words(w) for w in m.get("with", [])]) + "".join(map(_small_words, m.get("extra", [])))
    return str(m.get("text", "")) + "".join(_small_words(x) for x in m.get("extra", []))


def _small(a: Client, line: str, others: tuple = ()) -> str:
    """The one answer to this line, in words. (It may come some loops later: whom it names may be in another dimension.)"""
    (said,) = reaches(a, line, others)
    a.mark_chat_read()
    return _small_words(said)


def _small_wrong(a: Client, line: str) -> str:
    """What is wrong with a line that cannot be read: its second message says where."""
    said = run_command(a, line)["said"]
    assert len(said) == 2 and _small_words(said[1]).endswith("command.context.here"), (line, said)
    return _small_words(said[0])


def _small_two(srv: Server) -> list:
    """Alice, an operator, and Bob, who is none."""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    settle(a, b)
    return [a, b]


def _small_to_nether(a: Client, b: Client) -> None:
    b.order = []
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    pass_ticks((a, b), lambda got: a.said(mark))
    a.mark_chat_read()


@test()
def small_tags_are_given_listed_and_taken(srv: Server):
    """/tag (TagCommand): a tag is had once, and there are a thousand and twenty-four at the most; `list` has those of all it names in the
    order of the alphabet, each once, and counts who has any - of nobody it is always "0 entities"; `tag=` finds who has one, and
    `remove` suggests what there is to take."""
    a = wet_start(srv)
    for x in (4, 6):
        run_command(a, f'summon pig {x}.5 -60 12.5 {{{NO_SPEED},CustomName:"P{x}"}}')
    pig, both = "@e[type=pig,name=P4]", "@e[type=pig]"
    assert _small(a, f"tag {pig} list") == "tag.list.multiple.empty 0"
    assert _small(a, f"tag {both} list") == "tag.list.multiple.empty 0"
    assert _small(a, f"tag {pig} add red") == "tag.add.success.single red P4"
    assert _small(a, f"tag {pig} add red") == "! tag.add.failed"
    assert _small(a, f"tag {pig} add Blue") == "tag.add.success.single Blue P4"
    assert _small(a, f"tag {pig} list") == "tag.list.single.success P4 2 Blue, red"
    assert _small(a, f"tag {both} list") == "tag.list.single.success P4 2 Blue, red"       # (who has none is not among them)
    assert _small(a, f"tag {both} add red") == "tag.add.success.single red P6"
    assert _small(a, f"tag {both} add green") == "tag.add.success.multiple green 2"
    assert _small(a, f"tag {both} list") == "tag.list.multiple.success 2 3 Blue, green, red"
    assert _small(a, "tag @e[tag=Blue] list") == "tag.list.single.success P4 3 Blue, green, red"
    assert suggestions(a, f"/tag {both} remove ")[2] == ["Blue", "green", "red"]
    assert suggestions(a, f"/tag {both} remove r")[2] == ["red"]
    assert _small(a, f"tag {both} remove Blue") == "tag.remove.success.single Blue P4"
    assert _small(a, f"tag {both} remove Blue") == "! tag.remove.failed"
    assert _small(a, f"tag {both} remove red") == "tag.remove.success.multiple red 2"
    assert _small(a, "tag @e[tag=red] list") == "! argument.entity.notfound.entity"
    many = ",".join(f'"t{i}"' for i in range(1023))
    srv.console(f"summon cow 9.5 -60 12.5 {{{NO_SPEED},Tags:[{many}]}}")
    until(a, lambda got: of_type(a, "kCow"))
    assert _small(a, "tag @e[type=cow] add last") == "tag.add.success.single last entity.minecraft.cow"
    assert _small(a, "tag @e[type=cow] add more") == "! tag.add.failed"
    assert _small(a, "tag @e[type=cow] remove t0") == "tag.remove.success.single t0 entity.minecraft.cow"
    assert _small(a, "tag @e[type=cow] add more") == "tag.add.success.single more entity.minecraft.cow"


@test()
def small_a_players_tags_stay_with_it():
    """A player has its tags in whichever dimension, after its death, and when it comes back to a server that was stopped; one line has
    those of a player here and of one in the nether; who is no operator has no such command."""
    world = tempfile.mkdtemp(prefix="world-small-tags-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a, b = _small_two(srv)
        assert run_command(b, "tag @s add x")["said"][0] == failure(tr("command.unknown.command"))
        assert _small(a, "tag Bob add him") == "tag.add.success.single him Bob"
        assert _small(a, "tag @a add both") == "tag.add.success.multiple both 2"
        run_command(a, "kill Bob")
        until(b, lambda got: b.health <= 0, others=(a,))
        come_back(b)
        b.send("player_loaded")
        settle(a, b)
        a.mark_chat_read()
        assert _small(a, "tag Bob list") == "tag.list.single.success Bob 2 both, him"
        _small_to_nether(a, b)
        assert _small(a, "tag Bob list", (b,)) == "tag.list.single.success Bob 2 both, him"
        assert _small(a, "tag @a list", (b,)) == "tag.list.multiple.success 2 2 both, him"
        assert _small(a, "tag @a add third", (b,)) == "tag.add.success.multiple third 2"
        assert _small(a, "tag @a remove him", (b,)) == "tag.remove.success.single him Bob"
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        a, b = srv.client(), srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert _small(a, "tag @s list") == "tag.list.single.success Alice 2 both, third"
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def small_enchant_what_is_held(srv: Server):
    """/enchant (EnchantCommand): what lies in the main hand, by a level there is, if the enchantment is one for it and goes with those it
    has - of one target each refusal by its name, of many the others go on; whoever sees a mob sees that its sword shines."""
    a = wet_start(srv)
    on = lambda who="@s": _small(a, f"data get entity {who} " + ("SelectedItem" if who == "@s" else "equipment.mainhand"))
    assert _small(a, "enchant @s sharpness") == "! enchant.failed.itemless Alice"
    run_command(a, "item replace entity @s weapon with diamond_sword")
    assert _small(a, "enchant @s sharpness 6") == "! enchant.failed.level 6 5"
    assert _small(a, "enchant @s sharpness 5") == "enchant.success.single enchantment.minecraft.sharpness enchantment.level.5 Alice"
    assert '"minecraft:sharpness": 5' in on(), on()
    assert a.slots[36] == (I["kDiamondSword"], 1, {"kEnchantments": {ENCHANTMENT["minecraft:sharpness"]: 5}}), a.slots[36]
    for no in ("smite", "sharpness 2", "protection"):       # (they shut each other out; it is there; it is for armour)
        assert _small(a, f"enchant @s {no}") == "! enchant.failed.incompatible Diamond Sword", no
    assert _small(a, "enchant @s vanishing_curse") == "enchant.success.single enchantment.minecraft.vanishing_curse Alice"
    assert '"minecraft:vanishing_curse": 1' in on(), on()
    said = run_command(a, "enchant @s mending")["said"][0]
    assert said["with"][0] == {"translate": "enchantment.minecraft.mending", "color": "gray"}, said
    assert run_command(a, "enchant @s unbreaking 0")["said"][0]["with"][0]["extra"] == [" ", {"translate": "enchantment.level.0"}]
    assert "unbreaking" not in on(), on()                   # (of level nought it is done, and does nothing)
    assert _small_wrong(a, "enchant @s sharp") == "! argument.resource.not_found minecraft:sharp minecraft:enchantment"
    assert _small_wrong(a, "enchant @s sharpness -1") == "! argument.integer.low 0 -1"

    # ---- a mob, a thing, and several
    run_command(a, f'summon zombie 4.5 -60 12.5 {{{NO_SPEED},Tags:[t],equipment:{{mainhand:{{id:"minecraft:iron_sword"}}}}}}')
    run_command(a, f"summon pig 7.5 -60 12.5 {{{NO_SPEED},Tags:[t]}}")
    run_command(a, 'summon item 9.5 -60 12.5 {Tags:[t],Item:{id:"minecraft:iron_sword"}}')
    step_game(a, 2)
    (zombie,) = of_type(a, "kZombie").values()
    before = zombie.equipment[0]
    assert _small(a, "enchant @e[type=pig] looting") == "! enchant.failed.itemless Pig"
    assert _small(a, "enchant @e[type=item] looting") == "! enchant.failed.entity Iron Sword"
    assert _small(a, "enchant @e[tag=t] looting 3") == \
        "enchant.success.single enchantment.minecraft.looting enchantment.level.3 entity.minecraft.zombie"
    step_game(a, 2)
    assert zombie.equipment[0] != before, zombie.equipment
    assert '"minecraft:looting": 3' in on("@e[type=zombie,limit=1]")
    assert _small(a, "enchant @e[tag=t] looting 3") == "! enchant.failed"
    assert _small(a, "enchant @e[tag=t,type=zombie] looting 3") == "! enchant.failed.incompatible Iron Sword"
    run_command(a, "item replace entity @s weapon with diamond_sword")
    assert _small(a, "enchant @e unbreaking 2") == "enchant.success.multiple enchantment.minecraft.unbreaking enchantment.level.2 2"


_SMALL_MASK = (1 << 64) - 1


def _small_mix(z: int) -> int:
    """RandomSupport.mixStafford13"""
    z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9 & _SMALL_MASK
    z = (z ^ z >> 27) * 0x94D049BB133111EB & _SMALL_MASK
    return z ^ z >> 31


def _small_draws(seed: int, name: str | None, bound: int, n: int) -> list:
    """The first `n` numbers below `bound` of the sequence of that name (RandomSequence.createSequence, XoroshiroRandomSource.nextInt)."""
    lo = (seed ^ 0x6A09E667F3BCC909) & _SMALL_MASK
    hi = lo + 0x9E3779B97F4A7C15 & _SMALL_MASK
    if name is not None:
        digest = hashlib.md5(name.encode()).digest()
        lo, hi = lo ^ int.from_bytes(digest[:8], "big"), hi ^ int.from_bytes(digest[8:], "big")
    lo, hi = _small_mix(lo), _small_mix(hi)
    turn = lambda v, by: (v << by | v >> 64 - by) & _SMALL_MASK
    out = []
    while len(out) < n:
        drawn = turn(lo + hi & _SMALL_MASK, 17) + lo & _SMALL_MASK
        hi ^= lo
        lo, hi = turn(lo, 49) ^ hi ^ hi << 21 & _SMALL_MASK, turn(hi, 28)
        scaled = (drawn & 0xFFFFFFFF) * bound
        if scaled & 0xFFFFFFFF >= (1 << 32) % bound:
            out.append(scaled >> 32)
    return out


@test(level_seed=20261226)
def small_random_numbers_and_sequences(srv: Server):
    """/random (RandomCommand): a number of the range, told to who asks or - `roll` - to everybody in every dimension; a sequence of a
    name gives what the seed and the name say, from where it was left, and anew when it is reset - by a salt, without the world's seed,
    without its name; who may do what."""
    a, b = _small_two(srv)
    drawn = {int(_small(a, "random value 1..3").split()[1]) for _ in range(40)}
    assert drawn == {1, 2, 3}, drawn
    value = lambda line: int(_small(a, line).split()[1])
    assert -5 <= value("random value -5..-4") <= -4 and value("random value ..-2147483647") <= -2147483647
    assert _small(a, "random value 5") == "! random.error.range_too_small"
    assert value("random value 1..") >= 1
    assert _small(a, "random value 0..") == "! random.error.range_too_large"
    assert _small(a, "random value ..0") == "! random.error.range_too_large"
    assert _small_wrong(a, "random value 3..1") == "! argument.range.swapped"
    assert _small_wrong(a, "random value 1.5") == "! parsing.int.invalid 1.5"

    # ---- anybody's: a number. An operator's: a sequence, and to begin one anew.
    assert _small(b, "random value 7..8") in ("random.sample.success 7", "random.sample.success 8")
    assert _small_wrong(b, "random value 7..8 a:b") == "! command.unknown.argument"
    assert _small_wrong(b, "random reset *") == "! command.unknown.argument"
    assert list(b.commands["children"]["random"]["children"]) == ["value", "roll"]
    assert list(a.commands["children"]["random"]["children"]) == ["value", "roll", "reset"]
    range_node = a.commands["children"]["random"]["children"]["value"]["children"]["range"]
    assert range_node["parser"] == "kIntRange" and range_node["children"]["sequence"]["suggestions"] == "minecraft:ask_server", range_node

    # ---- sequences
    draw = lambda name, n=5: [value(f"random value 0..999 {name}") for _ in range(n)]
    assert draw("small:one") == _small_draws(20261226, "small:one", 1000, 5)
    assert draw("small:one") == _small_draws(20261226, "small:one", 1000, 10)[5:]
    assert suggestions(a, "/random value 1..2 ")[2] == ["small:one"]
    assert _small(a, "random reset small:one") == "random.reset.success small:one"
    assert draw("small:one") == _small_draws(20261226, "small:one", 1000, 5)
    assert _small(a, "random reset small:one -7") == "random.reset.success small:one"
    assert draw("small:one") == _small_draws(20261226 ^ -7, "small:one", 1000, 5)
    assert _small(a, "random reset small:one 5 false") == "random.reset.success small:one"
    assert draw("small:one") == _small_draws(5, "small:one", 1000, 5)
    assert _small(a, "random reset small:one 5 false false") == "random.reset.success small:one"
    assert draw("small:one") == _small_draws(5, None, 1000, 5)
    assert _small(a, "random value 5 small:two") == "! random.error.range_too_small"        # (and it is there all the same)
    assert _small(a, "random reset *") == "random.reset.all.success 2"
    assert _small(a, "random reset *") == "random.reset.all.success 0"
    assert draw("small:two") == _small_draws(20261226, "small:two", 1000, 5)
    assert _small(a, "random reset * 9 false true") == "random.reset.all.success 1"
    assert draw("small:two") == _small_draws(9, "small:two", 1000, 5)

    # ---- told to everybody, wherever they are
    _small_to_nether(a, b)
    a.mark_chat_read()
    marks = len(a.chat), len(b.chat)
    b.send("chat_command", mc.mc_str("random roll 4..5"))
    pass_ticks((a, b), lambda got: a.said(marks[0]) and b.said(marks[1]))
    assert a.said(marks[0]) == b.said(marks[1]), (a.said(marks[0]), b.said(marks[1]))
    assert _small_words(a.said(marks[0])[0]) in ("random.roll Bob 4 4 5", "random.roll Bob 5 4 5")


@test()
def small_spread_players_over_the_ground(srv: Server):
    """/spreadplayers (SpreadPlayersCommand): everybody in the middle of a block, on ground, no two nearer than was asked - teams as one;
    `under` a height; round the middle of the block that a whole number names (Vec2Argument.vec2); too many for the space, or a height below the world, and nobody is moved."""
    a = wet_start(srv)
    for i in range(6):
        run_command(a, f"summon pig {i}.5 -60 12.5 {{NoAI:1b,Tags:[s]}}")      # (nobody pushes it from where it is put)
    where = lambda: sorted(p.pos for p in of_type(a, "kPig").values())
    put = where()

    def spread(line: str) -> list:
        said = _small(a, "spreadplayers " + line).split()
        step_game(a, 3)
        return said
    assert spread("8 8 5 1 false @e[tag=s]")[:5] == ["!", "spreadplayers.failed.entities", "6", "8.5", "8.5"]
    assert spread("8 8 0 5 false @e[tag=nobody]") == ["!", "argument.entity.notfound.entity"]
    assert spread("8 8 0 5 under -65 false @e[tag=s]") == ["!", "spreadplayers.failed.invalid.height", "-65", "-64"]
    assert where() == put, where()
    for wrong in ("8 8 -1 5 false @s", "8 8 0 0 false @s"):
        assert _small_wrong(a, "spreadplayers " + wrong).startswith("! argument.float.low"), wrong

    said = spread("8 8 3 12 false @e[tag=s]")
    assert said[:4] == ["spreadplayers.success.entities", "6", "8.5", "8.5"] and float(said[4]) >= 3, said
    at = where()
    assert at != put and len(at) == 6
    for x, y, z in at:
        assert y == -60 and x % 1 == z % 1 == 0.5 and -3.5 <= x <= 20.5 and -3.5 <= z <= 20.5, at
    # (They are put into the middles of the blocks where they lie: that may be a block and a half less than was asked.)
    assert min(math.dist(p, q) for i, p in enumerate(at) for q in at[:i]) > 3 - 1.5, at

    # ---- on a roof, and under it
    run_command(a, "fill -8 -50 -8 24 -50 24 stone")
    spread("8 8 1 12 false @e[tag=s]")
    assert {y for _, y, _ in where()} == {-49}, where()
    spread("8 8 1 12 under -50 false @e[tag=s]")
    assert {y for _, y, _ in where()} == {-60}, where()
    # ---- those of no team are one, and so is whoever is no player: all of them in one place, which no other is near
    assert spread("8 8 1 12 true @e[tag=s]") == ["spreadplayers.success.teams", "1", "8.5", "8.5", "Infinity"]
    assert len(set(where())) == 1, where()
    # ---- one alone, and the player that says it
    got = run_command(a, "spreadplayers ~ ~ 0 5 false @s")
    assert [_small_words(m) for m in got["said"]] == ["spreadplayers.success.entities 1 8.5 8.5 0.00"], got["said"]
    (tp,) = got["teleports"]
    assert tp["pos"][1] == -49 and tp["pos"][0] % 1 == 0.5 and tp["relative"] == 0, tp


@test()
def small_spread_waits_for_ground_that_is_not_there(srv: Server):
    """Far from everybody no chunk is in the world: the game goes on until they are, and then the one who asked for it is told and everybody
    is there. One of them comes from the nether: the line's level is where they go."""
    a, b = _small_two(srv)
    srv.console("op Bob")
    pass_ticks((a, b), lambda got: b.permission_level == 4)
    _small_to_nether(a, b)
    heard = len(b.chat)
    run_command(a, "summon armor_stand 8.5 -60 11.5 {Tags:[far]}")
    before = len(b.respawns)
    b.order = []
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("spreadplayers 6000 -6000 20 100 false @e[type=!pig]"))
    there = {}

    def read(got: list) -> bool:
        for c, name, r in got:
            if name == "player_position":
                tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()), "rot": (r.f32(), r.f32()), "relative": r.i32()}
                accept_teleport(c, tp)
                there[c] = tp["pos"]
        got.clear()
        return len(there) == 2 and bool(a.said(mark))
    pass_ticks((a, b), read, ticks=2000)
    said = _small_words(a.said(mark)[0]).split()
    assert said[:4] == ["spreadplayers.success.entities", "3", "6000.5", "-5999.5"] and float(said[4]) >= 20, said
    assert len(b.respawns) == before + 1, "he is in the overworld again"
    for x, y, z in there.values():
        assert 5900 <= x <= 6101 and -6100 <= z <= -5899 and y == -60, there
    assert math.dist(*there.values()) > 20 - 1.5, there
    # The operators are told of it as of any line, however late it is done.
    pass_ticks((a, b), lambda got: any("spreadplayers.success" in json.dumps(m) for m in b.said(heard)))
    assert [m["translate"] for m in b.said(heard) if "spreadplayers.success" in json.dumps(m)] == ["chat.type.admin"], b.said(heard)


@test()
def small_spreads_that_wait_beside_each_other(srv: Server):
    """Two of them wait at once and each is answered; who has left the server meanwhile is sent nowhere, and is counted; where nothing can be
    stood on it is given up, with vanilla's words, when so many chunks have been looked at in vain."""
    a, b = _small_two(srv)
    for i in range(40):
        a.send("chat_command", mc.mc_str(f"summon armor_stand {i % 8}.5 -60 {10 + i // 8}.5 {{Tags:[s{i % 2}]}}"))
        if i % 5 == 4:
            pass_ticks((a, b), lambda got: True)
    until(a, lambda got: len(of_type(a, "kArmorStand")) == 40, others=(b,))
    a.mark_chat_read()
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("spreadplayers 6000 6000 4 60 false @e[tag=s0]"))
    a.send("chat_command", mc.mc_str("spreadplayers -6000 6000 0 60 false Bob"))
    pass_ticks((a, b), lambda got: True)        # (he is there when the line is read, and not when his place is found - or a moment longer)
    b.close()
    pass_ticks((a,), lambda got: len(a.said(mark)) >= 2, ticks=2000)
    said = sorted(_small_words(m).rsplit(" ", 1)[0] for m in a.said(mark))
    assert said == ["spreadplayers.success.entities 1 -5999.5 6000.5", "spreadplayers.success.entities 20 6000.5 6000.5"], said
    until(a, lambda got: len(of_type(a, "kArmorStand")) == 20)
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("spreadplayers 20000 20000 0 9000 under -62 false @e[tag=s1]"))
    pass_ticks((a,), lambda got: a.said(mark), ticks=4000)
    assert _small_words(a.said(mark)[0]).startswith("! spreadplayers.failed.entities 20 20000.5 20000.5 "), a.said(mark)
    assert len(of_type(a, "kArmorStand")) == 20


@test()
def small_what_waits_is_not_done_at_a_stop():
    """The server stops while a spread looks for ground and Mojang is asked: whoever typed either is told that it is not done, and the log has
    both by their whole lines."""
    mock = _SmallMojang()
    srv = Server(EXE, session_server=mock.url, profile_server=mock.url)
    try:
        a, b = _small_two(srv)
        mock.open.clear()
        lines = ("fetchprofile name Carol", "spreadplayers 9000 9000 0 9000 under -62 false @s")
        for line in lines:
            a.send("chat_command", mc.mc_str(line))
        pass_ticks((a, b), lambda got, n=[0]: n.append(0) or len(n) > 5)
        assert srv.stop() == 0, srv.read_log()
        log = srv.read_log()
        for line in lines:
            assert log.count(f"the server stops, and this is not done: /{line}") == 1, (line, log)
        os.unlink(srv.log.name)
        srv = None
    finally:
        mock.open.set()
        if srv:
            srv.stop()
        mock.stop()


class _SmallMojang(MockSessionServer):
    """The two services `/fetchprofile` asks: it knows Carol by her name and by her UUID, and `open` holds it up."""
    CAROL = "c" * 32

    def __init__(self):
        super().__init__()
        outer, self.asked, self.open = self, [], threading.Event()
        self.open.set()

        def do_GET(h):
            outer.asked.append(h.path)
            outer.open.wait(20)
            body = {"/users/profiles/minecraft/carol": {"id": outer.CAROL, "name": "Carol"},
                    f"/session/minecraft/profile/{outer.CAROL}?unsigned=false": {
                        "id": outer.CAROL, "name": "Carol", "properties": [{"name": "textures", "value": "dGV4", "signature": "c2ln"}], "profileActions": []}}.get(h.path)
            text = json.dumps(body or {"errorMessage": "Couldn't find any profile"}).encode()
            h.send_response(200 if body else 404)
            h.send_header("Content-Length", str(len(text)))
            h.end_headers()
            try:
                h.wfile.write(text)
            except OSError:     # (a server that has stopped meanwhile waits for nothing)
                pass
        self.httpd.RequestHandlerClass.do_GET = do_GET


def _small_profile(key: str, whose, profile: str, head: dict, text: str) -> dict:
    """What is said of a profile: what a click copies, gives, summons, and copies as a text."""
    def way(what: str, action: str, value: str, *args) -> dict:
        return tr("chat.square_brackets", tr("commands.fetchprofile." + what, *args) | {
            "color": "green", "click_event": {"action": action, "value" if action == "copy_to_clipboard" else "command": value}})
    return tr(f"commands.fetchprofile.{key}.success", whose, {"text": "", "extra": [
        way("copy_component", "copy_to_clipboard", profile), " ",
        way("give_item", "run_command", f"give @s minecraft:player_head[profile={profile}]"), " ",
        way("summon_mannequin", "run_command", "summon minecraft:mannequin ~ ~ ~ {profile:" + profile + "}"), " ",
        way("copy_text", "copy_to_clipboard", text, head | {"color": "white"})]})


@test()
def small_fetch_a_profile():
    """/fetchprofile (FetchProfileCommand): Mojang is asked, and the game does not wait for it; who is known is not asked for again; whom
    nobody knows is none. Of who stands there it is the profile that player came with, of a pig there is none."""
    mock = _SmallMojang()
    srv = Server(EXE, session_server=mock.url, profile_server=mock.url)
    try:
        a, b = _small_two(srv)
        ints = "[I;" + ",".join(["-858993460"] * 4) + "]"
        profile = '{id:' + ints + ',name:"Carol",properties:[{name:"textures",signature:"c2ln",value:"dGV4"}]}'
        head = {"player": {"id": mc.IntArray([-858993460] * 4), "name": "Carol", "properties": [{"name": "textures", "value": "dGV4", "signature": "c2ln"}]}}
        mock.open.clear()
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("fetchprofile name CAROL"))
        deadline = time.time() + 20
        while not mock.asked:
            assert time.time() < deadline, "nobody was asked"
            time.sleep(0.01)
        pass_ticks((a, b), lambda got, n=[0]: n.append(0) or len(n) > 8)
        assert a.said(mark) == [], a.said(mark)
        mock.open.set()
        pass_ticks((a, b), lambda got: a.said(mark))
        assert a.said(mark) == [_small_profile("name", "CAROL", profile, head, "{player:" + profile + "}")], a.said(mark)
        asked = ["/users/profiles/minecraft/carol", f"/session/minecraft/profile/{mock.CAROL}?unsigned=false"]
        assert mock.asked == asked, mock.asked
        uuid = "cccccccc-cccc-cccc-cccc-cccccccccccc"
        assert reaches(a, "fetchprofile id " + uuid) == [_small_profile("id", uuid, profile, head, "{player:" + profile + "}")]
        assert _small(a, "fetchprofile name CAROL").startswith("fetchprofile.name.success") and mock.asked == asked, mock.asked
        assert _small(a, "fetchprofile name Nobody") == "! fetchprofile.name.failure Nobody"
        assert _small(a, "fetchprofile id 1-2-3-4-5") == "! fetchprofile.id.failure 00000001-0002-0003-0004-000000000005"
        n = len(mock.asked)
        assert _small(a, "fetchprofile name no name at all") == "! fetchprofile.name.failure no name at all" and len(mock.asked) == n
        assert _small_wrong(a, "fetchprofile id Carol") == "! argument.uuid.invalid"

        # ---- many want to know one thing: it is asked once. And she goes to the nether before it is there, where she is told - of a line
        # of the overworld's and of one that was the nether's from the start.
        mock.open.clear()
        for line in ("fetchprofile id 5-5-5-5-5", "execute in minecraft:the_nether run fetchprofile id 5-5-5-5-5", "fetchprofile id 5-5-5-5-5"):
            a.send("chat_command", mc.mc_str(line))
        deadline = time.time() + 20
        while len(mock.asked) == n:
            assert time.time() < deadline, "nobody was asked"
            time.sleep(0.01)
        pass_ticks((a, b), lambda got, n=[0]: n.append(0) or len(n) > 5)
        cross_over(a, "execute in minecraft:the_nether run tp @s 5.5 70 8.5")
        a.send("player_loaded")
        a.mark_chat_read()
        mark = len(a.chat)
        mock.open.set()
        pass_ticks((a, b), lambda got: len(a.said(mark)) >= 3)
        assert [_small_words(m) for m in a.said(mark)] == ["! fetchprofile.id.failure 00000005-0005-0005-0005-000000000005"] * 3, a.said(mark)
        assert len(mock.asked) == n + 1, mock.asked[n:]
        n += 1
        cross_over(a, "execute in minecraft:overworld run tp @s 8.5 -60 8.5")
        a.send("player_loaded")
        settle(a, b)
        a.mark_chat_read()

        # ---- who stands there, here and in the nether
        def of(name: str) -> tuple:
            numbers = struct.unpack(">4i", bytes.fromhex(mc.offline_uuid(name)))
            return "{id:[I;%d,%d,%d,%d],name:\"%s\"}" % (*numbers, name), {"player": {"id": mc.IntArray(numbers), "name": name}}
        for name in ("Alice", "Bob"):
            if name == "Bob":
                _small_to_nether(a, b)
            said, shows = of(name)
            got = reaches(a, "fetchprofile entity " + name, (b,))
            assert got == [_small_profile("entity", player_name(name), said, shows, "{player:" + said + "}")], got
        run_command(a, "summon pig 8.5 -60 12.5 {NoAI:1b}")
        assert _small(a, "fetchprofile entity @e[type=pig,limit=1]", (b,)) == "! fetchprofile.no_profile entity.minecraft.pig"
        assert len(mock.asked) == n, mock.asked[n:]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        mock.stop()


@test()
def small_stopwatches_run_on():
    """/stopwatch (StopwatchCommand): made once, asked, begun anew, taken away - by the clock, in a game that stands still too; and one
    has run as long when the server is started again as it had when it stopped, and no longer."""
    world = tempfile.mkdtemp(prefix="world-small-watch-")
    srv = None
    ran = lambda a, name="race": float(_small(a, f"stopwatch query {name}").split()[2])
    try:
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        assert _small(a, "stopwatch query race") == "! stopwatch.does_not_exist minecraft:race"
        assert _small(a, "stopwatch create race") == "stopwatch.create.success minecraft:race"
        assert _small(a, "stopwatch create minecraft:race") == "! stopwatch.already_exists minecraft:race"
        assert _small(a, "stopwatch create b:other") == "stopwatch.create.success b:other"
        assert suggestions(a, "/stopwatch query ra")[2] == ["minecraft:race"] and suggestions(a, "/stopwatch remove ")[2] == ["b:other", "minecraft:race"]
        first = ran(a)
        time.sleep(0.1)  # (it goes by the clock, and ticks that are asked for come faster than that)
        assert ran(a) > first + 0.05
        assert _small(a, "stopwatch query race 1000").startswith("stopwatch.query minecraft:race ")
        assert _small(a, "stopwatch remove b:other") == "stopwatch.remove.success b:other"
        for what in ("restart", "remove", "query"):
            assert _small(a, f"stopwatch {what} b:other") == "! stopwatch.does_not_exist b:other", what
        before = ran(a)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        with open(os.path.join(world, "world.json"), encoding="utf-8") as f:
            all_of_it = json.load(f)
        kept = all_of_it["stopwatches"]
        assert list(kept) == ["minecraft:race"] and kept["minecraft:race"] >= before * 1000 - 1, (kept, before)
        kept["minecraft:race"] = 3_600_000          # (an hour, so that a slow machine is nothing beside it)
        with open(os.path.join(world, "world.json"), "w", encoding="utf-8") as f:
            json.dump(all_of_it, f)
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        assert 3600 <= ran(a) < 3700, ran(a)
        assert _small(a, "stopwatch restart race") == "stopwatch.restart.success minecraft:race" and ran(a) < 100
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
