// SPDX-License-Identifier: GPL-3.0-or-later
// The text of a trace, as DebugCommand.Tracer (26.3) writes it - with its PrintWriter's `print`, `println` and `write`, one for
// one, for what is odd about the file is what its readers expect:
//
//   a command stands on its line without an end, and " -> 5" behind it where the next thing told is what it came to;
//   an error has no end of its line at all: whatever comes next goes on behind it - and each lies a step deeper than the last
//   thing told, with nothing between two of a line that has forked: ten thousand of them are two hundred megabytes of blanks.
//
// Two things are this server's: a line whose answer comes later says so ("[L]"; Game::for_later), and at 64 MiB the file ends.
#pragma once

#include <string>
#include <string_view>

#include "base/platform.hpp"
#include "base/types.hpp"

namespace server {

class TraceFile {
  public:
    // It is this one's to close. kNoFile: what is written stays in `text()` (tests).
    explicit TraceFile(base::File file) : file_(file) {}
    ~TraceFile() {
        flush();
        if (file_ >= 0) base::close_file(file_);
    }
    TraceFile(const TraceFile&) = delete;
    TraceFile& operator=(const TraceFile&) = delete;

    void command(u32 depth, std::string_view line) {  // onCommand
        if (UNLIKELY(over_)) return;
        new_line();
        indent(last_ = depth);
        text_ += "[C] ";
        text_ += line;
        waits_ = true;
        look();
    }
    void returned(u32 depth, std::string_view line, i32 result) {  // onReturn
        if (UNLIKELY(over_)) return;
        if (waits_) {
            text_ += " -> " + std::to_string(result) + "\n";
            waits_ = false;
        } else {
            indent(last_ = depth);
            text_ += "[R = " + std::to_string(result) + "] ";
            text_ += line;
            text_ += '\n';
        }
        look();
    }
    void call(u32 depth, std::string_view function, u32 size) {  // onCall
        if (UNLIKELY(over_)) return;
        new_line();
        indent(last_ = depth);
        text_ += "[F] ";
        text_ += function;
        text_ += " size=" + std::to_string(size) + "\n";
        look();
    }
    void error(std::string_view message) {  // onError
        if (UNLIKELY(over_)) return;
        new_line();
        ++last_;
        indent(last_);
        text_ += "[E] ";
        text_ += message;
        look();
    }
    void said(std::string_view message) {  // sendSystemMessage
        if (UNLIKELY(over_)) return;
        new_line();
        indent(last_ + 1);
        text_ += "[M] ";
        text_ += message;
        text_ += '\n';
        look();
    }
    void later() {
        if (UNLIKELY(over_)) return;
        new_line();
        indent(last_ + 1);
        text_ += "[L] not waited for: who asked for this trace is told what it comes to\n";
        look();
    }
    void begins(std::string_view function) {  // "output.println(function.id())"
        if (UNLIKELY(over_)) return;
        text_ += function;
        text_ += '\n';
        look();
    }
    const std::string& text() const { return text_; }

  private:
    void indent(u32 depth) { text_.append((usize{depth} + 1) * 4, ' '); }
    void new_line() {
        if (waits_) text_ += '\n';
        waits_ = false;
    }
    void look() {
        if (LIKELY(text_.size() < kPiece)) return;
        if (UNLIKELY(at_ + text_.size() >= kMost)) {
            text_ += "\n[this trace has come to 64 MiB and ends here: what it followed goes on]\n";
            over_ = true;
        }
        flush();
    }
    // (What cannot be written is lost, and nobody is told: a PrintWriter's errors are whoever's who asks for them.)
    void flush() {
        if (file_ < 0) return;
        base::pwrite_all(file_, reinterpret_cast<const u8*>(text_.data()), text_.size(), at_);
        at_ += text_.size();
        text_.clear();
    }
    static constexpr usize kPiece = usize{64} << 10;

  public:
    static constexpr u64 kMost = u64{64} << 20;

  private:
    base::File file_;
    u64 at_ = 0;
    std::string text_;
    u32 last_ = 0;        // lastIndent
    bool waits_ = false;  // waitingForResult
    bool over_ = false;   // kMost
};

}  // namespace server
