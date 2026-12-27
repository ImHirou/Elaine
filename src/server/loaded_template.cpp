// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/loaded_template.hpp"

#include <algorithm>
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
    // `most`: so many bytes all of it may take.
    Loader(const LooseTemplate& from, LoadedTemplate& out, u64 most)
        : from_(from), out_(out), most_(most), content_of_(from.tags.size(), kNew) {}

    bool palettes() {
        // (A tag of the file is a row for each kind of block that carries it, and a palette more may have another block there.)
        bool wide = u64{from_.tags.size()} * from_.palettes.size() > 0xFFFF;
        u64 count = 0;
        for (const auto& palette : from_.palettes) {
            count += palette.size();
            for (const LooseTemplate::Block& b : palette)
                wide |= (static_cast<u32>(b.at.x) | static_cast<u32>(b.at.y) | static_cast<u32>(b.at.z)) > 0xFF;
        }
        if (!room(count * (wide ? sizeof(worldgen::WideBlock) : sizeof(tpl::Block)) +
                  from_.palettes.size() * (sizeof(tpl::Palette) + sizeof(worldgen::TurnedJigsaws))))
            return false;
        if (wide)
            out_.wide.reserve(count);
        else
            out_.blocks.reserve(count);
        for (const auto& palette : from_.palettes) {
            out_.palettes.push_back(
                {static_cast<u32>(wide ? out_.wide.size() : out_.blocks.size()), static_cast<u32>(palette.size())});
            for (const LooseTemplate::Block& b : palette) {
                const u32 tag = b.tag < 0 ? 0 : tag_of(b.state, static_cast<u32>(b.tag));
                if (tag != 0 && !over_ && out_.tags[tag - 1].kind == tpl::TagKind::kJigsaw)  // (each is kept as it is turned)
                    room(sizeof(worldgen::TemplateJigsaw::Words) + 4 * sizeof(worldgen::TemplateJigsaw));
                if (over_) return false;
                if (wide)
                    out_.wide.push_back(
                        {static_cast<i16>(b.at.x), static_cast<i16>(b.at.y), static_cast<i16>(b.at.z), b.state, tag});
                else
                    out_.blocks.push_back({static_cast<u8>(b.at.x), static_cast<u8>(b.at.y), static_cast<u8>(b.at.z), 0, b.state,
                                           static_cast<u16>(tag)});
            }
        }
        return true;
    }

    bool entities() {
        for (const LooseTemplate::Entity& e : from_.entities) {
            worldgen::TemplateEntity its;
            if (!worldgen::read_template_entity(e, its)) continue;
            if (!room(sizeof(tpl::Entity) + its.entries.len)) return false;
            tpl::Entity row{e.x,       e.y,       e.z,       e.block.x,    e.block.y, e.block.z, its.yaw,
                            its.pitch, its.hangs, its.bonus, word(its.id), 0,         0};
            row.bytes = keep({its.entries.data, its.entries.len}), row.len = static_cast<u32>(its.entries.len);
            out_.entities.push_back(row);
        }
        return !over_;
    }

    bool finish(std::string& why) {
        if (over_) {
            why = "it has more names, or more palettes and tags for its length, than this server keeps of one";
            return false;
        }
        // (The names lie one behind the other: their places are known once all are there.)
        for (const auto& [at, len] : places_) out_.names.push_back(std::string_view(out_.letters).substr(at, len));
        out_.view = {.size = from_.size,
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
    static constexpr usize kMostWords = 0xFFFE;
    static constexpr u32 kNew = ~0u, kJigsaw = 1u << 16;

    // What a tag says, whichever block carries it: read once, for a file may have one that is as long as it likes at a block that
    // is another in each of a thousand palettes.
    struct Content {
        // The entries, but for those that a block entity says itself (BlockEntity.saveWithFullMetadata); [1]: and without the
        // seed of its loot, which is drawn as one is placed (`draws`).
        u32 at[2] = {}, len[2] = {};
        bool good = false, loot = false;
        bool marks = false;  // a structure block that marks a place, by this word
        u16 word = 0;
        i64 jigsaw[2] = {-1, -1};  // as one, where it faces a side or up and down (a joint that is not said goes by that)
    };

    bool room(u64 bytes) {
        weight_ += bytes;
        over_ |= weight_ > most_;
        return !over_;
    }

    u16 word(std::string_view text) {
        const auto [at, fresh] = words_.try_emplace(std::string(text), static_cast<u32>(places_.size()));
        if (fresh) {
            over_ |= places_.size() == kMostWords || !room(text.size() + sizeof(std::string_view));
            places_.push_back({out_.letters.size(), text.size()});
            out_.letters += text;
        }
        return static_cast<u16>(at->second);
    }

    u32 keep(std::span<const u8> bytes) {
        const u32 at = static_cast<u32>(out_.bytes.size());
        out_.bytes.insert(out_.bytes.end(), bytes.begin(), bytes.end());
        return at;
    }

    u32 content_of(u32 number) {
        u32& known = content_of_[number];
        if (known != kNew) return known;
        const std::vector<u8>& tag = from_.tags[number];
        const std::string_view text(reinterpret_cast<const char*>(tag.data()), tag.size());
        const auto [same, unseen] = by_text_.try_emplace(text, static_cast<u32>(contents_.size()));
        if (unseen) contents_.push_back(read(tag));
        return known = same->second;
    }
    Content read(const std::vector<u8>& tag) {
        Content out;
        nbt::Doc doc;
        if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
            return out;
        const nbt::Tag root = doc.root();
        const bool seeded = static_cast<bool>(root.get("LootTableSeed"));
        if (!room((tag.size() + 14) * (seeded ? 2 : 1))) return out;
        for (u32 draws = 0; draws < (seeded ? 2u : 1u); ++draws) {
            base::ByteBuf entries;
            nbt::Writer w(entries);
            for (const nbt::Tag e : root.entries())
                if (const std::string_view name = e.name();
                    name != "id" && name != "x" && name != "y" && name != "z" && !(draws && name == "LootTableSeed"))
                    w.put_raw(name, e.type, e.bytes());
            // (BlockEntity.saveWithFullMetadata says them always, and so does every row of the jar's.)
            if (!root.get("components")) w.begin_compound("components"), w.end_compound();
            out.at[draws] = keep({entries.data, entries.len}), out.len[draws] = static_cast<u32>(entries.len);
        }
        if (!seeded) out.at[1] = out.at[0], out.len[1] = out.len[0];
        out.loot = root.get("LootTable").type == nbt::kString;
        // (StructureMode.LEGACY_CODEC: the constant's own name.)
        out.marks = str_or(root, "mode", "") == "DATA";
        if (out.marks) out.word = word(str_or(root, "metadata", ""));
        out.good = true;
        return out;
    }

    // The number of a tag as a block carries it, from 1: what it is goes by the block. (Many blocks carry the same - the lamps of
    // a city, its jigsaws -: one row for all of those.)
    u32 tag_of(u16 state, u32 number) {
        const u32 content = content_of(number), block = world::block_of(state);
        // (`orientation`: the first eight face down or up.)
        const bool upright = state - world::block_info_of(state).first_state < 8;
        const u32 who = block == world::block_of(blk::kJigsaw) ? kJigsaw | u32{upright} : block;
        const auto [at, fresh] = rows_.try_emplace(u64{content} << 32 | who, static_cast<u32>(out_.tags.size() + 1));
        if (fresh && room(sizeof(tpl::Tag))) out_.tags.push_back(made_of(contents_[content], state, who, from_.tags[number]));
        return at->second;
    }

    tpl::Tag made_of(Content& its, u16 state, u32 who, const std::vector<u8>& tag) {
        const u8 type = world::block_info_of(state).block_entity;
        const bool draws = type != proto::gen::kNoBlockEntity && worldgen::draws_loot(type);
        tpl::Tag row{tpl::TagKind::kNothing, false, false, 0, its.at[draws], its.len[draws], 0};
        if (!its.good) return row;
        if (who & kJigsaw) {
            i64& known = its.jigsaw[who & 1];
            if (known < 0 && room(sizeof(tpl::Jigsaw))) {
                known = static_cast<i64>(out_.jigsaws.size());
                out_.jigsaws.push_back(jigsaw(who & 1, tag));
            }
            row.kind = tpl::TagKind::kJigsaw, row.jigsaw = static_cast<u32>(std::max<i64>(known, 0));
        } else if (who == world::block_of(blk::kStructureBlock)) {
            if (its.marks) row.kind = tpl::TagKind::kMarker, row.name = its.word;
        } else if (type != proto::gen::kNoBlockEntity) {
            row.kind = tpl::TagKind::kBlockEntity;
            row.name = word(world::block_entity_type_name(type));
            row.draws = draws, row.keeps = draws && its.loot;
        }
        return row;
    }

    // StructureTemplate.JigsawBlockInfo.parse, and the state that JigsawReplacementProcessor reads.
    tpl::Jigsaw jigsaw(bool upright, const std::vector<u8>& tag) {
        nbt::Doc doc;
        doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted);
        const nbt::Tag in = doc.root();
        // "nbt.read(name, Identifier.CODEC).orElse(JigsawBlockEntity.EMPTY_ID)"
        const auto name = [&](std::string_view key) {
            proto::Identifier id;
            const std::string_view text = str_or(in, key, "");
            if (text.empty() || !proto::parse_identifier(text, id)) return word("minecraft:empty");
            return word(std::string(id.ns) + ":" + std::string(id.path));
        };
        tpl::Jigsaw row{};
        row.name = name("name"), row.target = name("target"), row.pool = name("pool");
        const std::string_view joint = str_or(in, "joint", "");  // (getDefaultJointType: aligned where it faces a side)
        row.rollable = joint == "rollable" || (joint != "aligned" && upright);
        row.placement_priority = int_or(in, "placement_priority", 0),
        row.selection_priority = int_or(in, "selection_priority", 0);
        const std::string becomes(str_or(in, "final_state", "minecraft:air"));
        u32 cursor = 0;
        cmd::BlockArg made;
        cmd::Error unread;
        row.state = cmd::parse_block(becomes, cursor, false, made, unread) ? made.state : kNoState;
        return row;
    }

    const LooseTemplate& from_;
    LoadedTemplate& out_;
    const u64 most_;
    u64 weight_ = 0;
    bool over_ = false;
    std::unordered_map<std::string, u32> words_;
    std::vector<std::pair<usize, usize>> places_;  // of each word in the letters
    std::vector<u32> content_of_;                  // by the file's number of a tag
    std::unordered_map<std::string_view, u32> by_text_;
    std::vector<Content> contents_;
    std::unordered_map<u64, u32> rows_;  // by content and what block carries it
};

}  // namespace

std::unique_ptr<LoadedTemplate> load_template(const LooseTemplate& from, std::string& why, u64 most) {
    auto made = std::make_unique<LoadedTemplate>();
    Loader loader(from, *made, most);
    const bool all = loader.palettes() && loader.entities();
    if (!loader.finish(why) || !all) return nullptr;
    return made;
}

}  // namespace server
