// SPDX-License-Identifier: GPL-3.0-or-later
// The Blocks, Commands, Items and Recipes pages: a list out of data.js, a search box and a filter over it.
(() => {
    const list = document.getElementById("list");
    const count = document.getElementById("count");
    const search = document.getElementById("q");
    const filters = [...document.querySelectorAll("[data-f]")];
    const what = list.dataset.list;
    const STATE = ["off", "part", "on"];
    // What the search looks in, as a query is written: lower case, words joined by "_", no apostrophes.
    const norm = (s) => s.trim().toLowerCase().replace(/^\//, "").replace(/'/g, "").replace(/\s+/g, "_");

    // One entry: what is shown, what the search looks in, how far it is done (0 not yet, 1 in part, 2 done), its group.
    const entries = what === "blocks"
        ? DATA.blocks.map(([name, done, milestone, cls]) => ({
              name, state: done * 2, group: milestone, hay: name + " " + DATA.classes[cls].toLowerCase(), tip: DATA.classes[cls],
          }))
        : what === "recipes"
        ? DATA.recipes.map(([name, done, group]) => ({name, state: done * 2, group, hay: name}))
        : what === "items"
        ? DATA.items.map(([name, state, group, note, title]) => ({
              name, state, group, hay: name + " " + norm(title), note: DATA.item_notes[note],
              tip: note ? `${title}: ${DATA.item_notes[note]}` : title,
          }))
        : DATA.commands.map(([name, done, level, other]) => ({
              name: "/" + name, state: done * 2, group: 0, hay: [name, ...other].join(" "), other, level,
          }));
    const titles = what === "blocks" ? DATA.milestones : what === "recipes" ? DATA.recipe_groups
        : what === "items" ? DATA.item_groups : [""];

    const groups = titles.map((title) => {
        const section = document.createElement("section");
        const ul = document.createElement("ul");
        ul.className = what === "items" ? "items icons" : "items";
        let head = null;
        if (title) {
            head = document.createElement("h2");
            section.append(head);
        }
        section.append(ul);
        list.append(section);
        return {title, section, ul, head, of: []};
    });
    for (const e of entries) {
        const li = document.createElement("li");
        li.className = STATE[e.state];
        if (what === "items") {
            // Its icon comes when the icons' list does (below); until then the place is kept, empty.
            e.img = document.createElement("img");
            e.img.className = "icon";
            e.img.alt = "";
            e.img.width = e.img.height = 32;
            e.img.loading = "lazy";
            e.img.decoding = "async";
            const name = document.createElement("span");
            name.className = "name";
            name.textContent = e.name;
            li.append(e.img, name);
        } else {
            li.append(e.name);
        }
        if (e.tip) li.title = e.tip;
        if (e.note) {
            const s = document.createElement("span");
            s.className = "why";
            s.textContent = e.note;
            li.append(" ", s);
        }
        for (const o of e.other || []) {
            const s = document.createElement("span");
            s.className = "aka";
            s.textContent = "/" + o;
            li.append(" ", s);
        }
        if (e.level) {
            const s = document.createElement("span");
            s.className = "n";
            s.textContent = e.level;
            li.append(s);
        }
        e.li = li;
        groups[e.group].ul.append(li);
        groups[e.group].of.push(e);
    }
    for (const g of groups)
        if (g.head) g.head.innerHTML = `${g.title} <small>${g.of.filter((e) => e.state === 2).length}/${g.of.length}</small>`;

    const empty = document.createElement("p");
    empty.className = "note";
    empty.textContent = "Nothing by that name.";
    list.append(empty);

    const total = entries.length;
    const done = entries.filter((e) => e.state === 2).length;
    const half = entries.filter((e) => e.state === 1).length;
    let want = "all";

    function show() {
        const q = norm(search.value);
        let shown = 0;
        for (const g of groups) {
            let any = false;
            for (const e of g.of) {
                const ok = (want === "all" || (e.state === 2) === (want === "1")) && (!q || e.hay.includes(q));
                e.li.hidden = !ok;
                any ||= ok;
                shown += ok;
            }
            g.section.hidden = !any;
        }
        empty.hidden = shown > 0;
        count.textContent = `Minecraft ${DATA.version}: ${done} of ${total} ${what} done` + (half ? `, ${half} in part.` : ".") +
            (shown < total ? ` Showing ${shown}.` : "");
    }

    // blocks.html?q=stairs: a search that can be linked to.
    search.value = new URLSearchParams(location.search).get("q") || "";
    search.addEventListener("input", show);
    for (const b of filters)
        b.addEventListener("click", () => {
            want = b.dataset.f;
            for (const o of filters) o.setAttribute("aria-pressed", o === b);
            show();
        });
    show();

    // The icons are the inventory's as destruc7i0n's minecraft-textures renders them, from jsDelivr: Mojang's art is
    // not this repository's to hold. The package is versioned as the game is, so the game's version names both it
    // (the newest of that version) and its list; where either is missing the items are shown without icons.
    if (what === "items") {
        const base = `https://cdn.jsdelivr.net/npm/minecraft-textures@${DATA.version}/dist/textures/`;
        fetch(`${base}manifest/${DATA.version}.json`)
            .then((r) => (r.ok ? r.json() : Promise.reject(new Error(r.statusText))))
            .then((manifest) => {
                const icon = new Map(manifest.items.map((i) => [i.id, i.texture]));
                for (const e of entries) {
                    const file = icon.get("minecraft:" + e.name);
                    if (file) e.img.src = base + "assets/" + file;
                }
            })
            .catch(() => {});
    }
})();
