// SPDX-License-Identifier: GPL-3.0-or-later
// The text of a trace, as DebugCommand.Tracer (26.3) writes it - with its PrintWriter's `print`, `println` and `write`, one for
// one, for what is odd about the file is what its readers expect:
//
//   a command stands on its line without an end, and " -> 5" behind it where the next thing told is what it came to;
//   an error has no end of its line at all: whatever comes next goes on behind it.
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
        new_line();
        indent(last_ = depth);
        text_ += "[C] ";
        text_ += line;
        waits_ = true;
        look();
    }
    void returned(u32 depth, std::string_view line, i32 result) {  // onReturn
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
        new_line();
        indent(last_ = depth);
        text_ += "[F] ";
        text_ += function;
        text_ += " size=" + std::to_string(size) + "\n";
        look();
    }
    void error(std::string_view message) {  // onError
        new_line();
        ++last_;
        indent(last_);
        text_ += "[E] ";
        text_ += message;
        look();
    }
    void said(std::string_view message) {  // sendSystemMessage
        new_line();
        indent(last_ + 1);
        text_ += "[M] ";
        text_ += message;
        text_ += '\n';
        look();
    }
    void begins(std::string_view function) {  // "output.println(function.id())"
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
        if (UNLIKELY(text_.size() >= kPiece)) flush();
    }
    // (What cannot be written is lost, and nobody is told: a PrintWriter's errors are whoever's who asks for them.)
    void flush() {
        if (file_ < 0) return;
        base::pwrite_all(file_, reinterpret_cast<const u8*>(text_.data()), text_.size(), at_);
        at_ += text_.size();
        text_.clear();
    }
    static constexpr usize kPiece = usize{64} << 10;

    base::File file_;
    u64 at_ = 0;
    std::string text_;
    u32 last_ = 0;        // lastIndent
    bool waits_ = false;  // waitingForResult
};

}  // namespace server
