// SPDX-License-Identifier: GPL-3.0-or-later
// Component patches: the part of an item stack that is not its item and its count.
//
// In vanilla a stack carries a DataComponentPatch - "these components are set to these values,
// those are removed" - on top of its item's default components. Here every distinct patch is
// stored once, as the bytes DataComponentPatch.STREAM_CODEC writes for it, and a stack holds a
// 32-bit id (item::ItemStack). What that buys:
//   * a stack is 8 bytes whatever it carries, and almost every stack carries nothing (id 0);
//   * "same item, same components" - the test behind every merge - is one integer compare;
//   * sending a stack to a client copies bytes that are already in wire form.
//
// A patch comes from a client (set_creative_mode_slot), from a tag (item/codec.hpp: a command's
// `stone[...]`, a saved stack) or from the server itself (PatchBuilder), and what a client sends
// is shown to other clients: as equipment, as a dropped item. A value another client's decoder
// throws on would disconnect everyone in sight of whoever holds it. So nothing is stored that
// has not been read by a decoder of its own, written from the component's vanilla codecs
// (StreamCodec for the layout, Codec for the value ranges) - and what is stored is that
// decoder's re-encoding, never the client's bytes. Components without such a decoder make the
// whole stack kUnsupported: the server refuses it rather than hold a stack it cannot vouch for
// (the same rule as for blocks it cannot simulate). The list is in components.cpp.
//
// A patch says only what differs from its item: what makes a stack out of one (read_untrusted,
// stack_from_nbt) drops an entry that sets a component to the item's own value, as
// PatchedDataComponentMap does (item::sanitized).
//
// Where this differs from vanilla, knowingly:
//   * patches are capped at kMaxPatchBytes (1 MiB); vanilla's only limit is the packet size.
//
// One store a thread that holds stacks - a game's thread, a test's - and nothing shared: ids are
// reference-counted without atomics, and an id means something only in the store it came from.
// The thread owns its store and installs it (ThreadPatches); patches() is that thread's.
#pragma once

#include <algorithm>
#include <span>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace world::older {
class Numbers;  // world/older.hpp
}

namespace item {

namespace component = proto::gen::component;

using PatchId = u32;  // 0 = no patch

// Largest patch a stack may carry, in wire bytes: enough for a book of a hundred full pages or
// a shulker box of such books, and half of what one frame can hold - so that any one stack can
// be sent. Everything the creative inventory offers is under 100 bytes.
inline constexpr u32 kMaxPatchBytes = 1u << 20;
// A stack whose patch is longer than this is heavy: it is copied to everyone who sees its
// holder, kept in a player's file, sent with every menu that shows it - and what one client can
// make others pay is bounded where it is paid (docs/architecture.md, "A heavy stack"): how fast
// a client may send such stacks, how much of them one player may bring into being, how many
// bytes of them a tick may copy to those who look.
inline constexpr u32 kHeavyPatchBytes = 4096;

enum class Verdict : u8 {
    kOk,
    kUnsupported,  // may be fine for vanilla, but carries something this server does not check yet
    kMalformed,    // vanilla's decoder throws on these bytes: the sender gets disconnected
};

class Patches {
  public:
    // One component of a patch.
    struct Entry {
        u16 type;
        bool removed;  // "!type": the item's default is taken away; no value
        u32 off, len;  // the value, inside the patch's wire bytes
        u32 hash = 0;  // what HashOps makes of the value (item/codec.hpp: value_hash), once it was asked for
        bool hashed = false;
    };
    enum class State : u8 { kInherit, kSet, kRemoved };
    struct Found {
        State state = State::kInherit;
        std::span<const u8> value;  // kSet: as the component's StreamCodec writes it
    };

    Patches();
    ~Patches();
    Patches(const Patches&) = delete;
    Patches& operator=(const Patches&) = delete;

    // DataComponentPatch.DELIMITED_STREAM_CODEC - a patch as a client sends it, every value
    // length-prefixed - from `r`. kOk: `out` is the patch (0 for an empty one) and the caller
    // owns one reference. Otherwise `out` is 0; after kUnsupported the reader stands behind the
    // patch, as it does after kOk.
    Verdict read_untrusted(proto::Reader& r, PatchId& out);
    // ...as it stands in a file of ours, whose numbers are the world's, and those of the version that wrote it (item::read_kept).
    Verdict read_kept(proto::Reader& r, PatchId& out, const world::older::Numbers* old);

