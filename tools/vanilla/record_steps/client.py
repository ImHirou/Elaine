# SPDX-License-Identifier: GPL-3.0-or-later
"""What somebody who joins is told of the four systems: one who is new, on a server with no scoreboard and on one with an objective in
three places, scores and teams; and one who comes back."""
import json

import mcproto as mc

PARTS = {"joining"}


def order(c) -> list:
    """The packets of the four systems in the order they came since it joined, a run of one kind as one."""
    out: list = []
    for name in c.order:
        if name in mc.RECORD_PACKETS and out[-1:] != [name]:
            out.append(name)
    return out


def book(c) -> list:
    """What its recipe book holds, but for the two numbers a server gives out as it likes: which display it is, which group (here: of
    how many)."""
    groups = [entry["group"] for entry in c.book.values()]
    return sorted((entry | {"group": entry["group"] and groups.count(entry["group"]), "notify": None} for entry in c.book.values()),
                  key=lambda entry: json.dumps(entry, sort_keys=True))


def advancements(c) -> dict:
    """...what it was sent of its advancements: whether anew, what, how far it is - not when, nor where each lies (the children of an
    advancement are in no order that two runs of a vanilla server have in common)."""
    return {"packets": [{"reset": p["reset"], "show": p["show"], "added": set(p["added"]), "removed": set(p["removed"]), "of how many it was told": len(p["progress"])}
                        for p in c.advancement_packets],
            "has": c.advancements, "tab": c.tab_packets}


def told(c) -> dict:
    return {"order": order(c), "settings": c.book_settings, "book": book(c), "book packets": [(p["replace"], len(p["added"]), len(p["removed"])) for p in c.book_packets],
            **advancements(c), "statistics unasked": len(c.stat_packets), "objectives": c.objectives, "shown": c.shown_objectives, "scores": c.scores,
            "teams": c.teams, "toasts": [what if what[0] == "advancement" else "recipe" for what in c.toasts]}


def asked(c) -> dict:
    """The statistics screen: which there are. (Most of a newcomer's are times, which loops add to while nobody counts them.)"""
    stats = c.ask_stats()
    return {"which": set(stats), "leave_game": stats.get("custom/minecraft:leave_game")}


def record(p) -> dict:
    out: list = []
    c = p.third("first")
    out.append(("one who is new, and no scoreboard", told(c)))
    out.append(("...asks for its statistics", asked(c)))

    # What one is told of a scoreboard is what is shown: an objective that is not, with a score in it, is told to nobody.
    for line in ('objectives add shown dummy {text:"Shown",color:"gold"}', "objectives add hearts dummy", "objectives modify hearts rendertype hearts",
                 "objectives add unseen dummy", "objectives setdisplay sidebar shown", "objectives setdisplay sidebar.team.red shown",
                 "objectives setdisplay list hearts", 'objectives modify shown numberformat styled {color:"red",bold:true}',
                 'objectives modify hearts numberformat fixed {text:"so many"}', "players set somebody shown 3", f"players set {p.a.name} shown -7",
                 "players set #hidden hearts 2147483647", "players set somebody unseen 9", 'players display name somebody shown {text:"Some Body"}',
                 "players display numberformat somebody shown blank"):
        p.console("scoreboard " + line)
    for line in ('add reds {text:"The Reds"}', "modify reds color red", 'modify reds prefix {text:"["}', 'modify reds suffix {text:"]"}',
                 "modify reds friendlyFire false", "modify reds seeFriendlyInvisibles false", "modify reds nametagVisibility hideForOtherTeams",
                 "modify reds deathMessageVisibility never", "modify reds collisionRule pushOwnTeam", f"join reds {p.a.name} somebody", "add plain"):
        p.console("team " + line)
    p.sync()
    late = p.third("second")
    out.append(("one who is new, and a scoreboard", told(late)))
    out.append(("...and what those who were there have by then", {"objectives": p.b.objectives, "shown": p.b.shown_objectives, "scores": p.b.scores, "teams": p.b.teams}))
    p.gone(late)
    p.gone(c)

    # Who comes back is told all of it anew: it is another client.
    c = p.third("first")
    out.append(("one who comes back", told(c)))
    out.append(("...asks for its statistics, that comes back", asked(c)))
    p.gone(c)
    return {"joining": out}
