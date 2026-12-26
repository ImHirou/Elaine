# SPDX-License-Identifier: GPL-3.0-or-later
"""/data of what there is (docs/conventions/commands.md, "/data"): what a block entity and an entity of each kind are behind a merge and
behind what is taken away of them, and what who sees them is told. `compare.py records_probe -k data`."""
import mcproto as mc

PARTS = {"data_blocks", "data_entities"}

STAYS = 'attributes:[{id:"minecraft:movement_speed",base:0d}]'

# ---- what is read, changed and read again: (block, its tag as it is set, the merge, paths that are taken away)
BLOCKS = (
    ("chest", "", '{Items:[{Slot:3b,id:"stone",count:5},{Slot:40b,id:"dirt"}],CustomName:"Loot",lock:{items:"stone"}}', ("CustomName", "lock", "Items[0]")),
    ("barrel", '{Items:[{Slot:0b,id:"stone"}]}', '{Items:[{Slot:1b,id:"dirt",count:64}]}', ("Items[]",)),
    ("furnace", "", '{cooking_time_spent:20,cooking_total_time:200,lit_time_remaining:100,lit_total_time:200,Items:[{Slot:1b,id:"coal",count:2}]}', ("Items",)),
    ("hopper", "", '{TransferCooldown:77,Items:[{Slot:4b,id:"stone"}]}', ("TransferCooldown",)),
    ("dispenser", "", '{Items:[{Slot:8b,id:"arrow",count:3}]}', ()),
    ("crafter", "", '{disabled_slots:[I;1,3,3],triggered:1,crafting_ticks_remaining:2}', ("disabled_slots",)),
    ("brewing_stand", "", '{BrewTime:0,Fuel:3,total_fuel:40,Items:[{Slot:0b,id:"potion"}]}', ("Fuel",)),
    ("oak_sign", "", '{front_text:{messages:["a",{text:"b",bold:1b},"",""],color:"red",has_glowing_text:1b},is_waxed:1b}', ("front_text", "is_waxed")),
    ("oak_hanging_sign", "", '{back_text:{messages:["a","b","c","d"]}}', ()),
    ("player_head", "", '{note_block_sound:"minecraft:block.bell.use",custom_name:"Head"}', ("custom_name",)),
    ("white_banner", "", '{patterns:[{pattern:"minecraft:creeper",color:"red"}],CustomName:"Flag"}', ("patterns",)),
    ("comparator", "", "{OutputSignal:7}", ()),
    ("beehive", "", "{flower_pos:[I;1,2,3],bees:[{entity_data:{id:\"minecraft:bee\"},ticks_in_hive:5,min_ticks_in_hive:600000}]}", ("flower_pos",)),
    ("lectern", "", '{Book:{id:"written_book",components:{written_book_content:{title:"T",author:"A",pages:["one","two","three"]}}},Page:2}', ("Page",)),
    ("jukebox", "", '{RecordItem:{id:"music_disc_cat"}}', ()),
    ("campfire", "", '{Items:[{Slot:0b,id:"beef"}],CookingTimes:[I;5,0,0,0],CookingTotalTimes:[I;600,0,0,0]}', ()),
    ("chiseled_bookshelf", "", '{Items:[{Slot:2b,id:"book"}],last_interacted_slot:2}', ("last_interacted_slot",)),
    ("decorated_pot", "", '{sherds:["minecraft:angler_pottery_sherd","minecraft:brick","minecraft:brick","minecraft:brick"],item:{id:"stone",count:2}}', ("sherds", "item")),
    ("command_block", "", '{Command:"say hi",CustomName:"C",TrackOutput:0b,powered:1b}', ("Command",)),
    ("spawner", "", '{SpawnData:{entity:{id:"minecraft:pig"}},Delay:500s,MaxNearbyEntities:3s}', ()),
    ("structure_block", "", '{name:"minecraft:house",sizeX:99,posY:-99,mode:"LOAD",integrity:0.5f}', ("name",)),
    ("jigsaw", "", '{name:"a:b",target:"c:d",joint:"aligned",placement_priority:4}', ()),
    ("beacon", "", '{primary_effect:"minecraft:speed",CustomName:"Light"}', ("CustomName",)),
    ("enchanting_table", "", '{CustomName:"Magic"}', ("CustomName",)),
    ("conduit", "", "{Target:[I;1,2,3,4]}", ("Target",)),
    ("suspicious_sand", "", '{item:{id:"stone"}}', ("item",)),
    ("vault", "", '{config:{activation_range:3d,deactivation_range:4d}}', ()),        # (when it looks again is a time of its world, once it has looked)
    ("creaking_heart", "", "{creaking:[I;1,2,3,4]}", ("creaking",)),
)

