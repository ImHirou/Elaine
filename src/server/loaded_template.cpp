// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/loaded_template.hpp"

#include <cstring>
#include <unordered_map>

#include "nbt/nbt.hpp"
#include "proto/identifier.hpp"
#include "server/commands/command.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

namespace server {

namespace tpl = proto::gen::worldgen::tpl;
namespace blk = proto::gen::block;
using worldgen::LoadedTemplate;
using worldgen::LooseTemplate;
using worldgen::Pos;

namespace {

constexpr u16 kNoState = 0xFFFF;  // tpl::Jigsaw::state

class Loader {
  public:
    explicit Loader(LoadedTemplate& out) : out_(out) {}

    void palettes(const LooseTemplate& from) {
        bool wide = from.tags.size() > 0xFFFF;
        usize count = 0;
        for (const auto& palette : from.palettes) {
            count += palette.size();
            for (const LooseTemplate::Block& b : palette)
                wide |= (static_cast<u32>(b.at.x) | static_cast<u32>(b.at.y) | static_cast<u32>(b.at.z)) > 0xFF;
        }
        if (wide)
            out_.wide.reserve(count);
        else
            out_.blocks.reserve(count);
        for (const auto& palette : from.palettes) {
            out_.palettes.push_back(
                {static_cast<u32>(wide ? out_.wide.size() : out_.blocks.size()), static_cast<u32>(palette.size())});
            for (const LooseTemplate::Block& b : palette) {
                const u32 tag = b.tag < 0 ? 0 : tag_of(b.state, static_cast<u32>(b.tag), from.tags[static_cast<usize>(b.tag)]);
                if (wide)
                    out_.wide.push_back(
                        {static_cast<i16>(b.at.x), static_cast<i16>(b.at.y), static_cast<i16>(b.at.z), b.state, tag});
                else
                    out_.blocks.push_back({static_cast<u8>(b.at.x), static_cast<u8>(b.at.y), static_cast<u8>(b.at.z), 0, b.state,
                                           static_cast<u16>(tag)});
            }
        }
    }

    void entities(const LooseTemplate& from) {
        for (const LooseTemplate::Entity& e : from.entities) {
            worldgen::TemplateEntity its;
            if (!worldgen::read_template_entity(e, its)) continue;
            tpl::Entity row{e.x,       e.y,       e.z,       e.block.x,    e.block.y, e.block.z, its.yaw,
                            its.pitch, its.hangs, its.bonus, word(its.id), 0,         0};
            row.bytes = keep({its.entries.data, its.entries.len}), row.len = static_cast<u32>(its.entries.len);
            out_.entities.push_back(row);
        }
    }

    bool finish(Pos size, std::string& why) {
        if (words_.size() > kMostWords) {
            why = "it has more names than this server counts of one";
            return false;
        }
        if (out_.bytes.size() > kMostBytes) {
            why = "what its blocks and entities carry is more than this server keeps of one";
            return false;
        }
        // (The names lie one behind the other: their places are known once all are there.)
        for (const auto& [at, len] : places_) out_.names.push_back(std::string_view(out_.letters).substr(at, len));
        out_.view = {.size = size,
                     .palettes = out_.palettes,
                     .entities = out_.entities,
                     .blocks = out_.blocks.data(),
                     .wide = out_.wide.empty() ? nullptr : out_.wide.data(),
                     .tags = out_.tags.data(),
                     .jigsaws = out_.jigsaws.data(),
                     .bytes = out_.bytes.data(),
                     .names = out_.names.data()};
        return true;
    }

  private:
    static constexpr usize kMostWords = 0xFFFE, kMostBytes = usize{1} << 30;

    u16 word(std::string_view text) {
        const auto [at, fresh] = words_.try_emplace(std::string(text), static_cast<u32>(places_.size()));
        if (fresh) {
            places_.push_back({out_.letters.size(), text.size()});
            out_.letters += text;
        }
        return static_cast<u16>(at->second);  // (too many are said at the end)
    }

    u32 keep(std::span<const u8> bytes) {
        const u32 at = static_cast<u32>(out_.bytes.size());
        out_.bytes.insert(out_.bytes.end(), bytes.begin(), bytes.end());
        return at;
    }

