// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/template_rows.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <set>
#include <span>

#include "base/log.hpp"
#include "server/save/files.hpp"
#include "server/templates.hpp"

#include PROTO_GEN_WORLDGEN_HPP  // (ahead of the next: its rows name a heightmap of this)

#include PROTO_GEN_WORLDGEN_JIGSAW_HPP

namespace server::packs {

namespace {

namespace jg = proto::gen::worldgen::jigsaw;

constexpr std::string_view kFolder = "structure", kEnding = ".nbt";
constexpr usize kMostRows = 0xFFFF, kMostWords = 0xFFFE;

}  // namespace

TemplateRows::TemplateRows(const Resources* files, std::string world)
    : files_(files),
      world_(std::move(world)),
      rows_(std::begin(tpl::jar::kTemplates), std::end(tpl::jar::kTemplates)),
      names_(std::begin(tpl::jar::kNames), std::end(tpl::jar::kNames)) {
    std::error_code ec;
    if (!world_.empty() && !std::filesystem::is_directory(world_ + "/generated", ec)) world_.clear();
    for (usize i = 0; i < names_.size(); ++i) word_of_.emplace(names_[i], static_cast<u16>(i));
    const bool look = !world_.empty() || (files_ && files_->touched(kFolder));
    for (usize i = 0; i < rows_.size(); ++i) {
        row_of_.emplace(rows_[i].name, static_cast<u16>(i));
        if (look) find(rows_[i], std::string(rows_[i].name), rows_[i].palettes != 0);
    }
}

void TemplateRows::find(tpl::Template& row, const std::string& id, bool of_the_jars) {
    TemplateFile made;
    made.id = id;
    std::string path, why;
    std::vector<u8> bytes;
    if (!world_.empty() && server::Templates::file_of(world_, id, path, why) &&
        file_there(path, bytes, server::template_limits::kBytes)) {
        // (One that is there and is none is said, and the next is asked: StructureTemplateManager.tryLoad.)
        worldgen::LooseTemplate loose;
        nbt::upgrade::Said said;
        if (server::read_template_file(bytes, loose, said, why)) {
            made.from = "generated";
            made.bytes.assign(bytes.begin(), bytes.end());
        } else {
            LOG_ERROR("Couldn't load structure %s from generated: %s", id.c_str(), why.c_str());
        }
    }
    if (made.bytes.empty()) {
        if (!files_) return;
        const usize colon = id.find(':');
        const std::span<const Resources::Resource> stack = files_->stack(
            std::string_view(id).substr(0, colon), std::string(kFolder) + "/" + id.substr(colon + 1) + std::string(kEnding));
        if (stack.empty()) {
            // (A filter has taken the jar's away: an empty one is what is placed.)
            if (of_the_jars && files_->has_own()) row = {.name = row.name}, changed_ = true;
            return;
        }
        const Resources::Resource& top = stack.back();
        if (files_->own(top)) return;
        made.from = "the data pack " + files_->pack_of(top).id;
        made.files = files_->files_of(top), made.file = top.file;
    }
    slots_.push_back(std::move(made));
    row = {.name = row.name}, row.palette = static_cast<u32>(slots_.size());
    changed_ = true;
}

std::string_view TemplateRows::keep(std::string_view text) {
    const std::span<const char> its = kept_.hold(std::vector<char>(text.begin(), text.end()));
    return {its.data(), its.size()};
}
u16 TemplateRows::new_word(std::string_view text) {
    changed_ = true;
    names_.push_back(keep(text));
    word_of_.emplace(names_.back(), static_cast<u16>(names_.size() - 1));
    return static_cast<u16>(names_.size() - 1);
}

u16 TemplateRows::row(Record& in, const std::string& id) {
    if (const auto known = row_of_.find(id); known != row_of_.end()) return known->second;
    if (rows_.size() >= kMostRows ||
        (files_ && !files_->may().keep(sizeof(tpl::Template) + sizeof(TemplateFile) + id.size() * 3)))
        return in.no("there are more templates than there may be of all packs"), 0;
    tpl::Template made{};
    made.name = keep(id);
    find(made, id, false);
    changed_ = true;
    row_of_.emplace(made.name, static_cast<u16>(rows_.size()));
    rows_.push_back(made);
    return static_cast<u16>(rows_.size() - 1);
}

u16 TemplateRows::word(Record& in, const std::string& text) {
    if (const auto known = word_of_.find(text); known != word_of_.end()) return known->second;
    if (names_.size() >= kMostWords || (files_ && !files_->may().keep(sizeof(std::string_view) + text.size() * 2)))
        return in.no("there are more names of pools and jigsaws than there may be of all packs"), 0;
    return new_word(text);
}

const std::vector<std::string>& TemplateRows::pools_in(u16 row) {
    if (const u32 slot = rows_[row].palette; rows_[row].palettes == 0 && slot != 0) {
        if (named_.size() < slots_.size()) {  // (all there are by now at once: a structure that asks for one asks for its others)
            const std::span<TemplateFile> more = std::span(slots_).subspan(named_.size());
            for (TemplateFile& f : more) f.there = true;
            for (std::vector<std::string>& its : pools_named_in(more)) named_.push_back(std::move(its));
        }
        return named_[slot - 1];
    }
    const auto [known, is_new] = named_by_the_jars_.try_emplace(row);
    if (is_new && rows_[row].palettes != 0) {
        const worldgen::TemplateView t = worldgen::view_of_the_jars(row);
        std::set<std::string_view> names;
        for (const tpl::Palette& palette : t.palettes)
            t.each_block(palette, [&](worldgen::Pos, u16, u32 tag) {
                if (tag != 0 && t.tag(tag).kind == tpl::TagKind::kJigsaw)
                    names.insert(t.names[t.jigsaws[t.tag(tag).jigsaw].pool]);
            });
        known->second.assign(names.begin(), names.end());
    }
    return known->second;
}

void TemplateRows::put(Once& out) {
    const std::span<const jg::Pool> made_pools = out.rows.made_for(jg::kPools);
    const std::span<const jg::Pool> pools = made_pools.empty() ? std::span(jg::jar::kPools) : made_pools;
    if (!changed_ && made_pools.empty()) return;
    // (A jigsaw of a pack's template may name any pool there is, one of the jar's that none of the jar's names among them.)
    if (!slots_.empty())
        for (const jg::Pool& pool : pools)
            if (!pool.name.empty() && !word_of_.contains(pool.name) && names_.size() < kMostWords) new_word(pool.name);
    std::vector<u16> pool_of(names_.size(), u16{0xFFFF});
    for (usize i = 0; i < pools.size(); ++i)
        if (const auto word = word_of_.find(pools[i].name); !pools[i].name.empty() && word != word_of_.end())
            pool_of[word->second] = static_cast<u16>(i);
    out.rows.take(jg::kPoolOfName, std::move(pool_of));
    if (!changed_) return;
    look_through(slots_);
    for (const TemplateFile& f : slots_) {
        char hash[20];
        std::snprintf(hash, sizeof hash, " %016llx\n", static_cast<unsigned long long>(f.hash));
        out.made_of += "template " + f.id + hash;
    }
    if (!slots_.empty()) {
        auto made = std::make_shared<WorldTemplates>(std::move(slots_), static_cast<u32>(pools.size()));
        for (usize i = 0; i < names_.size(); ++i) made->words.emplace(names_[i], static_cast<u16>(i));
        out.rows.point(worldgen::pack_templates, std::shared_ptr<const worldgen::PackTemplates>(std::move(made)));
    }
    out.rows.take(tpl::kTemplates, std::move(rows_));
    out.rows.take(tpl::kNames, std::move(names_));
    out.rows.take_all(std::move(kept_));
}

TemplateRows& template_rows_of(const Reading& r, Once& out) {
    if (!out.templates) out.templates = std::make_shared<TemplateRows>(&r.files, out.world_dir);
    return *out.templates;
}

}  // namespace server::packs
