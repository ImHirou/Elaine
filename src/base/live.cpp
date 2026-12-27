// SPDX-License-Identifier: GPL-3.0-or-later
#include "base/live.hpp"

#include <algorithm>

namespace base {

void LiveTables::apply(std::span<const LivePatch> patches) {
    for (const LivePatch& p : patches) {
        kept_.push_back({p.at, p.bytes, static_cast<u32>(bytes_.size())});
        const u8* const was = static_cast<const u8*>(p.at);
        bytes_.insert(bytes_.end(), was, was + p.bytes);
        std::memcpy(p.at, p.with, p.bytes);
    }
}

void LiveTables::undo() {
    for (usize i = kept_.size(); i-- > 0;) std::memcpy(kept_[i].at, bytes_.data() + kept_[i].from, kept_[i].bytes);
    kept_.clear();
    bytes_.clear();
}

// (Aligned as whatever stands in a table may have to be: it is only ever copied from here, byte by byte.)
const void* LiveRows::copy(std::span<const u8> bytes) {
    auto its = std::make_shared<std::vector<u8>>(bytes.begin(), bytes.end());
    const void* const at = its->data();
    held_.push_back(std::move(its));
    return at;
}

}  // namespace base
