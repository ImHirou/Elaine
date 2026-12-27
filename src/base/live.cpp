// SPDX-License-Identifier: GPL-3.0-or-later
#include "base/live.hpp"

#include <algorithm>

#include "base/log.hpp"
#include "base/platform.hpp"

#if defined(__ELF__)
// Of a section whose name is an identifier the linker says where it begins and where it ends. (Of those names it makes these.)
extern "C" {
[[gnu::visibility("hidden")]] extern u8 __start_live_tables[];
[[gnu::visibility("hidden")]] extern u8 __stop_live_tables[];
}
#endif

namespace base {

namespace {

#if defined(__ELF__)
// (The section begins where a page does, for this in it has to. Where it ends something else may follow: of the last page what is
// no whole one can always be written.)
LIVE_TABLE alignas(kPage) constinit u8 g_begins_a_page = 0;

void may_be_written(bool yes) {
    const usize from = reinterpret_cast<usize>(__start_live_tables), to = reinterpret_cast<usize>(__stop_live_tables);
    const usize bytes = (to - from) / kPage * kPage;
    if (bytes != 0 && UNLIKELY(!protect_pages(__start_live_tables, bytes, yes)))
        LOG_ERROR("The pages of the tables that data packs change could not be made %s: %s", yes ? "writable" : "read-only",
                  file_error().c_str());
}
#else
void may_be_written(bool) {}
#endif

struct Open {
    Open() { may_be_written(true); }
    ~Open() { may_be_written(false); }
    Open(const Open&) = delete;
    Open& operator=(const Open&) = delete;
};

}  // namespace

void LiveTables::seal() { may_be_written(false); }

void LiveTables::apply(std::span<const LivePatch> patches) {
    if (patches.empty()) return;
    const Open tables;
    for (const LivePatch& p : patches) {
        kept_.push_back({p.at, p.bytes, static_cast<u32>(bytes_.size())});
        const u8* const was = static_cast<const u8*>(p.at);
        bytes_.insert(bytes_.end(), was, was + p.bytes);
        std::memcpy(p.at, p.with, p.bytes);
    }
}

void LiveTables::undo() {
    if (kept_.empty()) return;
    const Open tables;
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
