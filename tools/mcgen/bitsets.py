# SPDX-License-Identifier: GPL-3.0-or-later
"""Sets of numbers as the generated headers have them (base/bits.hpp): a base::BitView in a row, which says where its words lie and how
many they are - as many as its numbers need, for a data pack's biome or structure may have any number - and beside the rows the words."""


def words_of(bits: int) -> list[str]:
    out = []
    while bits:
        out.append(f"0x{bits & (1 << 64) - 1:x}ull")
        bits >>= 64
    return out


class Words:
    """The words of all the sets of one header, one behind the other: `inline constexpr u64 <name>[]`. A set that is there already lies
    where that lies."""

    def __init__(self, name: str):
        self.name, self.words, self.at = name, [], {}

    def view(self, bits: int) -> str:
        """The set as a member of a row."""
        if not bits:
            return "{}"
        words = words_of(bits)
        if bits not in self.at:
            self.at[bits] = len(self.words)
            self.words += words
        return f"{{{self.name} + {self.at[bits]}, {len(words)}}}"

    def table(self) -> str:
        """(Ahead of the rows, so asked for when all of them have been made.)"""
        return f"inline constexpr u64 {self.name}[{max(1, len(self.words))}] = {{{', '.join(self.words) or '0'}}};\n"
