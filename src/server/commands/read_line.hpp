// SPDX-License-Identifier: GPL-3.0-or-later
// A line that was read, kept beside the words it was read of: a command block's, a cart's, which say theirs with every tick. A
// map has a thousand of them, each with a line of its own, and to read a line takes a hundred times what it takes to run it.
//
// What it is, KeptLines alone knows (server/commands/kept_lines.hpp: read), which looks whether it is of these words, of this
// tree of commands and of these packs still.
#pragma once

#include <utility>

namespace server {

class ReadLine {
  public:
    ReadLine() = default;
    ReadLine(const ReadLine&) {}  // (who is made after another one reads it for itself)
    ReadLine(ReadLine&& o) noexcept : line_(std::exchange(o.line_, nullptr)) {}
    ReadLine& operator=(ReadLine o) noexcept {
        std::swap(line_, o.line_);
        return *this;
    }
    ~ReadLine() {
        if (line_) forget();
    }

  private:
    friend class KeptLines;
    void forget();
    void* line_ = nullptr;
};

}  // namespace server