# (type, its tag as it is made, the merge, what is asked of it then, paths that are taken away)
ENTITIES = (
    ("pig", STAYS, '{CustomName:{text:"Ham",color:"red"},CustomNameVisible:1b,Glowing:1b,Silent:1b,Health:4f,Age:-300,variant:"minecraft:cold",Tags:["one","two"],data:{k:[1,2]},'
     'Invulnerable:1b,PortalCooldown:9,TicksFrozen:40,AbsorptionAmount:3f,PersistenceRequired:1b,LeftHanded:1b}',
     ("CustomName", "CustomNameVisible", "Health", "Age", "variant", "Tags", "data", "TicksFrozen", "AbsorptionAmount", "LeftHanded", "OnGround"),
     ("CustomName", "Glowing", "Silent", "Health", "Age", "TicksFrozen", "Tags", "data", "variant", "LeftHanded")),
    ("sheep", STAYS, "{Sheared:1b,Color:14b,InLove:200}", ("Sheared", "Color", "InLove"), ("Sheared", "Color")),
    ("creeper", STAYS + ",NoAI:1b", "{powered:1b,Fuse:100s,ExplosionRadius:1b}", ("powered", "Fuse", "ExplosionRadius", "ignited"), ("powered", "Fuse")),
    ("zombie", STAYS + ",IsBaby:0b,NoAI:1b", '{IsBaby:1b,CanBreakDoors:1b,equipment:{mainhand:{id:"iron_sword"},head:{id:"iron_helmet"}},drop_chances:{head:1f}}',
     ("IsBaby", "CanBreakDoors", "equipment", "drop_chances", "Health"), ("IsBaby", "equipment.head", "equipment")),
    ("zoglin", STAYS + ",IsBaby:1b,NoAI:1b", "{IsBaby:0b}", ("IsBaby", 'attributes[{id:"minecraft:attack_damage"}]'), ()),
    ("slime", STAYS + ",Size:1,NoAI:1b", "{Size:3}", ("Size", "Health"), ("Size",)),
    ("villager", STAYS + ',NoAI:1b,VillagerData:{type:"minecraft:plains",profession:"minecraft:none",level:1}',
     '{VillagerData:{type:"minecraft:snow",profession:"minecraft:cleric",level:3},Xp:80,FoodLevel:3b}', ("VillagerData", "Xp", "FoodLevel"), ("Xp",)),
    ("wolf", STAYS + ",NoAI:1b", '{CollarColor:3b,Owner:[I;1,2,3,4],Sitting:1b,variant:"minecraft:ashen"}', ("CollarColor", "Owner", "Sitting", "variant"),
     ("Owner", "Sitting")),
    ("horse", STAYS + ",NoAI:1b,Variant:0", '{Tame:1b,Variant:513,equipment:{saddle:{id:"saddle"}},Temper:50}', ("Tame", "Variant", "equipment", "Temper"), ("Tame", "Variant")),
    ("shulker", "NoAI:1b,Color:16b", "{Color:5b,Peek:50b,AttachFace:1b}", ("Color", "Peek", "AttachFace"), ("Color",)),
    ("enderman", STAYS + ",NoAI:1b", '{carriedBlockState:"minecraft:dirt"}', ("carriedBlockState",), ("carriedBlockState",)),
    ("fox", STAYS + ",NoAI:1b,Type:red", "{Type:snow,Sitting:1b,Trusted:[[I;1,2,3,4]]}", ("Type", "Sitting", "Trusted"), ("Trusted",)),
    ("armor_stand", "", '{Pose:{Head:[10f,20f,30f],LeftArm:[1f,2f,3f]},ShowArms:1b,NoBasePlate:1b,Invisible:1b,DisabledSlots:5,equipment:{chest:{id:"iron_chestplate"}}}',
     ("Pose", "ShowArms", "NoBasePlate", "Invisible", "DisabledSlots", "equipment"), ("Pose.Head", "Pose", "ShowArms", "Invisible", "equipment")),
    ("item", 'Item:{id:"stone",count:2},PickupDelay:32767s', '{Item:{id:"diamond",count:3,components:{damage:0}},Age:100s,Health:3s,Owner:[I;1,2,3,4]}',
     ("Item", "Age", "Health", "PickupDelay", "Owner"), ("Owner", "Age")),
    ("experience_orb", "Value:3s", "{Value:300s,Age:10s,Count:4}", ("Value", "Count", "Health"), ("Value",)),
    ("tnt", "fuse:2000s", "{fuse:1000s}", ("fuse",), ()),
    ("falling_block", 'BlockState:"minecraft:sand",NoGravity:1b,Time:1', '{BlockState:"minecraft:anvil",HurtEntities:1b,FallHurtAmount:2f,FallHurtMax:9,DropItem:0b}',
     ("BlockState", "HurtEntities", "FallHurtAmount", "FallHurtMax", "DropItem", "CancelDrop"), ("BlockState", "FallHurtMax", "HurtEntities")),
    ("arrow", "NoGravity:1b,pickup:1b", '{damage:9d,crit:1b,PierceLevel:2b,pickup:2b,item:{id:"spectral_arrow"}}', ("damage", "crit", "PierceLevel", "pickup", "item", "NoGravity"), ("crit", "PierceLevel")),
    ("snowball", "NoGravity:1b", '{Item:{id:"diamond"}}', ("Item", "NoGravity"), ("Item",)),
    ("chest_minecart", "", '{Items:[{Slot:2b,id:"stone",count:9}],DisplayState:"minecraft:dirt",DisplayOffset:3}', ("Items", "DisplayState", "DisplayOffset"), ("DisplayState", "DisplayOffset")),
    ("command_block_minecart", "", '{Command:"say x"}', ("Command",), ("Command",)),
    ("oak_chest_boat", "", '{Items:[{Slot:26b,id:"stone"}]}', ("Items",), ("Items",)),
    ("end_crystal", "", "{beam_target:[I;1,70,3],ShowBottom:0b}", ("beam_target", "ShowBottom"), ("beam_target", "ShowBottom")),
    ("area_effect_cloud", "Duration:100000,WaitTime:0", '{Radius:5f,RadiusPerTick:0f,potion_contents:{potion:"minecraft:swiftness"}}', ("Radius", "potion_contents", "Duration"), ("potion_contents",)),
)


