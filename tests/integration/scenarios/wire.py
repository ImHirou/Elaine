# SPDX-License-Identifier: GPL-3.0-or-later
# What a client is told since 26.4, and what it says: an explosion throws by a packet of its own (add_entity_motion), a use is broken off
# (player_action, CANCEL_USE_ITEM). The layouts, field by field, are tests/unit/wire_test.cpp's; who is put out for what it says is
# what_does_not_decode_disconnects' and before_play_nothing_is_answered_unasked's.


@test()
def an_explosion_throws_nobody_that_sits_on_something(srv: Server):
    """ServerExplosion.hurtEntities (26.4): who is in reach is told by what it is thrown (add_entity_motion), in front of the explosion
    itself, and goes by it here too - unless it sits on something (Entity.isPushedByExplosions). What a player steers is that player's to
    throw: she is told of the boat, by its id, and it has no velocity here; the boat that nobody sits in is thrown here, and nobody is
    told. A cart that a player sits in is not steered: it is thrown here, and its passenger hears of the blast and of no push."""
    a, b = boat_pond(srv, "Bob")
    b.ignore = b.ignore | {"block_changed_ack"}

    def blast(x: float, y: float, z: float) -> tuple:
        """A wind charge bursts on the ground here, which hurts nobody. What Bob is told of it: whom it throws by what, and the
        `knockback` of the explosion - by what it throws himself."""
        pushes, blasts = len(b.pushes), len(b.explosions)
        _charge(a, (x, y, z), "0.0d,-1.0d,0.0d")
        for _ in range(6):
            if len(b.explosions) > blasts:
                break
            step_game(a, 1)
            settle(b)
        (burst,) = b.explosions[blasts:]
        assert abs(burst["center"][0] - x) < 0.2 and burst["sound"] == mc.SOUND["kEntityWindChargeWindBurst"], burst
        return b.pushes[pushes:], burst["knockback"]

    # ---- a boat by the pond's eastern bank, and the blast on the bank.
    run_command(a, f"summon oak_boat 14.3 {AFLOAT} 8.5")
    settle(b)
    ((boat, seen),) = of_type(b, "kOakBoat").items()
    _board(b, boat, a)
    assert b.rides() == boat
    before = seen.pos
    ((thrown, by),), own = blast(16.3, -59.2, 8.5)
    assert thrown == boat and by[0] < -0.05 and own is None, (thrown, by, own)
    assert _entity_tag(a, "@e[type=oak_boat,limit=1]", "Motion[0]") == "0.0d"
    step_game(a, 4)
    settle(b)
    assert abs(seen.pos[0] - before[0]) < 1e-6, (before, seen.pos)      # (it is where its client says)

    # ---- he is out of it, and out of reach: it is thrown, and he is told of the blast alone.
    _sneak(b, True, a)
    _sneak(b, False, a)
    assert b.rides() is None
    run_command(a, "tp Bob 8.5 -60 4.5")
    collect(b, teleports=[])
    run_command(a, f"tp @e[type=oak_boat] 14.3 {AFLOAT} 8.5")
    settle(b)
    assert blast(16.3, -59.2, 8.5) == ([], None)
    step_game(a, 4)
    settle(b)
    assert seen.pos[0] < 14.3 - 0.05, seen.pos

    # ---- on his own feet he is thrown, by as much as he is told.
    run_command(a, "tp Bob 20.5 -60 4.5")
    collect(b, teleports=[])
    ((thrown, by),), own = blast(21.6, -59.2, 4.5)
    assert thrown == b.entity_id and own == by and by[0] < -0.05, (thrown, by, own)

    # ---- in a cart he is not, and the cart is.
    run_command(a, "summon minecart 20.5 -60 12.5")
    settle(b)
    ((cart, shown_),) = of_type(b, "kMinecart").items()
    _board(b, cart, a)
    assert b.rides() == cart
    assert blast(21.9, -59.2, 12.5) == ([], None)
    step_game(a, 4)
    settle(b)
    assert shown_.pos[0] < 20.5 - 0.02, shown_.pos


@test(gamemode="survival")
def what_is_used_is_put_down(srv: Server):
    """ServerboundPlayerActionPacket.Action.CANCEL_USE_ITEM (26.4: Player.cancelUsingItem): a bow that is drawn and put down so shoots
    nothing and is not worn, and others see it lowered; let go of (RELEASE_USE_ITEM), it shoots. It is said by who uses nothing, too, and
    comes to nothing."""
    a, b, _, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update", "game_event"}
    USING = mc.DATA["kLivingEntityFlags"]
    using = lambda: a.entities[idb].data.get(USING, (0, 0))[1] & 1     # noqa: E731
    assert said_one(a, "tick freeze") == tr("commands.tick.status.frozen")
    said_one(a, "give Bob bow")
    said_one(a, "give Bob arrow 16")
    settle(a, b)

    def ends(action: int) -> None:
        b.send("player_action", varint(action) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        settle(a, b, ticks=3)

    CANCEL, RELEASE = 7, 6
    ends(CANCEL)
    for seq, action in ((900, CANCEL), (901, RELEASE)):
        use(b, seq, -90.0, 0.0)
        settle(a, b, ticks=25)
        assert using(), "Alice sees him draw"
        ends(action)
        assert not using()
        arrows, bow = len(of_type(a, "kArrow")), server_menu(b)[36]
        assert (arrows, bow) == ((0, (I["kBow"], 1, {})) if action == CANCEL else (1, (I["kBow"], 1, {"kDamage": 1}))), (action, arrows, bow)