    ALWAYS_INLINE void retain(PatchId id) { ++slots_[id]->refs; }
    ALWAYS_INLINE void release(PatchId id) {
        if (UNLIKELY(--slots_[id]->refs == 0)) drop(id);
    }

    // The patch as DataComponentPatch.STREAM_CODEC writes it: counts, added entries, removed types.
    std::span<const u8> wire(PatchId id) const { return {slots_[id]->wire(), slots_[id]->wire_len}; }
    std::span<const Entry> entries(PatchId id) const { return {slots_[id]->index(), slots_[id]->entries}; }
    Found find(PatchId id, u32 type) const {
        const Patch& p = *slots_[id];
        return LIKELY(!(p.says[type >> 6] >> (type & 63) & 1)) ? Found{} : find_said(p, type);
    }

    // Where value_hash keeps its answer: a patch never changes, and a click asks again and again.
    void keep_hash(PatchId id, u32 entry, u32 hash) {
        Entry& e = slots_[id]->index()[entry];
        e.hash = hash;
        e.hashed = true;
    }

    // True the first time a patch is asked about, false from then on, for as long as it lives. What there is to read of a
    // patch once is read once: it never changes, and its number may be another's when it is gone. (There is one who asks:
    // Game::bring_marks, for the marks a stack brings to the map it names.)
    bool first_look(PatchId id) {
        if (slots_[id]->looked_at) return false;
        return slots_[id]->looked_at = true;
    }

    // Where whoever works something out of the patch's TOOL has put that (item/tool.cpp): 0 until then. A hint - what it leads to
    // says itself whether it is still that.
    u64& flat_tool(PatchId id) { return slots_[id]->flat_tool; }
    // Of any bytes, by this store's key: whoever sends them cannot know what comes of them, and cannot have two meet.
    u32 hash_of(std::span<const u8> wire) const;

    u32 live() const { return live_; }  // distinct patches held by at least one stack
    // ...and how many of them have a lodestone_tracker: while there is none, nobody's stacks are looked through for a compass
    // that points at one (Game::tick_compass).
    u32 trackers() const { return trackers_; }

    // The components of the recipes' results (item/recipes.cpp), each interned in this store the first time a result with it is
    // made here - 0 until then -, and held for as long as the thread goes by those recipes: an id is this store's alone.
    // Released before ~Patches asks that nothing be held.
    std::vector<PatchId>& recipe_results() { return recipe_results_; }

    // What a patch is put together from: per component type nothing, a value, or its removal.
    struct Slot {
        u8 state = 0;          // 0 absent, 1 set, 2 removed
        u32 off = 0, len = 0;  // the value, in the bytes handed along
    };
    // The patch of these slots (0 for an empty one); the caller owns one reference.
    // kUnsupported: it is larger than a patch may be.
    Verdict assemble(const Slot* slots, std::span<const u8> values, PatchId& out);

  private:
    Verdict read(proto::Reader& r, PatchId& out, bool of_file, const world::older::Numbers* old);
    struct Patch {  // followed by Entry[entries] (sorted by type), then u8[wire_len]
        u32 refs;
        u32 hash;
        u32 wire_len;
        u32 entries;
        bool looked_at = false;  // first_look
        bool tracks = false;     // has a lodestone_tracker (trackers)
        u64 says[2] = {};        // a bit for each type there is an entry of: what a worn sword is asked for is seldom one
        u64 flat_tool = 0;       // Patches::flat_tool
        const Entry* index() const { return reinterpret_cast<const Entry*>(this + 1); }
        Entry* index() { return reinterpret_cast<Entry*>(this + 1); }
        const u8* wire() const { return reinterpret_cast<const u8*>(index() + entries); }
        u8* wire() { return reinterpret_cast<u8*>(index() + entries); }
    };

    static_assert(component::kCount <= 128);  // Patch::says
    static Found find_said(const Patch& p, u32 type);
    PatchId intern(std::span<const Entry> index, std::span<const u8> wire);
    void drop(PatchId id);
    void rehash(u32 buckets);

