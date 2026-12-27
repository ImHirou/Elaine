// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/templates.hpp"

#include <algorithm>
#include <filesystem>
#include <unordered_set>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "server/save/files.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"
#include "world/region.hpp"
#include "worldgen/names.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using worldgen::LooseTemplate;
using worldgen::Pos;
namespace gen = proto::gen;
namespace limits = template_limits;

namespace {

// The version that calls a block state's name "id" and its properties "properties" (NbtUtils.packBlockState: "version < 5006" has
// "Name" and "Properties").
constexpr i32 kBlockStateIds = 5006;
constexpr i32 kNoVersion = 500;  // TemplateSource.readStructure: "NbtUtils.getDataVersion(tag, 500)"

// CompoundTag.getListOrEmpty: a list and no array.
nbt::Tag list_of(nbt::Tag in, std::string_view key) {
    const nbt::Tag t = in.get(key);
    return t.type == nbt::kList ? t : nbt::Tag{};
}

// ListTag.getIntOr(i, 0) of the first three; getDoubleOr.
void three(nbt::Tag list, i32 (&out)[3]) {
    out[0] = out[1] = out[2] = 0;
    if (!list) return;
    u32 i = 0;
    for (const nbt::Tag e : list.elements()) {
        if (i == 3) break;
        out[i++] = e.numeric() ? e.int_value() : 0;
    }
}
void three(nbt::Tag list, double (&out)[3]) {
    out[0] = out[1] = out[2] = 0.0;
    if (!list) return;
    u32 i = 0;
    for (const nbt::Tag e : list.elements()) {
        if (i == 3) break;
        out[i++] = e.numeric() ? e.as_double() : 0.0;
    }
}

bool within_reach(const i32 (&p)[3]) {
    return std::ranges::all_of(p, [](i32 v) { return v >= -limits::kSide && v < limits::kSide; });
}

// "info.state.getBlock().hasDynamicShape()", or not "info.state.isCollisionShapeFullBlock(EmptyBlockGetter.INSTANCE, ZERO)": of
// the blocks whose shape is dynamic (their properties say it) a shulker box alone has the whole one where nothing is asked.
bool whole_block(world::BlockState s) {
    return (gen::physics::kState[s] & gen::physics::kShapeMask) == gen::physics::kShapeCube &&
           world::block_info_of(s).kind != gen::block_kind::kShulkerBox;
}

// A compound out of a document, in the network form.
std::vector<u8> compound_of(nbt::Tag tag) {
    std::vector<u8> out;
    const std::span<const u8> bytes = tag.bytes();
    out.reserve(1 + bytes.size());
    out.push_back(nbt::kCompound);
    out.insert(out.end(), bytes.begin(), bytes.end());
    return out;
}

usize weight_of(const LooseTemplate& t) {
    usize n = sizeof t;
    for (const auto& palette : t.palettes) n += sizeof palette + palette.capacity() * sizeof(LooseTemplate::Block);
    for (const auto& tag : t.tags) n += sizeof tag + tag.capacity();
    for (const auto& e : t.entities) n += sizeof e + e.tag.capacity();
    return n;
}

}  // namespace

// ---------------------------------------------------------------------------- a template and its tag

void order_blocks(std::vector<LooseTemplate::Block>& blocks) {
    std::vector<LooseTemplate::Block> lots[3];  // fullBlockList, otherBlocksList, blockEntitiesList (addToLists)
    for (const LooseTemplate::Block& b : blocks) lots[b.tag >= 0 ? 2 : whole_block(b.state) ? 0 : 1].push_back(b);
    const auto before = [](const LooseTemplate::Block& a, const LooseTemplate::Block& b) {
        if (a.at.y != b.at.y) return a.at.y < b.at.y;
        return a.at.x != b.at.x ? a.at.x < b.at.x : a.at.z < b.at.z;
    };
    auto to = blocks.begin();
    for (std::vector<LooseTemplate::Block>& lot : lots) {
        // (What was ordered once is so still - a file that was saved, a world that is read in this order. Of two in one place the
        // first stays first: List.sort is stable.)
        if (!std::ranges::is_sorted(lot, before)) std::ranges::stable_sort(lot, before);
        to = std::ranges::copy(lot, to).out;
    }
}

