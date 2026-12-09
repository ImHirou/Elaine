// SPDX-License-Identifier: GPL-3.0-or-later
// The Blocks, Commands and Recipes pages: a list out of data.js, a search box and a filter over it.
(() => {
    const list = document.getElementById("list");
    const count = document.getElementById("count");
    const search = document.getElementById("q");
    const filters = [...document.querySelectorAll("[data-f]")];
    const what = list.dataset.list;

    // One entry: what is shown, what the search looks in, whether it is done, its group.
    const entries = what === "blocks"
        ? DATA.blocks.map(([name, done, milestone, cls]) => ({
              name, done, group: milestone, hay: name + " " + DATA.classes[cls].toLowerCase(), tip: DATA.classes[cls],
          }))
        : what === "recipes"
        ? DATA.recipes.map(([name, done, group]) => ({name, done, group, hay: name}))
        : DATA.commands.map(([name, done, level, other]) => ({
              name: "/" + name, done, group: 0, hay: [name, ...other].join(" "), other, level,
          }));
    const titles = what === "blocks" ? DATA.milestones : what === "recipes" ? DATA.recipe_groups : [""];

    const groups = titles.map((title) => {
        const section = document.createElement("section");
        const ul = document.createElement("ul");
        ul.className = "items";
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
        li.className = e.done ? "on" : "off";
        li.append(e.name);
        if (e.tip) li.title = e.tip;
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
        if (g.head) g.head.innerHTML = `${g.title} <small>${g.of.filter((e) => e.done).length}/${g.of.length}</small>`;

    const empty = document.createElement("p");
    empty.className = "note";
    empty.textContent = "Nothing by that name.";
    list.append(empty);

    const total = entries.length;
    const done = entries.filter((e) => e.done).length;
    let want = "all";

    function show() {
        const q = search.value.trim().toLowerCase().replace(/^\//, "").replace(/\s+/g, "_");
        let shown = 0;
        for (const g of groups) {
            let any = false;
            for (const e of g.of) {
                const ok = (want === "all" || String(e.done) === want) && (!q || e.hay.includes(q));
                e.li.hidden = !ok;
                any ||= ok;
                shown += ok;
            }
            g.section.hidden = !any;
        }
        empty.hidden = shown > 0;
        count.textContent = `Minecraft ${DATA.version}: ${done} of ${total} ${what} done.` +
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
})();
