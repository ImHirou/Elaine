// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/options.hpp"

#include <yyjson.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "server/access.hpp"
#include "server/dimensions.hpp"

namespace server {

const std::string_view kOptionsFile = MC_OPTIONS_FILE;

namespace {

#define FIELD(member) [](Options& o) -> auto& { return o.member; }

constexpr OptionRow kRows[] = {
    {"dimensions.nether", FIELD(dimensions.nether)},
    {"dimensions.end", FIELD(dimensions.end)},
    {"players.statistics", FIELD(players.statistics)},
    {"players.advancements", FIELD(players.advancements)},
    {"players.recipe_book", FIELD(players.recipe_book)},
    {"players.hunger", FIELD(players.hunger)},
    {"players.join_messages", FIELD(players.join_messages)},
    {"saving.world", FIELD(saving.world)},
    {"saving.players", FIELD(saving.players)},
    {"mobs.think", FIELD(mobs.think)},
    {"mobs.awake_within", FIELD(mobs.awake_within), 0, 1024},
    {"mobs.spawn_every", FIELD(mobs.spawn_every), 1, 400},
    {"mobs.caps.monster", FIELD(mobs.caps.monster), 0, 1000},
    {"mobs.caps.creature", FIELD(mobs.caps.creature), 0, 1000},
    {"mobs.caps.ambient", FIELD(mobs.caps.ambient), 0, 1000},
    {"mobs.caps.axolotls", FIELD(mobs.caps.axolotls), 0, 1000},
    {"mobs.caps.underground_water_creature", FIELD(mobs.caps.underground_water_creature), 0, 1000},
    {"mobs.caps.water_creature", FIELD(mobs.caps.water_creature), 0, 1000},
    {"mobs.caps.water_ambient", FIELD(mobs.caps.water_ambient), 0, 1000},
    // (An age is kept as a short, which ends at 1638 seconds; and an orb is gone for its client at 300, whatever is said here:
    // ExperienceOrb.tick, "if (age >= 6000) discard()" on either side. What somebody throws or dies with is nobody's to take for
    // two seconds: less than five, and it would be gone before.)
    {"entities.item_seconds", FIELD(entities.item_seconds), 5, 1600},
    {"entities.arrow_seconds", FIELD(entities.arrow_seconds), 1, 1600},
    {"entities.orb_seconds", FIELD(entities.orb_seconds), 1, 300},
    {"entities.push", FIELD(entities.push)},
    {"world.fluids", FIELD(world.fluids)},
    {"world.vibrations", FIELD(world.vibrations)},
    {"network.compression_level", FIELD(network.compression_level), 1, 12},
    {"proxy.mode", FIELD(proxy.mode), "none|velocity|bungeecord|bungeeguard"},
    {"proxy.online_mode", FIELD(proxy.online_mode)},
    {"proxy.secret", FIELD(proxy.secret)},
    {"proxy.secret_file", FIELD(proxy.secret_file)},
    {"proxy.tokens", FIELD(proxy.tokens)},
    {"proxy.trusted", FIELD(proxy.trusted)},
    {"proxy.haproxy", FIELD(proxy.haproxy)},
};
#undef FIELD

const OptionRow* row_named(std::string_view path) {  // null: there is none
    const OptionRow* const at =
        std::find_if(std::begin(kRows), std::end(kRows), [&](const OptionRow& r) { return r.path == path; });
    return at == std::end(kRows) ? nullptr : at;
}

// What stands at `n` of a list of words with '|' between them.
std::string_view choice(std::string_view words, u32 n) {
    for (; n > 0; --n) words.remove_prefix(std::min(words.size(), words.find('|') + 1));
    return words.substr(0, words.find('|'));
}
bool place_of(std::string_view words, std::string_view word, u8& out) {
    for (u32 n = 0; n < 255; ++n) {
        const std::string_view at = choice(words, n);
        if (at.empty()) return false;
        if (at == word) return out = static_cast<u8>(n), true;
    }
    return false;
}

std::string number_text(double v) {
    char text[64];
    std::snprintf(text, sizeof text, "%.15g", v);
    return text;
}

// What a value of this option may be, for whoever wrote another.
std::string wanted(const OptionRow& row) {
    switch (row.type) {
        case OptionRow::kFlag: return "true or false";
        case OptionRow::kWhole: return "a whole number from " + number_text(row.least) + " to " + number_text(row.most);
        case OptionRow::kReal: return "a number from " + number_text(row.least) + " to " + number_text(row.most);
        case OptionRow::kText: return "a text";
        case OptionRow::kTexts: return "a list of texts";
        case OptionRow::kChoice: {
            std::string words(row.choices);
            for (usize at; (at = words.find('|')) != std::string::npos;) words.replace(at, 1, ", ");
            return "one of " + words;
        }
    }
    return {};
}

// A number into its field; false: it is none of the option's.
bool put_number(const OptionRow& row, Options& out, double v) {
    if (!(v >= row.least && v <= row.most)) return false;  // (a NaN is in no range)
    if (row.type == OptionRow::kReal) return row.real(out) = v, true;
    if (v != std::floor(v)) return false;
    row.whole(out) = static_cast<i32>(v);
    return true;
}

bool put_value(const OptionRow& row, Options& out, yyjson_val* v) {
    const auto text = [](yyjson_val* s) { return std::string(yyjson_get_str(s), yyjson_get_len(s)); };
    switch (row.type) {
        case OptionRow::kFlag:
            if (!yyjson_is_bool(v)) return false;
            row.flag(out) = yyjson_get_bool(v);
            return true;
        case OptionRow::kWhole:
        case OptionRow::kReal: return yyjson_is_num(v) && put_number(row, out, yyjson_get_num(v));
        case OptionRow::kText:
            if (!yyjson_is_str(v)) return false;
            row.text(out) = text(v);
            return true;
        case OptionRow::kChoice: return yyjson_is_str(v) && place_of(row.choices, text(v), row.choice(out));
        case OptionRow::kTexts: {
            if (!yyjson_is_arr(v)) return false;
            std::vector<std::string> all;
            usize i, n;
            yyjson_val* one;
            yyjson_arr_foreach(v, i, n, one) {
                if (!yyjson_is_str(one)) return false;
                all.push_back(text(one));
            }
            row.texts(out) = std::move(all);
            return true;
        }
    }
    return false;
}

// An object of the file, and those in it: `under` is what its keys stand behind ("proxy.").
bool read_group(yyjson_val* group, const std::string& under, Options& out, std::vector<std::string>& unknown, std::string& err) {
    usize i, n;
    yyjson_val *key, *v;
    yyjson_obj_foreach(group, i, n, key, v) {
        const std::string path = under + std::string(yyjson_get_str(key), yyjson_get_len(key));
        if (const OptionRow* row = row_named(path)) {
            if (put_value(*row, out, v)) continue;
            err = path + " is to be " + wanted(*row);
            return false;
        }
        const bool is_group =
            std::any_of(std::begin(kRows), std::end(kRows), [&](const OptionRow& r) { return r.path.starts_with(path + "."); });
        if (!is_group) {
            unknown.push_back(path);
        } else if (!yyjson_is_obj(v)) {
            err = path + " is to be an object: it has options of its own";
            return false;
        } else if (!read_group(v, path + ".", out, unknown, err)) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::span<const OptionRow> option_rows() { return kRows; }

DimensionSet dimensions_of(const Options& options, u32 without) {
    u32 bits = DimensionSet().bits() & ~without;  // (a data pack's among them: whoever wants none takes the pack away)
    if (!options.dimensions.nether) bits &= ~(1u << kNetherDimension);
    if (!options.dimensions.end) bits &= ~(1u << kEndDimension);
    return DimensionSet(bits);
}

bool read_options(std::string_view json, Options& out, std::vector<std::string>& unknown, std::string& err) {
    std::string text = file_text(json);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return true;  // (a file of nothing changes nothing)
    yyjson_read_err why{};
    yyjson_doc* doc =
        yyjson_read_opts(text.data(), text.size(), YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, nullptr, &why);
    if (!doc) {
        const usize line = static_cast<usize>(
            std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(std::min(why.pos, text.size())), '\n'));
        err = std::string(why.msg ? why.msg : "it cannot be read") + " (line " + std::to_string(line + 1) + ")";
        return false;
    }
    yyjson_val* const root = yyjson_doc_get_root(doc);
    const bool ok = yyjson_is_obj(root) && read_group(root, "", out, unknown, err);
    if (!yyjson_is_obj(root)) err = "it is no object";
    yyjson_doc_free(doc);
    return ok;
}

bool set_option(Options& out, std::string_view path, std::string_view value, std::string& err) {
    const OptionRow* const row = row_named(path);
    if (!row) {
        err = "there is no option " + std::string(path);
        return false;
    }
    bool ok = false;
    switch (row->type) {
        case OptionRow::kFlag:
            ok = value == "true" || value == "false";
            if (ok) row->flag(out) = value == "true";
            break;
        case OptionRow::kWhole:
        case OptionRow::kReal: {
            double v = 0;
            const auto [p, ec] = std::from_chars(value.data(), value.data() + value.size(), v);
            ok = ec == std::errc() && p == value.data() + value.size() && put_number(*row, out, v);
            break;
        }
        case OptionRow::kText: ok = true, row->text(out) = value; break;
        case OptionRow::kChoice: ok = place_of(row->choices, value, row->choice(out)); break;
        case OptionRow::kTexts:
            ok = true;
            row->texts(out).clear();
            for (std::string_view rest = value; !rest.empty();) {
                const std::string_view one = rest.substr(0, rest.find(','));
                rest.remove_prefix(std::min(rest.size(), one.size() + 1));
                if (!one.empty()) row->texts(out).emplace_back(one);
            }
            break;
    }
    if (!ok) err = std::string(path) + " is to be " + wanted(*row) + ", and not '" + std::string(value) + "'";
    return ok;
}

std::string options_json(const Options& o) {
    Options& from = const_cast<Options&>(o);  // (a row says where a field is, not what is done with it)
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* const root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    const auto text = [&](std::string_view s) { return yyjson_mut_strncpy(doc, s.data(), s.size()); };
    for (const OptionRow& row : kRows) {
        // The object it stands in: made where it is the first of its group.
        yyjson_mut_val* in = root;
        std::string_view name = row.path;
        for (usize dot; (dot = name.find('.')) != std::string_view::npos; name.remove_prefix(dot + 1)) {
            const std::string_view group = name.substr(0, dot);
            yyjson_mut_val* at = yyjson_mut_obj_getn(in, group.data(), group.size());
            if (!at) yyjson_mut_obj_add(in, text(group), at = yyjson_mut_obj(doc));
            in = at;
        }
        yyjson_mut_val* v = nullptr;
        switch (row.type) {
            case OptionRow::kFlag: v = yyjson_mut_bool(doc, row.flag(from)); break;
            case OptionRow::kWhole: v = yyjson_mut_sint(doc, row.whole(from)); break;
            case OptionRow::kReal: v = yyjson_mut_real(doc, row.real(from)); break;
            case OptionRow::kText: v = text(row.text(from)); break;
            case OptionRow::kChoice: v = text(choice(row.choices, row.choice(from))); break;
            case OptionRow::kTexts:
                v = yyjson_mut_arr(doc);
                for (const std::string& one : row.texts(from)) yyjson_mut_arr_append(v, text(one));
                break;
        }
        yyjson_mut_obj_add(in, text(name), v);
    }
    usize n = 0;
    char* const json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &n);
    std::string out(json ? json : "", n);
    std::free(json);
    yyjson_mut_doc_free(doc);
    return out + "\n";
}

bool load_options(const std::string& path, Options& out, std::string& err) {
    std::string json, why;
    std::vector<std::string> unknown;
    switch (read_file(path, json, why)) {
        case ReadFile::kThere:
            if (read_options(json, out, unknown, why)) break;
            [[fallthrough]];
        case ReadFile::kBad: err = path + ": " + why; return false;
        case ReadFile::kMissing: {
            // (A directory that is not there, or not this server's to write in: it goes by what it is built with.)
            // It is its owner's alone to read: somebody may write a secret into it (proxy.secret).
            const base::File f = base::open_file(path.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenPrivate);
            if (f == base::kNoFile) return true;
            json = options_json(out);
            const bool whole = base::pwrite_all(f, reinterpret_cast<const u8*>(json.data()), json.size(), 0);
            base::close_file(f);
            if (!whole) base::remove_file(path.c_str());
            return true;
        }
    }
    for (const std::string& name : unknown) LOG_WARN("%s: there is no option %s", path.c_str(), name.c_str());
    return true;
}

}  // namespace server