def plain_of(p, component):
    """A component with nothing of the run's own in it."""
    from records_probe import plain
    return plain(component, p.names)


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def data(part: str, line: str, name: str) -> None:
        out[part].append((name, {"said": p.said(a, "data " + line)}))

    def asked(target: str, paths: tuple) -> dict:
        """What is read at each of these, asked together and answered in their order."""
        mark = len(a.chat)
        for path in paths:
            a.send("chat_command", mc.mc_str(f"data get {target} {path}"))
        said: list = []
        for _ in range(40):
            p.sync()
            said = [m for m in a.said(mark) if m.get("translate") != "chat.type.admin"]
            if len(said) >= len(paths):
                break
        return {path: m["with"][-1] if "with" in m else m for path, m in zip(paths, (plain_of(p, m) for m in said))}

    def told_blocks(mark: int) -> list:
        """What B was told of block entities since."""
        return [mc.snbt(tag) for _, _, tag in b.block_entity_data[mark:]]

    def blocks() -> None:
        part = "data_blocks"
        at = p.w(4, 0, 2)
        for block, tag, merge, gone in BLOCKS:
            p.console(f"setblock {at} air")
            p.console(f"setblock {at} minecraft:{block}{tag}")
            mark = len(b.block_entity_data)
            said = p.said(a, f"data merge block {at} {merge}")
            now = p.said(a, f"data get block {at}")
            p.run(1)
            out[part].append((block, {"said": said, "then": now, "told": told_blocks(mark), "again": p.said(a, f"data merge block {at} {merge}")}))
            for path in gone:
                said = p.said(a, f"data remove block {at} {path}")
                out[part].append((f"{block} without {path}", {"said": said, "then": p.said(a, f"data get block {at}")}))
        p.console(f"setblock {at} stone")
        data(part, f"merge block {at} {{a:1}}", "a stone")
        data(part, "get block 100000 64 100000", "a block that is not loaded")
        data(part, f"modify storage probe:data a set from block {at} id", "from a stone")
        p.console(f"setblock {at} air")

    def entities() -> None:
        part = "data_entities"
        for kind, tag, merge, asks, gone in ENTITIES:
            p.console("kill @e[type=!player]")
            p.run(22)
            p.console("kill @e[type=!player]")
            p.run(2)
            x, y, z = p.at(6, 0, 3)
            p.console(f"summon {kind} {x + 0.5} {y} {z + 0.5} {{{tag + ',' if tag else ''}Tags:[it]}}")
            p.run(3)
            number = mc.ENTITY_TYPE["k" + "".join(w.capitalize() for w in kind.split("_"))]
            seen = [e for e in b.entities.values() if e.type == number]
            target = f"entity @e[type={kind},limit=1]"

            def shows() -> dict:
                return dict(seen[0].data) if seen else {}

            def step(name: str, line: str) -> None:
                """The line, what is read of it, and what of its data B was told is another by the end of the next tick."""
                before = shows()
                said = p.said(a, "data " + line)
                then = asked(target, asks)
                p.run(1)
                now = shows()
                out[part].append((name, {"said": said, "then": then, "told": {i: v for i, v in sorted(now.items()) if before.get(i) != v},
                                         "wears": {} if not seen else {i: s[:2] for i, s in sorted(seen[0].equipment.items())}}))

            step(kind, f"merge {target} {merge}")
            step(f"{kind}, again", f"merge {target} {merge}")
            for path in gone:
                step(f"{kind} without {path}", f"remove {target} {path}")
            step(f"{kind}, somewhere else", f"merge {target} {{Pos:[{x + 2.5}d,{y}d,{z + 2.5}d],Rotation:[90f,10f],Motion:[0d,0d,0d]}}")
            out[part].append((f"{kind}: there", asked(target, ("Pos[0]", "Rotation"))))
        p.console("kill @e[type=!player]")
        p.run(22)
        untold(part)

    def untold(part: str) -> None:
        """What a load leaves as it was: who is seen of an effect that a tag has no more, whom a cloud has reached; and what is let go of, and
        what of a mob is another once it is grown."""
        x, y, z = p.at(6, 0, 3)
        target = "entity @e[tag=it,limit=1]"

        def flags() -> int:
            pigs = [e for e in b.entities.values() if e.type == mc.ENTITY_TYPE["kPig"]]
            return pigs[0].data.get(mc.DATA["kSharedFlags"], (0, 0))[1] if pigs else -1

        p.console(f'summon pig {x + 0.5} {y} {z + 0.5} {{NoAI:1b,Tags:[it],active_effects:[{{id:"minecraft:invisibility",duration:10000}}]}}')
        p.run(3)
        seen = [flags()]
        for line in (f"remove {target} active_effects", f'merge {target} {{active_effects:[{{id:"minecraft:glowing",duration:10000}}]}}', f"remove {target} active_effects",
                     f"merge {target} {{Glowing:1b}}", f"merge {target} {{Glowing:0b}}"):
            p.said(a, "data " + line)
            p.run(2)
            seen.append(flags())
        out[part].append(("effects that a tag takes away", {"flags": seen}))
        p.console("kill @e[type=!player]")
        p.run(22)
        p.console(f"summon cow {x + 0.5} {y} {z + 0.5} {{NoAI:1b,Tags:[it]}}")
        p.console(f'summon area_effect_cloud {x + 0.5} {y} {z + 0.5} {{Tags:[cloud],Radius:3f,WaitTime:0,Duration:10000,ReapplicationDelay:200,potion_contents:{{potion:"minecraft:harming"}}}}')
        p.run(7)
        health = [asked(target, ("Health",))]
        for n in range(6):
            p.said(a, f"data merge entity @e[tag=cloud,limit=1] {{Radius:{4 + n % 2}f}}")
            p.run(5)
            health.append(asked(target, ("Health",)))
        out[part].append(("a cloud that is changed with every hit", {"health": health}))
        p.console("kill @e[type=!player]")
        p.run(22)
        wall = p.w(8, 0, 3)
        p.console(f"fill {p.w(8, 0, 1)} {p.w(8, 3, 5)} stone")
        for kind, young, grown in (("cow", "Age:-5000", "{Age:0}"), ("zombie", "IsBaby:1b", "{IsBaby:0b}"), ("zoglin", "IsBaby:1b", "{IsBaby:0b}")):
            p.console(f"summon {kind} {int(wall.split()[0]) - 0.25} {y} {z + 0.5} {{NoAI:1b,{young},Tags:[it]}}")
            p.run(3)
            p.said(a, f"data merge {target} {grown}")
            out[part].append((f"{kind} that is made grown beside a wall", asked(target, ("Pos",))))
            p.console("kill @e[type=!player]")
            p.run(22)
        p.console(f"fill {p.w(8, 0, 1)} {p.w(8, 3, 5)} air")

    for part, play in (("data_blocks", blocks), ("data_entities", entities)):
        if wants(part):
            play()
    return out