    std::vector<Patch*> slots_;   // id -> patch; [0] is never used
    std::vector<PatchId> free_;   // ids to hand out again
    std::vector<PatchId> table_;  // open addressing by Patch::hash, 0 = empty; a power of two, at most half full
    u64 key_[2];                  // what hash_of goes by: drawn with the store, told to nobody
    u32 live_ = 0;
    u32 trackers_ = 0;
    base::ByteBuf values_;  // read_untrusted: the re-encoded values of the patch being read
    base::ByteBuf wire_;    // ...and the patch being assembled from them
    std::vector<PatchId> recipe_results_;
};

// The store of the thread that runs: the one it installed. A thread with none (a reactor, a
// worker) holds no stack with a patch, and asks for no store.
extern constinit thread_local Patches* t_patches;  // (constinit: reached without a TLS init wrapper)
ALWAYS_INLINE Patches& patches() {
    DCHECK(t_patches);
    return *t_patches;
}

// Installs `store` as this thread's for as long as it lives. The thread that owns a store makes
// it before any stack and lets it go after the last: whatever holds a stack with a patch on this
// thread is destroyed before this is.
class ThreadPatches {
  public:
    explicit ThreadPatches(Patches& store) {
        DCHECK(!t_patches);
        t_patches = &store;
    }
    ~ThreadPatches() { t_patches = nullptr; }
    ThreadPatches(const ThreadPatches&) = delete;
    ThreadPatches& operator=(const ThreadPatches&) = delete;
};

// How much of a value has been read before. A text, and a tag that a codec made (a lock's, a map's marks), come out of a
// second reading as they went into it; and where such a value holds values of its own - a lock in a lock, an item that a line
// of text shows - to read each twice is to read the innermost two to the power of how deep it lies.
enum class Known : u8 {
    kNothing,  // a client's bytes, a file's
    kTexts,    // a value put together by its codec (value_from_nbt): its texts and tags are as their codecs wrote them
    kAll,      // read already - as a value inside this one, or in the store: what is asked is where it ends
};
// One value of component `type` as a client sent it (the bytes its StreamCodec reads), read
// and appended as vanilla would write the value it decoded - the decoders of components.cpp, the
// one place that knows what a value may be. kUnsupported: a component, or a value, that is not read.
Verdict check_value(u32 type, std::span<const u8> value, base::ByteBuf& out, Known known = Known::kNothing);
// ...and one that has been read before (Known::kAll), where it lies in another's bytes: `in` is behind it then. It has no
// length: a value in a value is as long as reading it takes.
Verdict skip_value(u32 type, proto::Reader& in);

// ...and one of a store's as a file of ours has it: with the numbers that the world has given to what packs brought
// (proto/registries.hpp: to_file).
void value_to_file(u32 type, std::span<const u8> value, base::ByteBuf& out);
// ...and back, as read_kept reads each of a stack's: what is gone, or wrong, takes nothing else with it (codec.hpp:
// value_from_nbt, `partial`). kMalformed: nothing is left of it. `old`: an older version wrote the file.
Verdict value_from_file(u32 type, std::span<const u8> value, base::ByteBuf& out, const world::older::Numbers* old);

// A stack in a stack in a stack: a shulker box in a bundle is two. Vanilla recurses for as long as the packet
// lasts; a patch that lies in more than this many others is not read. (Bundles alone make it sixteen, each of which weighs
// a sixteenth more than what it holds; what lies in the last may have a patch, and all of them in a shulker box.) They are
// counted in one place for both forms of a component (the wire's in components.cpp, the tag's in codec.cpp), each of which reads
// values by way of the other: what a client may send can be read again from the file it was saved in.
inline constexpr u32 kMaxPatchDepth = 18;
inline constinit thread_local u32 patch_depth = 0;  // patches around the one that is being read
struct InPatch {
    InPatch() { ++patch_depth; }
    ~InPatch() { --patch_depth; }
    InPatch(const InPatch&) = delete;
    InPatch& operator=(const InPatch&) = delete;
};

// Stacks that lie in stacks, however deep, as they are read: what reading a component costs goes by how many there are as much as
// by its bytes - a stone in a bundle is four of those, and takes as long as a hundred that are copied. Whoever has a packet's
// click read them counts them (Menu::works), and may say how many it will have read (StacksAtMost): beyond that a component is
// not read.
inline constexpr u64 kStackReadBytes = 128;
inline constinit thread_local u64 stacks_read = 0, stacks_most = ~0ull;
inline bool another_stack() { return ++stacks_read <= stacks_most; }
struct StacksAtMost {
    explicit StacksAtMost(u32 n) : was(stacks_most) { stacks_most = std::min(was, stacks_read + n); }
    ~StacksAtMost() { stacks_most = was; }
    StacksAtMost(const StacksAtMost&) = delete;
    StacksAtMost& operator=(const StacksAtMost&) = delete;
    static bool spent() { return stacks_read > stacks_most; }
    u64 was;
};

// Registry.get(TagKey): does the registry ("minecraft:item") have this tag ("minecraft:logs")?
// The tags are those every client is told (update_tags).
bool registry_has_tag(std::string_view registry, std::string_view tag);
// Holder.is(TagKey), by names: is the entry `id` of the registry in this tag of it? (No: there is no such tag, or no such entry.)
bool tag_holds(std::string_view registry, std::string_view tag, u32 id);

// ConsumeEffect.Type, by its id in minecraft:consume_effect_type.
namespace consume_effect {
inline constexpr u32 kApplyEffects = 0;
inline constexpr u32 kRemoveEffects = 1;
inline constexpr u32 kClearAllEffects = 2;
inline constexpr u32 kTeleportRandomly = 3;
inline constexpr u32 kPlaySound = 4;
}  // namespace consume_effect
// USE_COOLDOWN: a group's name has no more letters than this, or it is no component here. It is sent with every use of such a
// stack, however often there is one in a tick. (Vanilla's may have 32767; an item's is some twenty.)
inline constexpr u32 kMostGroupLetters = 256;
// CONSUMABLE, DEATH_PROTECTION: so many effects are read of a list, and so many bytes of them - more are no component here. The
// first kMostConsumeEffects of them do something (item/food.hpp); all are gone through with every bite, and written as a tag for
// its hash with the first click - one that is a single byte here is forty there.
inline constexpr u32 kMostListedEffects = 1024, kMostEffectBytes = 64u << 10;
// BLOCKS_ATTACKS: so many bytes of damage reductions are read, more are no component here. Every hit on whoever holds it up goes
// through all of them.
inline constexpr u32 kMostReductionBytes = 8u << 10;
// SwingAnimationType by its id.
inline constexpr std::string_view kSwings[] = {"none", "whack", "stab"};
// CAN_BREAK, CAN_PLACE_ON: so many bytes of block predicates are read, more are no component here. An adventurer who holds one
// has them asked with every block he begins to break and every click.
inline constexpr u32 kMostPredicateBytes = 16u << 10;
// The most bytes that the rules of a tool may take in a stack that is kept: they are gone through once before somebody digs with
// it (item/tool.cpp), and compared for each block that wears it. Twenty rules that name every block one by one are within it.
inline constexpr u32 kMostToolBytes = 64u << 10;
// ItemUseAnimation, by its id: how a client holds what it uses.
inline constexpr u32 kUseAnimations = 12;
inline constexpr u32 kAnimationEat = 1, kAnimationDrink = 2;

// A stack inside a component (ItemStackTemplate), where it lies in the component's value.
struct Contained {
    u32 slot;  // its place in the list (a container's slot)
    u32 item, count;
    std::span<const u8> patch;  // DataComponentPatch.STREAM_CODEC: values without lengths
};
// The stacks a `container`, `bundle_contents` or `charged_projectiles` value holds; a
// container's empty slots are passed over. Of `pot_decorations` the sherds: slot 0 back, 1 left, 2 right, 3 front; of
// `sulfur_cube_content` the one.
// (`most`: the first so many of them, and the rest is not read.)
void contained(u32 type, std::span<const u8> value, std::vector<Contained>& out, u32 most = ~0u);
// One component of such a patch.
Patches::Found find_nested(std::span<const u8> patch, u32 type);
// Such a patch as a stack's own: kOk, and `out` is it (0 for an empty one), the caller's reference.
Verdict nested_patch(std::span<const u8> patch, PatchId& out);

// A patch the server makes: another patch with components set, removed, or put back to the
// item's own. The values are in the form check_value() writes. A thread with a store, a cold path.
class PatchBuilder {
  public:
    explicit PatchBuilder(PatchId base = 0);
    void set(u32 type, std::span<const u8> value);
    void remove(u32 type);  // "!type": the item's default is taken away
    void erase(u32 type);   // neither: the item's default stands
    bool empty() const;
    Verdict build(PatchId& out);  // as Patches::assemble

  private:
    Patches::Slot slots_[component::kCount];
    base::ByteBuf values_;
};

}  // namespace item