bool read_template(nbt::Tag root, LooseTemplate& out, std::string& why) {
    out = {};
    if (root.type != nbt::kCompound) {
        why = "it is no compound";
        return false;
    }
    const bool old = int_or(root, "DataVersion", kNoVersion) < kBlockStateIds;
    i32 v[3];
    three(list_of(root, "size"), v);
    // (Vanilla takes any three numbers. Whoever goes over the ground beneath one goes by them, and would not come back.)
    if (!std::ranges::all_of(v, [](i32 side) { return side >= -limits::kSide && side <= limits::kSide; })) {
        why = "it says that it is larger than this server places at once";
        return false;
    }
    out.size = {v[0], v[1], v[2]};

    // loadPalette, of each: NbtUtils.readBlockState - of what is no compound, and of a block there is not, air.
    const auto states_of = [&](nbt::Tag palette) {
        std::vector<u16> states;
        if (!palette) return states;
        states.reserve(palette.size());
        for (const nbt::Tag e : palette.elements()) {
            world::BlockState s = world::kAir;
            if (const bool before = old && !e.get("id"); e.type == nbt::kCompound)  // (one that was brought up to date has it)
                block_state_of(e, s, before ? "Name" : "id", before ? "Properties" : "properties");
            states.push_back(s);
        }
        return states;
    };
    std::vector<std::vector<u16>> palettes;
    if (const nbt::Tag several = root.get("palettes"); several.type == nbt::kList) {
        if (several.size() > limits::kBlocks) {
            why = "it has too many palettes";
            return false;
        }
        for (const nbt::Tag e : several.elements()) palettes.push_back(states_of(e.type == nbt::kList ? e : nbt::Tag{}));
    } else {
        palettes.push_back(states_of(list_of(root, "palette")));
    }

    const nbt::Tag blocks = list_of(root, "blocks");
    if (const usize n = blocks ? blocks.size() : 0; n * palettes.size() > limits::kBlocks) {
        why = "it has more blocks than this server places at once";
        return false;
    }
    out.palettes.resize(palettes.size());
    for (auto& palette : out.palettes) palette.reserve(blocks ? blocks.size() : 0);
    i32 lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    if (blocks) {
        bool any = false;
        for (const nbt::Tag b : blocks.elements()) {
            if (b.type != nbt::kCompound) continue;
            i32 at[3];
            three(list_of(b, "pos"), at);
            if (!within_reach(at)) {
                why = "a block of it is too far from its corner";
                return false;
            }
            for (u32 i = 0; i < 3; ++i)
                lo[i] = any ? std::min(lo[i], at[i]) : at[i], hi[i] = any ? std::max(hi[i], at[i]) : at[i];
            any = true;
            i32 tag = -1;
            if (const nbt::Tag carried = b.get("nbt"); carried.type == nbt::kCompound) {
                tag = static_cast<i32>(out.tags.size());
                out.tags.push_back(compound_of(carried));
            }
            const i32 id = int_or(b, "state", 0);
            for (usize p = 0; p < palettes.size(); ++p) {
                const bool there = id >= 0 && static_cast<usize>(id) < palettes[p].size();  // (SimplePalette.stateFor: else air)
                out.palettes[p].push_back(
                    {{at[0], at[1], at[2]}, there ? palettes[p][static_cast<usize>(id)] : u16{world::kAir}, tag});
            }
        }
    }
    if ((i64{hi[0]} - lo[0] + 1) * (i64{hi[1]} - lo[1] + 1) * (i64{hi[2]} - lo[2] + 1) > limits::kCells) {
        why = "it is larger than this server places at once";
        return false;
    }
    for (auto& palette : out.palettes) order_blocks(palette);

    if (const nbt::Tag entities = list_of(root, "entities")) {
        for (const nbt::Tag e : entities.elements()) {
            const nbt::Tag tag = e.get("nbt");
            if (tag.type != nbt::kCompound) continue;
            LooseTemplate::Entity made;
            double at[3];
            i32 block[3];
            three(list_of(e, "pos"), at);
            three(list_of(e, "blockPos"), block);
            // (Vanilla takes any place. One that far off is in no world, or in nobody's.)
            if (!within_reach(block) ||
                !std::ranges::all_of(at, [](double c) { return c > -limits::kSide && c < limits::kSide; }))
                continue;
            if (out.entities.size() == limits::kEntities) {
                why = "it has more entities than this server makes at once";
                return false;
            }
            made.x = at[0], made.y = at[1], made.z = at[2];
            made.block = {block[0], block[1], block[2]};
            made.tag = compound_of(tag);
            out.entities.push_back(std::move(made));
        }
    }
    return true;
}

