// SPDX-License-Identifier: GPL-3.0-or-later
// What a text shows of whom it names and of what they have (net.minecraft.network.chat.contents.SelectorContents, NbtContents and
// its EntityDataSource, BlockDataSource, StorageDataSource: 26.3), where one is resolved: Game::Scores::resolve.
//
// A text that a command says brings whom it names in other dimensions, and their data (Game::selectors_of); one that nobody typed
// - a sign's, a book's - and one that somebody's data turned out to be is about those that are in this dimension. What players
// are called that are in another one, or between two, the list of who is online says of either, and nobody is asked for it. Of a
// block it shows what is in the source's level, if that is this game's.
#include <algorithm>

#include "server/commands/data_access.hpp"
#include "text/nbt_text.hpp"

namespace server {

using text::Text;

namespace {

using Part = std::vector<u8>;  // a component's tag

Part encoded(const Text& text) {
    base::ByteBuf b;
    text.encode(b);
    return {b.data, b.data + b.len};
}

// A list of components: its first with the others behind it (ComponentSerialization.createFromList) - which is what
// "left.append(separator).append(right)" makes of them. Of none the empty text, of one that one.
void join(const std::vector<Part>& parts, const Part& separator, bool under_nothing, base::ByteBuf& out) {
    static const Part kNothing = {nbt::kString, 0, 0};
    std::vector<const Part*> all;
    if (under_nothing && parts.size() > 1) all.push_back(&kNothing);
    for (const Part& p : parts) {
        if (&p != &parts[0]) all.push_back(&separator);
        all.push_back(&p);
    }
    if (all.empty()) all.push_back(&kNothing);
    if (all.size() == 1) return out.append(all[0]->data(), all[0]->size());
    u8 of = (*all[0])[0];
    for (const Part* p : all)
        if ((*p)[0] != of) of = nbt::kCompound;
    nbt::Writer w(out);
    w.root(nbt::kList);
    w.begin_list(static_cast<nbt::Type>(of), static_cast<u32>(all.size()));
    for (const Part* p : all) {
        const std::span<const u8> payload(p->data() + 1, p->size() - 1);
        if ((*p)[0] == of) {
            w.put_raw(payload);
        } else {
            w.put_raw("", static_cast<nbt::Type>((*p)[0]), payload);
            w.end_compound();
        }
    }
}

}  // namespace

void Game::DataAccess::fill(Game& g, const text::Hole& hole, const cmd::Source& source, const cmd::Invocation* in,
                            const text::Fill& fill, DataBudget& budget, const char*& wrong, base::ByteBuf& out) {
    using text::Hole;
    static const Part kGrey = encoded(Text::literal(", ").color(text::Color::kGray));  // DEFAULT_SEPARATOR
    static const Part kPlain = encoded(Text::literal(", "));                           // DEFAULT_NO_STYLE_SEPARATOR
    std::vector<Part> parts;
    const bool data = hole.kind == Hole::kData;
    if (wrong) return join(parts, kPlain, false, out);
    // "if (context.resolvedComponentCount().intValue() > context.resolvedComponentLimit()) return Component.empty()"
    if (data && budget.count++ > 65536) return join(parts, kPlain, false, out);
    // (Ours: what one text costs has an end - DataBudget -, and nothing more is found behind it.)
    if (nbt::spent(&budget.work, DataBudget::kOfOne)) return join(parts, kPlain, false, out);

    // ---- EntitySelector.findEntities, of whom it names and of whose data it shows
    const cmd::NamedList* named = nullptr;
    cmd::NamedList listed;
    const Gone* gone =
        nullptr;  // ("@s" of one that this run has taken out of the world: what it is called is known, not its data)
    std::vector<u32> slots;
    if (!data || hole.source == Hole::kEntity) {
        const std::string& of = data ? hole.where : hole.of;
        cmd::Selector sel;
        cmd::Error none;
        u32 at = 0;
        if (!cmd::parse_selector(of, at, cmd::Type::kEntities, true, sel, none)) return join(parts, kPlain, false, out);
        if (sel.uses_selector && source.level < cmd::kGamemasters) {  // checkPermissions
            wrong = "argument.entity.selector.not_allowed";
            return join(parts, kPlain, false, out);
        }
        if (in)
            for (const cmd::Invocation::Step& s : in->steps) {
                if (!s.value || s.value->type != cmd::Type::kComponent) continue;
                for (const cmd::MessagePart& part : s.value->parts)
                    if (part.text == of && part.tag == data && !named) named = in->named_for(part.selector);
            }
        if (!named) {
            if (sel.uses_selector && nbt::spent(&budget.work, g.ents_.size())) return join(parts, kPlain, false, out);
            // (LineSelector::listed: where the list answers for all it names elsewhere, a line has asked no other game.)
            if (!data && g.others_.count() != 0 && (!sel.includes_entities || sel.by_name || sel.by_uuid || sel.current_entity)) {
                g.name_here(sel, source, false, listed);
                g.name_listed(sel, source, listed);
                g.choose(sel, source, false, listed);
                named = &listed;
            } else {
                g.select(sel, source, false, slots);
                if (UNLIKELY(slots.empty())) gone = g.gone_self(sel, source);
            }
        }
    }

    if (!data) {  // "formatList(entities, resolvedSeparator, Entity::getDisplayName)"
        if (named)
            for (const cmd::Named& n : named->all) parts.push_back(n.shown);
        if (UNLIKELY(gone != nullptr)) parts.push_back(encoded(g.called(*gone).shown));
        for (const u32 slot : slots)
            if (!nbt::spent(&budget.work, DataBudget::kOfOne)) parts.push_back(encoded(g.display_name(g.ents_.by_slot(slot))));
        return join(parts, hole.separator.empty() ? kGrey : hole.separator, true, out);
    }

    nbt::Path path;
    cmd::Error none;
    u32 at = 0;
    if (!cmd::parse_nbt_path(hole.of, at, path, none)) return join(parts, kPlain, false, out);
    // "path.get(tag)"; "catch (CommandSyntaxException) { return Stream.empty(); }"
    const auto show = [&](const DataRead& read) {
        for (const nbt::Tag tag : read.found) {
            // (Vanilla shows all of it, and its packet is as large as that comes to.)
            const usize size = tag.bytes().size() + 1;
            if (size > budget.bytes) return;
            budget.bytes -= size;
            if (!hole.interpret) {
                parts.push_back(encoded(text::pretty_nbt(tag, hole.plain)));
                continue;
            }
            // "ComponentSerialization.CODEC.parse(..).getOrThrow()", then ComponentUtils.resolve - what is no text is left out.
            // (As it stands in a Doc of its own: a flat number has none, and is no text.)
            base::ByteBuf text;
            if (!tag.flat && text::resolve(tag, fill, text) == text::Result::kOk)
                parts.emplace_back(text.data, text.data + text.len);
        }
    };
    const auto show_target = [&](const DataTarget& target) {
        DataRead read_;
        Text why;
        if (target.kind == DataTarget::kStorage) {
            if (read(g, target, &path, Want::kTags, read_, why, &budget.work, budget.bytes)) show(read_);
            return;
        }
        // What an entity, a block saves is read once a text: a book that asks for its reader is in there itself.
        auto had = std::find_if(budget.read.begin(), budget.read.end(), [&](const DataBudget::Kept& k) {
            return k.target.kind == target.kind && k.target.slot == target.slot && k.target.pos == target.pos;
        });
        if (had == budget.read.end()) {
            if (budget.work == 0) return;
            DataBudget::Kept& kept = budget.read.emplace_back();
            kept.target = target;
            kept.there = whole(g, target, kept.all, why);
            nbt::spent(&budget.work, kept.there ? kept.all.size() / 2 : 0);
            had = budget.read.end() - 1;
        }
        if (!had->there) return;
        along(had->all.root, &path, Want::kTags, read_, &budget.work);
        show(read_);
    };
    DataTarget target;
    if (hole.source == Hole::kStorage) {
        target.kind = DataTarget::kStorage;
        proto::Identifier id;
        proto::parse_identifier(hole.where, id);
        target.storage = std::string(id.ns) + ":" + std::string(id.path);
        show_target(target);
    } else if (hole.source == Hole::kBlock) {
        // "if (level.isLoaded(pos)) { blockEntity = level.getBlockEntity(pos); if (blockEntity != null) ..."
        cmd::Coordinates where;
        u32 cursor = 0;
        if (source.dimension == g.dimension_ && cmd::parse_coordinates(hole.where, cursor, cmd::Type::kBlockPos, where, none)) {
            target.kind = DataTarget::kBlock;
            target.pos = g.block_pos_of(source, where);
            if (g.world_.find(target.pos.x >> 4, target.pos.z >> 4)) {
                // (Of a line's text. A book, a sign, what a loot table names are resolved with a block entity in hand: those only
                // look, and what nobody has asked for yet shows them nothing.)
                if (in) g.block_entity_at(target.pos);
                show_target(target);
            }
        }
    } else {
        target.kind = DataTarget::kEntity;
        for (const u32 slot : slots) target.slot = slot, show_target(target);
        if (named)
            for (const cmd::Named& n : named->all) {
                DataWhole brought;
                const u32 row = n.game == g.dimension_ ? g.ents_.by_slot(n.slot) : kNone;
                if (row != kNone && g.ents_.uuid[row] == n.uuid)
                    target.slot = n.slot, show_target(target);
                else if (!n.stacks.empty() && !nbt::spent(&budget.work, n.stacks.size() / 2) && hold(n.stacks, brought)) {
                    DataRead read_;
                    along(brought.root, &path, Want::kTags, read_, &budget.work);
                    show(read_);
                }
            }
    }
    join(parts, hole.separator.empty() ? kPlain : hole.separator, false, out);
}

}  // namespace server
