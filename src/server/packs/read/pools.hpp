// SPDX-License-Identifier: GPL-3.0-or-later
// `worldgen/template_pool/*.json` (StructureTemplatePool.DIRECT_CODEC): what the pieces of a jigsaw structure are drawn from, as
// rows of proto::gen::worldgen::jigsaw. And what of a structure's own file goes by pools: where it starts, what stands for
// another in it. One reading's, like the WorldRows it writes the rest with.
#pragma once

#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "server/packs/read/world_rows.hpp"

#include PROTO_GEN_WORLDGEN_HPP  // (ahead of the next: its rows name a heightmap of this)

#include PROTO_GEN_WORLDGEN_JIGSAW_HPP
#include PROTO_GEN_WORLDGEN_TEMPLATES_HPP

namespace server::packs {

namespace jg = proto::gen::worldgen::jigsaw;
namespace tpl = proto::gen::worldgen::tpl;

class Pools {
  public:
    Pools(const Reading& r, WorldRows& rows, Once& out);
    // The pools of the registry. (The lists of processors have been read.)
    void read();
    // JigsawStructure's own fields, those that every structure has beside: a row of jg::kStructures. `bends`: the terrain gives
    // way to it (JigsawStructure.verifyRange). `lacks`: is given what it needs that this server does not read yet, if anything.
    u16 structure(Record& in, bool bends, std::string& lacks);
    void done();

  private:
    static constexpr u16 kNoPool = 0xFFFF, kNoWord = 0xFFFE;

    void pool(Record& in, u16 row);
    u16 pool_of(Record& in, std::string_view key);  // StructureTemplatePool.CODEC: by its name, or written out
    u16 element(Record& in, const bool* rigid, std::string& lacks, u32 deep);
    bool same(const jg::Element& a, const jg::Element& b) const;  // whether they do the same, however each is written
    u16 template_of(Record& in, const std::string& id, std::string& lacks);
    u16 feature_of(Record& in, std::string& lacks);
    u16 word(std::string_view id) const;  // of tpl::kNames; kNoWord: no template says it
    u16 row_named(std::string_view id) const;
    void alias(Record& in, std::vector<jg::Alias>& out, u32 deep, std::set<u16>& targets);
    // What anything lacks that a start in this pool can come to: by the jigsaws of the templates of its elements, by what those
    // names stand for in one structure (`targets`), by the pools that are fallen back to.
    std::string lacks_from(u16 start, const std::set<u16>& targets) const;

    const Reading& r_;
    WorldRows& rows_;
    Once& out_;
    std::unordered_map<std::string_view, u16> named_, words_, templates_;
    std::vector<jg::Pool> pools_;
    std::vector<jg::Element> elements_;
    std::vector<u16> children_, pool_elements_;
    std::vector<jg::Structure> structures_;
    std::vector<jg::Alias> aliases_, alias_groups_;
    std::vector<jg::AliasEntry> alias_entries_;
    std::vector<tpl::Template> template_rows_;
    std::vector<std::string> lacks_;  // of an element
    u32 written_out_ = 0;             // pools, one in the other
};

}  // namespace server::packs