bool read_template_file(std::span<const u8> gzipped, LooseTemplate& out, nbt::upgrade::Said& said, std::string& why) {
    std::vector<u8> bytes;
    base::ByteBuf now;
    nbt::Doc doc;
    constexpr nbt::Limits kMost{limits::kWeight, 512};
    if (!world::inflate_gzip(gzipped, bytes, limits::kBytes)) {
        why = "it is no gzipped file, or larger than one of these may be";
        return false;
    }
    if (doc.parse(bytes, nbt::Form::kNamed, kMost) != nbt::Error::kNone) {
        why = "it is no tag, or larger than one of these may be";
        return false;
    }
    if (nbt::upgrade::structure(doc.root(), nbt::upgrade::version_of(doc.root()), now, said) &&
        (now.len > limits::kBytes || doc.parse({now.data, now.len}, nbt::Form::kNameless, kMost) != nbt::Error::kNone)) {
        why = "it is of an older version, and larger in this one than one of these may be";
        return false;
    }
    return read_template(doc.root(), out, why);
}

void say_not_understood(const nbt::upgrade::Said& said, std::string_view id, const std::string& from, std::mutex& mutex,
                        std::set<std::string>& told) {
    for (const nbt::upgrade::Said::Line& line : said.lines()) {
        const std::string kind(nbt::upgrade::name_of(line.kind));
        {
            std::lock_guard lock(mutex);
            if (!told.insert(from + "/" + kind).second) continue;
        }
        std::string what = line.what;
        for (char& c : what)
            if (static_cast<u8>(c) < 0x20 || c == 0x7f) c = '?';  // (a stranger's: no line of its own in the log)
        LOG_WARN("Structures of %s are of an older version, and what they say of some %s is not understood: \"%s\", in %.*s",
                 from.c_str(), kind.c_str(), what.c_str(), static_cast<int>(id.size()), id.data());
    }
}