    // The number of a tag as a block carries it, from 1: what it is goes by the block. (Many blocks carry the same - the lamps of
    // a city, its jigsaws -: one row for all of those.)
    u32 tag_of(u16 state, u32 number, const std::vector<u8>& tag) {
        const u32 block = world::block_of(state);
        const bool turns = block == world::block_of(blk::kJigsaw);  // (a joint that is not said goes by the state: see jigsaw)
        const u32 who = turns ? u32{state} : block;
        const auto [at, fresh] = by_number_.try_emplace(u64{number} << 32 | who, 0);
        if (!fresh) return at->second;
        std::string key(sizeof who + tag.size(), '\0');
        std::memcpy(key.data(), &who, sizeof who);
        std::memcpy(key.data() + sizeof who, tag.data(), tag.size());
        const auto [same, unseen] = by_content_.try_emplace(std::move(key), static_cast<u32>(out_.tags.size() + 1));
        if (unseen) out_.tags.push_back(made_of(state, tag));
        return at->second = same->second;
    }

    tpl::Tag made_of(u16 state, const std::vector<u8>& tag) {
        tpl::Tag row{};
        row.kind = tpl::TagKind::kNothing;
        nbt::Doc doc;
        if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
            return row;
        const nbt::Tag root = doc.root();
        const u32 block = world::block_of(state);
        const u8 type = world::block_info_of(state).block_entity;
        const bool draws = type != proto::gen::kNoBlockEntity && worldgen::draws_loot(type);
        // (What BlockEntity.saveWithFullMetadata says itself; and of what draws the seed of its loot as it is placed, that.)
        base::ByteBuf entries;
        nbt::Writer w(entries);
        for (const nbt::Tag e : root.entries())
            if (const std::string_view name = e.name();
                name != "id" && name != "x" && name != "y" && name != "z" && !(draws && name == "LootTableSeed"))
                w.put_raw(name, e.type, e.bytes());
        row.bytes = keep({entries.data, entries.len}), row.len = static_cast<u32>(entries.len);
        if (block == world::block_of(blk::kStructureBlock)) {
            // (StructureMode.LEGACY_CODEC: the constant's own name.)
            row.kind = str_or(root, "mode", "") == "DATA" ? tpl::TagKind::kMarker : tpl::TagKind::kNothing;
            if (row.kind == tpl::TagKind::kMarker) row.name = word(str_or(root, "metadata", ""));
        } else if (block == world::block_of(blk::kJigsaw)) {
            row.kind = tpl::TagKind::kJigsaw;
            row.jigsaw = static_cast<u32>(out_.jigsaws.size());
            out_.jigsaws.push_back(jigsaw(state, root));
        } else if (type != proto::gen::kNoBlockEntity) {
            row.kind = tpl::TagKind::kBlockEntity;
            row.name = word(world::block_entity_type_name(type));
            row.draws = draws;
            row.keeps = draws && root.get("LootTable").type == nbt::kString;
        }
        return row;
    }

    // StructureTemplate.JigsawBlockInfo.parse, and the state that JigsawReplacementProcessor reads.
    tpl::Jigsaw jigsaw(u16 state, nbt::Tag in) {
        // "nbt.read(name, Identifier.CODEC).orElse(JigsawBlockEntity.EMPTY_ID)"
        const auto name = [&](std::string_view key) {
            proto::Identifier id;
            const std::string_view text = str_or(in, key, "");
            if (text.empty() || !proto::parse_identifier(text, id)) return word("minecraft:empty");
            return word(std::string(id.ns) + ":" + std::string(id.path));
        };
        tpl::Jigsaw row{};
        row.name = name("name"), row.target = name("target"), row.pool = name("pool");
        // getDefaultJointType: aligned where it faces a side. (`orientation`: the first eight face down or up.)
        const std::string_view joint = str_or(in, "joint", "");
        row.rollable = joint == "rollable" || (joint != "aligned" && state - world::block_info_of(state).first_state < 8);
        row.placement_priority = int_or(in, "placement_priority", 0),
        row.selection_priority = int_or(in, "selection_priority", 0);
        const std::string becomes(str_or(in, "final_state", "minecraft:air"));
        u32 cursor = 0;
        cmd::BlockArg made;
        cmd::Error unread;
        row.state = cmd::parse_block(becomes, cursor, false, made, unread) ? made.state : kNoState;
        return row;
    }

    LoadedTemplate& out_;
    std::unordered_map<std::string, u32> words_;
    std::vector<std::pair<usize, usize>> places_;  // of each word in the letters
    std::unordered_map<u64, u32> by_number_;       // the file's number of a tag and the block that carries it
    std::unordered_map<std::string, u32> by_content_;
};

}  // namespace

std::unique_ptr<const LoadedTemplate> load_template(const LooseTemplate& from, std::string& why) {
    auto made = std::make_unique<LoadedTemplate>();
    Loader loader(*made);
    loader.palettes(from);
    loader.entities(from);
    if (!loader.finish(from.size, why)) return nullptr;
    return made;
}

}  // namespace server
