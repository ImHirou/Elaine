// SPDX-License-Identifier: GPL-3.0-or-later
// What the reader of a kind is given, and how it says what is wrong (docs/conventions/data-packs.md, "A kind of its own").
//
// A reader is one function, in a file of its own under server/packs/read/, and stands in the row of its kind (kinds.cpp). It goes
// through a folder of the packs and hands back what the server is to have of it: a part of the Library, or rows in the place of
// the program's (base::LiveRows). It asks first whether it is wanted at all: of a kind that no pack touches the generated tables
// hold, and it does nothing.
//
//     void read_recipes(const Reading& r, Library& out) {
//         if (!r.wants("recipe")) return;
//         auto made = std::make_shared<item::Recipes>();
//         r.each("recipe", [&](const Element& e, std::string& why) { return made->add(e.id, e.tag, why); });
//         out.recipes = std::move(made);
//     }
//
// **It writes what it makes and nothing else**, finds what another registry has by `numbers` and `tags()`, never by asking
// another reader, and works out what follows from its rows here, not when somebody first asks. Where it loops as long as a file
// likes it asks files.may() (server/packs/allowance.hpp).
#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/live.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "proto/tags.hpp"
#include "server/packs/json.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/resources.hpp"

namespace server {

namespace cmd {
class Registry;
}

namespace packs {

struct Library;
class Told;  // server/packs/told.hpp

// What a function's lines are held against.
struct Compilation {
    u8 level = 2;  // what they may do: function-permission-level
    // The server's commands, into a registry of this reading's own (Game::fill_commands). Null: no line is looked at (a test).
    void (*commands)(cmd::Registry&) = nullptr;
};

// What the readers find wrong. Each is said in the log as it is found - the pack, the file, why -, and what follows is the
// moment's:
//   a `/reload`      one is enough: what there was is kept (MinecraftServer.reloadResources).
//   the start        what is wrong is left out and all the rest is there - but for what a world is made of (refuses, kinds.hpp):
//                    then the server does not start.
class Problems {
  public:
    explicit Problems(const Resources& files) : files_(files) {}

    // What stands in `file`, which was to be `id` of the registry whose files lie in `folder`, is none.
    void wrong(std::string_view folder, const Resources::Resource& file, std::string_view id, std::string_view why);
    // ...what is no one file's, and is as bad: two that name one another, a set of rows that does not fit.
    void wrong(std::string_view folder, std::string_view what);

    struct Wrong {
        std::string folder, space, path, id, what;  // (`path` from the namespace's folder on; "": of no one file)
    };
    const std::vector<Wrong>& all() const { return all_; }
    bool none() const { return all_.empty(); }

  private:
    const Resources& files_;
    std::vector<Wrong> all_;
};

// A file of a registry as a reader is handed it: there until it has been read.
struct Element {
    std::string_view id;              // "x:foo/bar"
    nbt::Tag tag;                     // what its JSON stands for (JsonOps over NbtOps: json.hpp): what reads a tag reads this
    yyjson_val* json;                 // ...and the JSON itself, for whom a whole number and a boolean are two things
    const Resources::Resource& file;  // the one that counts, of all of that name
    bool own;                         // it is the jar's
    // Where what a client is told of it is written, a tag in the network form: by the Record that reads it, field by field, or by
    // whoever reads it otherwise (says). Null: nobody is told of it.
    base::ByteBuf* said = nullptr;

    // It is told as this: the type and the payload of the tag that its codec writes for what was read.
    void says(std::span<const u8> as) const {
        if (said) said->clear(), said->append(as.data(), as.size());
    }
};

struct Reading {
    const Resources& files;  // the jar's and the packs', laid over one another
    const Numbers&
        numbers;  // of every registry, those of this run: taken from the names of the files before the first reader runs
    Problems& problems;
    const Compilation& lines;
    const Library* last = nullptr;              // what a reload comes after: a part that says what it said is handed on as it is
    const proto::Tags* changed_tags = nullptr;  // null: they are the jar's (read_tags). While this is read they are the
                                                // thread's as well: whoever is asked by a name here goes by them (read_kinds)
    bool whole = false;    // read what the jar has though no pack touches it: the oracle (tests/unit/packs/oracle.hpp)
    Told* told = nullptr;  // where what a client is to be told of what is read goes: of that no reader has to know

    // **Whether a kind is to be read**: a pack has a file of it, or has taken one of the jar's away, or one of the tags that the
    // jar's files of it name - or that such a one is made of - holds something else than the jar's. Else the generated tables are
    // what there is.
    bool wants(std::string_view folder) const { return whole || files.touched(folder) || !changed_tags_of(folder).empty(); }
    // Those tags, by their names ("minecraft:planks"), whichever registry they are of.
    std::vector<std::string_view> changed_tags_of(std::string_view folder) const;
    const proto::Tags& tags() const { return changed_tags ? *changed_tags : proto::Tags::of_the_jar(); }  // of every registry

    // **The rows a reader begins with**, by the numbers of the registry that has this folder: of the jar's entries the program's
    // own, for constants name them and a filter may have taken one - whose row stays -, and behind them for each that packs add
    // `none`, what one is that does nothing: so is one whose file is wrong, which has its number all the same.
    template <class T>
    std::vector<T> rows(std::string_view folder, std::span<const T> of_the_jar, const T& none = {}) const {
        std::vector<T> out(of_the_jar.begin(), of_the_jar.end());
        out.resize(numbers.of(folder).count(), none);
        return out;
    }

    // fn(element, why) for each entry of a registry, in vanilla's order. What it says is false is a problem, `why` it: it is
    // entered (Problems::wrong), and the next one comes. So is a file that cannot be had, is no JSON, or lies too deep.
    template <class F>
    void each(std::string_view folder, F&& fn) const {
        Buffers buffers;
        const bool is_told = tells(folder);
        files.each(folder, ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
            const Resources::Resource& top = stack.back();
            std::string why;
            if (read(top, buffers, why)) {
                buffers.said.clear();
                const bool own = files.own(top), tells_it = is_told && !own;
                const Element element{id, buffers.doc.root(), buffers.json.root(), top, own, tells_it ? &buffers.said : nullptr};
                if (fn(element, why) && (!tells_it || tell(folder, id, buffers, why))) return;
            }
            if (!files.may().over()) problems.wrong(folder, top, id, why);  // (that is said once, of the pack)
        });
    }

    // RegistryValidator.nonEmpty(): of a registry that something is always one of - what a cow is, a picture - there has to be
    // one. (A filter may have taken all the jar's away, and no pack have brought another.)
    void not_empty(std::string_view folder) const;

    // What one file says, for as long as `buffers` are not used again. False, with `why`.
    struct Buffers {
        std::string bytes;
        Json json;
        base::ByteBuf tag;
        nbt::Doc doc;
        base::ByteBuf said;  // Element::said
    };
    bool read(const Resources::Resource& file, Buffers& buffers, std::string& why) const;

  private:
    bool tells(std::string_view folder) const;
    // False, with `why`: no client can be told of it, and so it is none.
    bool tell(std::string_view folder, std::string_view id, const Buffers& buffers, std::string& why) const;
};

// Whether a client makes the same of the numbers in what is told as it stands in a file. (What is a whole number to a codec the
// server takes out of JSON by its low 32 bits, and a client out of a float or a double as the nearest there is:
// BigDecimal.intValue, Double.intValue. Of whole numbers below 2^63 the tag has integers, and both take the same bits.) False,
// with `why`.
bool same_to_a_client(nbt::Tag tag, std::string& why);

}  // namespace packs
}  // namespace server