u64 write_template(const LooseTemplate& t, base::ByteBuf& out) {
    base::ByteBuf made;
    nbt::Writer w(made);
    w.root(nbt::kCompound);
    const auto list_of_three = [&](std::string_view name, Pos p) {
        w.begin_list(name, nbt::kInt, 3);
        w.put_int(p.x), w.put_int(p.y), w.put_int(p.z);
    };
    // NbtUtils.writeBlockState
    const auto put_state = [&](world::BlockState state) {
        const u32 block = world::block_of(state);
        w.put_string("id", world::block_name(block));
        if (const u32 n = world::block_property_count(block); n != 0) {
            w.begin_compound("properties");
            for (u32 i = 0; i < n; ++i) {
                const world::BlockProperty p = world::block_property(block, i);
                w.put_string(p.name, p.values[(state - world::block_info(block).first_state) / p.stride % p.values.size()]);
            }
            w.end_compound();
        }
        w.end_compound();
    };
    const auto put_palette = [&](const std::vector<u16>& states) {
        for (const u16 s : states) put_state(s);
    };
    if (t.palettes.empty()) {
        w.begin_list("blocks", nbt::kEnd, 0);
        w.begin_list("palette", nbt::kEnd, 0);
    } else {
        // SimplePalette.idFor: the first palette's states by when they come; what the others have in the same places.
        // ("addMapping( this.palettes.get(p).blocks().get(i).state, id)": of two that are one state in the first the last is
        // kept.)
        std::vector<std::vector<u16>> palettes(t.palettes.size());
        std::unordered_map<u16, i32> ids;
        const std::vector<LooseTemplate::Block>& main = t.palettes[0];
        w.begin_list("blocks", main.empty() ? nbt::kEnd : nbt::kCompound, static_cast<u32>(main.size()));
        for (usize i = 0; i < main.size(); ++i) {
            const LooseTemplate::Block& b = main[i];
            list_of_three("pos", b.at);
            const auto [at, fresh] = ids.try_emplace(b.state, static_cast<i32>(ids.size()));
            const usize id = static_cast<usize>(at->second);
            if (fresh)
                for (auto& palette : palettes) palette.push_back(b.state);
            w.put_int("state", at->second);
            if (b.tag >= 0) {
                const std::vector<u8>& tag = t.tags[static_cast<usize>(b.tag)];
                w.put_raw("nbt", nbt::kCompound, {tag.data() + 1, tag.size() - 1});
            }
            w.end_compound();
            for (usize p = 1; p < palettes.size(); ++p)
                if (i < t.palettes[p].size()) palettes[p][id] = t.palettes[p][i].state;
        }
        const nbt::Type of = palettes[0].empty() ? nbt::kEnd : nbt::kCompound;
        if (palettes.size() == 1) {
            w.begin_list("palette", of, static_cast<u32>(palettes[0].size()));
            put_palette(palettes[0]);
        } else {
            w.begin_list("palettes", nbt::kList, static_cast<u32>(palettes.size()));
            for (const auto& palette : palettes) {
                w.begin_list(of, static_cast<u32>(palette.size()));
                put_palette(palette);
            }
        }
    }
    w.begin_list("entities", t.entities.empty() ? nbt::kEnd : nbt::kCompound, static_cast<u32>(t.entities.size()));
    for (const LooseTemplate::Entity& e : t.entities) {
        w.begin_list("pos", nbt::kDouble, 3);
        w.put_double(e.x), w.put_double(e.y), w.put_double(e.z);
        list_of_three("blockPos", e.block);
        w.put_raw("nbt", nbt::kCompound, {e.tag.data() + 1, e.tag.size() - 1});
        w.end_compound();
    }
    list_of_three("size", t.size);
    w.put_int("DataVersion", gen::kWorldVersion);
    w.end_compound();

    // (Every compound's entries as a HashMap hands them out, which is how vanilla writes one.)
    nbt::Doc doc;
    if (doc.parse({made.data, made.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return ~u64{0};
    nbt::Writer(out).root(nbt::kCompound, "");
    nbt::write_map_order(doc.root(), out);
    return doc.weight();
}

// ---------------------------------------------------------------------------- where they are

namespace {

constexpr std::string_view kFolder = "structure", kEnding = ".nbt";

// FileUtil.isPathPartPortable: not RESERVED_WINDOWS_FILENAMES,
// ".*\\.|(?:COM|CLOCK\\$|CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\..*)?" whatever its case. (Of an identifier: small letters, and
// no '$'.)
bool portable(std::string_view part) {
    if (part.ends_with('.')) return false;
    const std::string_view name = part.substr(0, part.find('.'));
    if (name == "com" || name == "con" || name == "prn" || name == "aux" || name == "nul") return false;
    return !(name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt")) && name[3] >= '1' && name[3] <= '9');
}

}  // namespace

bool Templates::file_of(const std::string& dir, std::string_view id, std::string& path, std::string& why) {
    proto::Identifier name;
    if (!proto::parse_identifier(id, name)) {
        why = "that is no name";
        return false;
    }
    // FileToIdConverter.idToFile, then FileUtil.decomposePath: no part of it is empty, "." or ".."; and each is portable.
    const std::string file = std::string(kFolder) + "/" + std::string(name.path) + std::string(kEnding);
    for (usize at = 0; at <= file.size();) {
        const usize end = std::min(file.find('/', at), file.size());
        const std::string_view part = std::string_view(file).substr(at, end - at);
        if (part.empty() || part == "." || part == "..") {
            why = "Invalid path '" + file + "'";
            return false;
        }
        if (!portable(part)) {
            why = "Resource path '" + std::string(name.ns) + ":" + file + "' is not portable";
            return false;
        }
        at = end + 1;
    }
    path = dir + "/generated/" + std::string(name.ns) + "/" + file;
    return true;
}

void Templates::open(const std::string& dir, bool writes) {
    std::lock_guard lock(mutex_);
    dir_ = dir;
    writes_ = writes;
}

// tryLoad: "for (TemplateSource source : this.sources)" - the world's `generated/`, then the resources: the packs' and, below
// them, the jar's. What is there and cannot be read is said ("Couldn't load structure"), and the next is asked.
// TemplateSource.readStructure: a file of any version, brought up to this one (DataFixTypes.STRUCTURE.updateToCurrentVersion).
// `from`: whose it is, for the log.
Templates::Ptr Templates::read(std::string_view id, std::span<const u8> gzipped, const std::string& from) {
    std::string why;
    nbt::upgrade::Said said;
    auto made = std::make_shared<LooseTemplate>();
    const bool good = read_template_file(gzipped, *made, said, why);
    say_not_understood(said, id, from, mutex_, said_);
    if (good) return made;
    LOG_ERROR("Couldn't load structure %.*s from %s: %s", static_cast<int>(id.size()), id.data(), from.c_str(), why.c_str());
    return nullptr;
}

Templates::Ptr Templates::load(std::string_view id, const Packs* packs) {
    std::string path, why;
    std::vector<u8> bytes;
    if (!dir_.empty() && file_of(dir_, id, path, why) && file_there(path, bytes, limits::kBytes))
        if (Ptr made = read(id, bytes, "generated")) return made;
    if (packs) {
        std::string pack;
        bytes.clear();
        const Packs::Has has = packs->read(id, bytes, pack);
        if (has == Packs::Has::kOne) return read(id, bytes, "the data pack " + pack);
        if (has == Packs::Has::kBlocked) return nullptr;
    }
    const u32 own = worldgen::find_template(id);
    if (own == ~0u) return nullptr;
    auto made = std::make_shared<LooseTemplate>();
    worldgen::take_template(own, *made);
    return made;
}

bool Templates::exists(std::string_view id) {
    std::shared_ptr<const Packs> packs;
    {
        const std::string name(id);
        std::lock_guard lock(mutex_);
        if (const auto it = kept_.find(name); it != kept_.end()) return it->second.what != nullptr;
        if (out_.contains(name)) return true;
        packs = packs_;
    }
    std::string path, why;
    std::error_code ec;
    if (!dir_.empty() && file_of(dir_, id, path, why) && std::filesystem::is_regular_file(path, ec)) return true;
    if (packs && packs->length(id) > 0) return true;
    if (packs && packs->took_away(id)) return false;
    const u32 own = worldgen::find_template(id);
    return own != ~0u && worldgen::has_template(own);
}

bool Templates::takes_long(std::string_view id) {
    std::shared_ptr<const Packs> packs;
    {
        const std::string name(id);
        std::lock_guard lock(mutex_);
        if (kept_.contains(name) || out_.contains(name)) return false;
        packs = packs_;
    }
    std::string path, why;
    if (!dir_.empty() && file_of(dir_, id, path, why)) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (!ec && size > kLong) return true;
    }
    return packs && packs->length(id) > kLong;
}

void Templates::drop(const std::string& name) {
    const auto it = kept_.find(name);
    if (it == kept_.end()) return;
    (it->second.own ? own_bytes_ : kept_bytes_) -= it->second.weighs;
    kept_.erase(it);
}

void Templates::keep(const std::string& name, Ptr what, bool own) {
    drop(name);
    const usize weighs = what ? weight_of(*what) : 0;
    kept_[name] = {std::move(what), weighs, ++clock_, own};
    (own ? own_bytes_ : kept_bytes_) += weighs;
    trim();
}

Templates::Ptr Templates::get(std::string_view id) {
    const std::string name(id);
    std::shared_ptr<const Packs> packs;
    u64 forgets;
    {
        std::lock_guard lock(mutex_);
        if (const auto it = kept_.find(name); it != kept_.end()) {
            it->second.used = ++clock_;
            return it->second.what;
        }
        // (On its way to the disk: that is what its file has.)
        if (const auto it = out_.find(name); it != out_.end()) return it->second.latest;
        forgets = forgets_, packs = packs_;
    }
    Ptr made = load(id, packs.get());
    std::lock_guard lock(mutex_);
    if (const auto it = kept_.find(name); it != kept_.end()) return it->second.what;  // (another thread asked at the same time)
    // (Meanwhile the packs may be others: it is what was asked for, and is not kept.)
    if (LIKELY(forgets == forgets_)) keep(name, made, false);
    return made;
}

bool Templates::put(std::string_view id, Ptr made) {
    const std::string name(id);
    std::lock_guard lock(mutex_);
    drop(name);
    if (own_bytes_ + weight_of(*made) > kMostOwn) return false;
    keep(name, std::move(made), true);
    return true;
}

void Templates::remove(std::string_view id) {
    const std::string name(id);
    std::lock_guard lock(mutex_);
    ++forgets_;
    drop(name);
    if (const auto it = out_.find(name); it != out_.end()) it->second.forgotten = true;
}

void Templates::clear() {
    std::lock_guard lock(mutex_);
    ++forgets_;
    kept_.clear();
    kept_bytes_ = own_bytes_ = 0;
    for (auto& [name, out] : out_) out.forgotten = true;
}

std::shared_ptr<const void> Templates::set_packs(std::shared_ptr<const Packs> packs) {
    struct Gone {
        std::shared_ptr<const Packs> packs;
        std::unordered_map<std::string, Kept> kept;
    };
    auto gone = std::make_shared<Gone>();
    gone->packs = std::move(packs);
    std::lock_guard lock(mutex_);
    packs_.swap(gone->packs);
    kept_.swap(gone->kept);
    kept_bytes_ = own_bytes_ = 0;
    said_.clear();
    ++forgets_;  // (what is read of the packs that were is not kept from here on)
    for (auto& [name, out] : out_) out.forgotten = true;
    return gone;
}

// Vanilla keeps every template that was ever asked for, and every name there was none of. Here what would be found again goes,
// the one that nobody has asked for the longest first.
void Templates::trim() {
    if (LIKELY(kept_bytes_ <= kMostKept && kept_.size() <= kMostNames)) return;
    // Down to three quarters at once: whoever asks for thousands of names has this walk seldom.
    std::vector<std::pair<u64, std::string>> by_age;
    for (const auto& [name, k] : kept_)
        if (!k.own && k.used != clock_) by_age.emplace_back(k.used, name);
    std::ranges::sort(by_age);
    for (const auto& [used, name] : by_age) {
        if (kept_bytes_ <= kMostKept / 4 * 3 && kept_.size() <= kMostNames / 4 * 3) return;
        drop(name);
    }
}

std::vector<std::string> Templates::list() {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    const auto add = [&](std::string id) {
        if (seen.insert(id).second) out.push_back(std::move(id));
    };
    if (!dir_.empty()) {
        // PathPackResources.getNamespaces, listResources: what is no name is passed over.
        namespace fs = std::filesystem;
        std::error_code ec;
        for (fs::directory_iterator spaces(dir_ + "/generated", ec), none; !ec && spaces != none; spaces.increment(ec)) {
            const std::string space = spaces->path().filename().string();
            const fs::path top = spaces->path() / std::string(kFolder);
            std::error_code inner;
            for (fs::recursive_directory_iterator at(top, inner), end; !inner && at != end; at.increment(inner)) {
                std::error_code kind;
                if (!at->is_regular_file(kind)) continue;
                std::string path = at->path().lexically_relative(top).generic_string();
                proto::Identifier name;
                if (!path.ends_with(kEnding)) continue;
                path.resize(path.size() - kEnding.size());
                const std::string id = space + ":" + path;
                if (proto::parse_identifier(id, name) && name.ns == space) add(id);
                if (out.size() >= 65536) return out;  // (ours: a list for somebody who types)
            }
        }
    }
    std::shared_ptr<const Packs> packs;
    {
        std::lock_guard lock(mutex_);
        packs = packs_;
    }
    if (packs) packs->each([&](std::string_view id) { add(std::string(id)); });
    for (u32 i = 0; i < worldgen::template_count(); ++i) {
        std::string id(worldgen::template_name(i));
        if (worldgen::has_template(i) && !(packs && packs->took_away(id))) add(std::move(id));
    }
    return out;
}

// ---------------------------------------------------------------------------- to the disk

u64 Templates::begin_save(std::string_view id, Ptr what) {
    const std::string name(id);
    std::lock_guard lock(mutex_);
    drop(name);
    Out& o = out_[name];
    o.latest = std::move(what);
    o.forgotten = false;
    ++o.flying;
    return o.number = ++saves_;
}

bool Templates::save(std::string_view id, u64 number, std::string& why) {
    const std::string name(id);
    Ptr what;
    {
        std::lock_guard lock(mutex_);
        what = out_.at(name).latest;  // (or a later one: it would be written over at once)
    }
    std::string path, beside;
    bool good = file_of(dir_, id, path, why);
    if (good && !writes_) {
        why = "this server only reads its world";
        good = false;
    }
    // (A world that is not kept: what is in memory is all there is of anything.)
    const bool kept = !dir_.empty();
    if (good && kept) {
        base::ByteBuf raw;
        constexpr usize kLeast = 36;  // bytes that a block is at the least: asked first, for what is made of them is larger still
        const bool many = !what->palettes.empty() && what->palettes[0].size() > limits::kBytes / kLeast;
        const u64 weighs = many ? ~u64{0} : write_template(*what, raw);
        if (raw.len > limits::kBytes || weighs > limits::kWeight) {
            why = "it is more than this server would read again";
            good = false;
        } else {
            std::vector<u8> bytes;
            world::deflate_gzip({raw.data, raw.len}, bytes);
            beside = temporary_name(path + "." + std::to_string(number));
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
            const base::File fd = base::open_file(beside.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenTruncate);
            good = fd >= 0 && base::pwrite_all(fd, bytes.data(), bytes.size(), 0);
            if (!good) why = base::file_error();
            if (fd >= 0) base::close_file(fd);
        }
    }
    std::lock_guard lock(mutex_);
    Out& o = out_.at(name);
    if (good && kept) {
        if (number < o.there) {
            base::remove_file(beside.c_str());  // (one that was asked for later is there by now)
        } else if (base::replace_file(beside.c_str(), path.c_str())) {
            o.there = number;
        } else {
            why = base::file_error();
            good = false;
        }
    }
    if (!good && !beside.empty()) base::remove_file(beside.c_str());
    if (--o.flying != 0) return good;
    // The last of them: it stays in memory, unless a signal has saved another by now, or it was told to be forgotten. (Vanilla
    // has it there whatever became of its file.)
    if (o.latest == what && !o.forgotten && !kept_.contains(name)) {
        const bool own = !good || !kept;
        if (!own || own_bytes_ + weight_of(*what) <= kMostOwn) keep(name, what, own);
    }
    out_.erase(name);
    return good;
}

}  // namespace server
