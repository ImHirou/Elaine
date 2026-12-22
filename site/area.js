// SPDX-License-Identifier: GPL-3.0-or-later
// An area's page, area.html?a=<id>, out of areas.js: its parts, each done, done in part or not yet, with what
// is missing.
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
        return {done, half, of: rows.length};
    }

    const key = el("p", "key");
    const legend = el("p", "legend");
    for (const [cls, text] of [["on", "done"], ["part", "in part"], ["off", "not yet"]]) legend.append(el("span", cls, text));
    root.append(key, legend);

    let all = [];
    for (const [title, rows] of area.groups) {
        const section = el("section");
        if (title) {
            const t = tally(rows);
            const h = el("h2", "", title);
            h.append(el("small", "", `${t.done}/${t.of}` + (t.half ? ` · ${t.half} in part` : "")));
            section.append(h);
        }
        // Parts with nothing to say of what is missing go in columns, as the Commands page has them.
        const ul = el("ul", rows.some((r) => r[2]) ? "parts" : "items");
        for (const r of rows) ul.append(part(r));
        section.append(ul);
        root.append(section);
        all = all.concat(rows);
    }
    const t = tally(all);
    key.textContent = `Minecraft ${AREAS.version}: ${t.done} of ${t.of} done` + (t.half ? `, ${t.half} in part.` : ".");
})();
