# SPDX-License-Identifier: GPL-3.0-or-later
"""Which files of the game may be compiled as one: prints "<group> <file>" a line, for UNITY_GROUP.

    python3 cmake/unity_groups.py <most files in a group> <file>...

A file that includes server/game.hpp pays some two seconds for the templates of that header, precompiled or not (GCC keeps
what is still to be instantiated in the header and does it again in every file). Files compiled together pay once. But they
share their unnamed namespaces then: a name twice is an error, and an overload of one file could take a call in another, which
nobody would be told. So two files go together only if no name that is one's own (an unnamed namespace's, a static, a macro)
is the other's own too, or a function that the other - or a header it brings along - calls, or a type, a constant or a macro that
it mentions; and what one takes from another namespace (`using a::b;`) the other takes too, or does not mention. (A variable or a parameter of the other's may be called as a function here is: the inner name hides the outer.) What
this overlooks the compiler refuses: a name twice, an ambiguous one. Then configure again, the groups are made anew; or build
with -DMC_UNITY=OFF."""
from __future__ import annotations

import os
import re
import sys

from who_includes import includes

NOISE = re.compile(r'//[^\n]*|/\*.*?\*/|R"(\w*)\(.*?\)\1"|"(?:\\.|[^"\\\n])*"|(?<![0-9a-fA-F])\'(?:\\.|[^\'\\\n])+\'', re.S)
WORD = re.compile(r"[A-Za-z_]\w*")
# What a file asks for by its bare name (a member or a qualified name is not looked up among ours): what it calls, and what is
# written as a type, a constant or a macro is.
USED = re.compile(r"(?<![\w.:])(?<!->)(?:[A-Za-z_]\w*(?=\s*\()|k?[A-Z]\w*)")
UNNAMED = re.compile(r"\bnamespace\s*\{")
KEYWORDS = set("""alignas alignof auto bool break case char class concept const consteval constexpr constinit continue decltype
default delete do double else enum explicit extern false float for friend goto if inline int long mutable namespace new noexcept
nullptr operator private protected public requires return short signed sizeof static static_assert struct switch template this
true typedef typename union unsigned using void volatile while u8 u16 u32 u64 i8 i16 i32 i64 usize std""".split())


def block(text: str, at: int) -> int:
    """Where the brace opened at `at` is closed."""
    depth = 0
    for m in re.compile(r"[{}]").finditer(text, at):
        depth += 1 if m[0] == "{" else -1
        if not depth:
            return m.start()
    return len(text)


def flat(text: str) -> str:
    """The text without what stands in braces: declarations, not bodies. (An unscoped enum's braces are kept: its names are seen.)"""
    out, at = [], 0
    while (brace := text.find("{", at)) >= 0:
        end = block(text, brace)
        head = re.split(r"[;}]", text[at:brace])[-1]
        out.append(text[at:brace])
        out.append(text[brace + 1:end] if re.search(r"\benum\s+(?!class\b|struct\b)", head) else ";")
        at = end + 1
    return "".join(out) + text[at:]


def bare(piece: str) -> str:
    """Without what stands in parentheses (parameters) and between angle brackets."""
    for pattern, left in ((r"\([^()]*\)", "\x01"), (r"<[^<>;]*>", " ")):
        before = None
        while before != piece:
            before, piece = piece, re.sub(pattern, left, piece)
    return piece


def own(text: str) -> set[str]:
    """What it declares in its unnamed namespaces, as statics and as macros."""
    names = set(re.findall(r"^[ \t]*#[ \t]*define[ \t]+(\w+)", text, re.M))
    pieces = []
    for m in UNNAMED.finditer(text):
        brace = m.end() - 1
        pieces.append(flat(text[brace + 1:block(text, brace)]))
    pieces += re.findall(r"^(?:static|using|typedef)\b[^;{]*[;{]", text, re.M)
    for piece in pieces:
        # (`using a::b;` and `namespace a = b;` may be said twice, if they say the same: `lent`.)
        piece = re.sub(r"\b(?:using\s+(?:namespace\s+)?[\w:]+|namespace\s+\w+\s*=\s*[\w:]+)\s*;", ";", piece)
        piece = bare(piece)
        names |= set(re.findall(r"(\w+)\s*(?=[\x01=;\[,{}])", piece))
        names |= set(re.findall(r"\b(?:struct|class|enum|union|using|concept)\s+(?:class\s+|struct\s+)?(\w+)", piece))
    return {n for n in names if WORD.fullmatch(n)} - KEYWORDS


def lent(text: str) -> set[tuple[str, str]]:
    """What it takes from other namespaces for the whole file, (name, whose): in a group everybody has it."""
    found = {(whole.split("::")[-1], whole) for whole in re.findall(r"^[ \t]*using\s+([\w:]+::\w+)\s*;", text, re.M)}
    found |= set(re.findall(r"^[ \t]*namespace\s+(\w+)\s*=\s*([\w:]+)\s*;", text, re.M))
    # (All the names of a namespace: which, this does not know. Only files that all say so go together.)
    return found | {("*", whole) for whole in re.findall(r"^using\s+namespace\s+([\w:]+)\s*;", text, re.M)}


def strangers(a: set[tuple[str, str]], b: set[tuple[str, str]], names_of_b: set[str]) -> bool:
    """Whether a name that a takes from elsewhere would mean something new in b."""
    return any(name == "*" or name in names_of_b for name, _ in a - b)


def read(path: str) -> str:
    with open(path, encoding="utf-8") as f:
        return NOISE.sub(" ", f.read())


def reached(path: str, known: set[str]) -> set[str]:
    """The headers a file brings along, by themselves or through one another, but for the known ones."""
    found: set[str] = set()
    ask = [path]
    while ask:
        for h in map(os.path.normpath, includes(ask.pop())):
            if h not in found and h not in known:
                found.add(h)
                ask.append(h)
    return found


def main() -> None:
    most, files = int(sys.argv[1]), sys.argv[2:]
    game = os.path.normpath("src/server/game.hpp")
    everybodys = reached(game, set()) | {game}      # (in every file of these before its first line)
    headers: dict[str, set[str]] = {}
    groups: list[list[tuple[str, set[str], set[str], set[tuple[str, str]]]]] = []
    for path in files:
        text = read(path)
        mine, used = own(text), set(USED.findall(text))
        for h in reached(path, everybodys):
            if h not in headers:
                headers[h] = set(USED.findall(read(h)))
            used |= headers[h]
        aliases = lent(text)
        # (Every use of an alias counts, `a::` too, and so does another alias of that name.)
        words = used | set(re.findall(r"(?<![\w.:])(?<!->)\w+(?=::)", text)) | mine | {name for name, _ in aliases}

        def fits(other: tuple[str, set[str], set[str], set[tuple[str, str]]]) -> bool:
            _, theirs, heard, borrowed = other
            return not (mine & heard or theirs & words or strangers(aliases, borrowed, heard) or strangers(borrowed, aliases, words))

        for group in groups:
            if len(group) < most and os.path.dirname(group[0][0]) == os.path.dirname(path) and all(map(fits, group)):
                group.append((path, mine, words, aliases))
                break
        else:
            groups.append([(path, mine, words, aliases)])
    for i, group in enumerate(groups):
        if len(group) > 1:
            for path, *_ in group:
                print(f"game{i} {path}")


if __name__ == "__main__":
    main()
