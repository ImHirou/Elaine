// SPDX-License-Identifier: GPL-3.0-or-later
// The Commands page: a list out of data.js, a search box and a filter over it.
(() => {
    const list = document.getElementById("list");
    const count = document.getElementById("count");
    const search = document.getElementById("q");
    const filters = [...document.querySelectorAll("[data-f]")];
    // What the search looks in, as a query is written: lower case, words joined by "_", no apostrophes.
    const norm = (s) => s.trim().toLowerCase().replace(/^\//, "").replace(/'/g, "").replace(/\s+/g, "_");

    // One entry: what is shown, what the search looks in, whether it is done.
    const entries = DATA.commands.map(([name, done, level, other]) => ({
        name: "/" + name, done, hay: [name, ...other].join(" "), other, level,
    }));

    const ul = document.createElement("ul");
    ul.className = "items";
    list.append(ul);
    for (const e of entries) {
        const li = document.createElement("li");
        li.className = e.done ? "on" : "off";
        li.append(e.name);
        for (const o of e.other) {
            const s = document.createElement("span");
            s.className = "aka";
            s.textContent = "/" + o;
            li.append(" ", s);
        }
        const s = document.createElement("span");
        s.className = "n";
        s.textContent = e.level;
        li.append(s);
        e.li = li;
        ul.append(li);
    }

    const empty = document.createElement("p");
    empty.className = "note";
    empty.textContent = "Nothing by that name.";
    list.append(empty);

    const total = entries.length;
    const done = entries.filter((e) => e.done).length;
    let want = "all";

    function show() {
        const q = norm(search.value);
        let shown = 0;
        for (const e of entries) {
            const ok = (want === "all" || e.done === Number(want)) && (!q || e.hay.includes(q));
            e.li.hidden = !ok;
            shown += ok;
        }
        empty.hidden = shown > 0;
        count.textContent = `Minecraft ${DATA.version}: ${done} of ${total} commands done.` +
            (shown < total ? ` Showing ${shown}.` : "");
    }

    // commands.html?q=teleport: a search that can be linked to.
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
