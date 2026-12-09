// SPDX-License-Identifier: GPL-3.0-or-later
// An area's page, area.html?a=<id>, out of areas.js: its parts, each done, done in part or not yet, with what
// is missing. The mobs are a tile each, with the parts a mob is made of.
(() => {
    const root = document.getElementById("area");
    const id = new URLSearchParams(location.search).get("a");
    const area = AREAS.areas.find((a) => a.id === id);
    const STATE = ["off", "part", "on"];

    function el(tag, cls, text) {
        const e = document.createElement(tag);
        if (cls) e.className = cls;
        if (text !== undefined) e.textContent = text;
        return e;
    }

    if (!area) {
        root.append(el("h1", "", "Nothing here"));
        const p = el("p", "note", "No area by that name. ");
        const a = el("a", "", "The roadmap");
        a.href = "roadmap.html";
        p.append(a, " lists them.");
        root.append(p);
        return;
    }
    document.title = `${area.title} - Elaine`;
    root.append(el("h1", "", area.title), el("p", "lead", area.summary));

    // A part: its mark, its name, and what is missing.
    function part([name, state, note]) {
        const li = el("li", STATE[state]);
        li.append(el("span", "", name));
        if (note) li.append(el("span", "why", note));
        return li;
    }

    function tally(rows) {
        const done = rows.filter((r) => r[1] === 2).length;
        const half = rows.filter((r) => r[1] === 1).length;
        return {done, half, of: rows.length, share: (done + half / 2) / Math.max(rows.length, 1)};
    }

    const key = el("p", "key");
    const legend = el("p", "legend");
    for (const [cls, text] of [["on", "done"], ["part", "in part"], ["off", "not yet"]]) legend.append(el("span", cls, text));
    root.append(key, legend);

    if (area.kind === "mobs") {
        const tools = el("div", "tools");
        const search = el("input");
        search.type = "search";
        search.placeholder = "Search a mob: zombie";
        search.setAttribute("aria-label", "Search");
        search.autocomplete = "off";
        search.spellcheck = false;
        tools.append(search);
        root.insertBefore(tools, key);

        const tiles = [];
        let all = [];
        for (const [title, mobs] of area.groups) {
            const section = el("section");
            const grid = el("div", "mobs");
            section.append(el("h2", "", title), grid);
            for (const [name, parts] of mobs) {
                const t = tally(parts);
                all = all.concat(parts);
                const card = el("div", "card mob");
                const h = el("h3", "", name);
                h.append(el("small", "", `${t.done} of ${t.of}`));
                const bar = el("span", "bar");
                const fill = el("i");
                fill.style.width = `${Math.round(t.share * 100)}%`;
                bar.append(fill);
                const ul = el("ul", "parts");
                for (const p of parts) ul.append(part(p));
                card.append(h, bar, ul);
                grid.append(card);
                tiles.push({card, section, hay: name.toLowerCase()});
            }
            root.append(section);
        }
        const mobs = tiles.length;
        const t = tally(all);
        const empty = el("p", "note", "No mob by that name.");
        root.append(empty);
        function show() {
            const q = search.value.trim().toLowerCase().replace(/_/g, " ");
            let shown = 0;
            const seen = new Set();
            for (const tile of tiles) {
                tile.card.hidden = q !== "" && !tile.hay.includes(q);
                if (!tile.card.hidden) {
                    shown++;
                    seen.add(tile.section);
                }
            }
            for (const tile of tiles) tile.section.hidden = !seen.has(tile.section);
            empty.hidden = shown > 0;
            key.textContent = `Minecraft ${AREAS.version}: ${mobs} mobs, ${t.done} of ${t.of} of their parts done.` +
                (shown < mobs ? ` Showing ${shown}.` : "");
        }
        search.addEventListener("input", show);
        show();
        return;
    }

    let all = [];
    for (const [title, rows] of area.groups) {
        const section = el("section");
        if (title) {
            const t = tally(rows);
            const h = el("h2", "", title);
            h.append(el("small", "", `${t.done}/${t.of}`));
            section.append(h);
        }
        const ul = el("ul", "parts");
        for (const r of rows) ul.append(part(r));
        section.append(ul);
        root.append(section);
        all = all.concat(rows);
    }
    const t = tally(all);
    key.textContent = `Minecraft ${AREAS.version}: ${t.done} of ${t.of} done` + (t.half ? `, ${t.half} in part.` : ".");
})();
