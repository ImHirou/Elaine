// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/profile.hpp"

#include <libdeflate.h>
#include <yyjson.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "world/region.hpp"

namespace server::profile {

namespace {

constexpr std::string_view kNames[] = {"mail",           "packets",   "other dimensions' commands",
                                       "new chunks",     "functions", "time and weather",
                                       "block ticks",    "spawning",  "random ticks",
                                       "block changes",  "saving",    "entity tracker",
                                       "block events",   "entities",  "players",
                                       "block entities", "commands",  "housekeeping",
                                       "chunks sent",    "flush"};
static_assert(std::size(kNames) == kPhases);

// (Whose name is anybody's to give - a dimension's, a thread's - is an argument, and no format.)
__attribute__((format(gnu_printf, 2, 3))) void put(std::string& out, const char* format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (n > 0) out.append(line, std::min<usize>(static_cast<usize>(n), sizeof line - 1));
}
double ms(double ns) { return ns / 1e6; }
double ms(u64 ns) { return static_cast<double>(ns) / 1e6; }
double share(double part, double whole) { return whole > 0 ? part * 100.0 / whole : 0; }
double a_second(double n, u64 ns) { return ns != 0 ? n * 1e9 / static_cast<double>(ns) : 0; }

template <class F>
Spread spread(const std::vector<Loop>& loops, std::vector<u64>& scratch, F&& of) {
    scratch.clear();
    for (const Loop& l : loops) scratch.push_back(of(l));
    return spread_of(scratch);
}

// The five loops that took longest, the longest first.
std::vector<const Loop*> slowest(const Dimension& d) {
    std::vector<const Loop*> of;
    of.reserve(d.loops.size());
    for (const Loop& l : d.loops) of.push_back(&l);
    const usize n = std::min<usize>(5, of.size());
    std::partial_sort(of.begin(), of.begin() + static_cast<std::ptrdiff_t>(n), of.end(),
                      [](const Loop* a, const Loop* b) { return a->took != b->took ? a->took > b->took : a->at < b->at; });
    of.resize(n);
    return of;
}
// The phases of one, the longest first: those that were a twentieth of it.
std::vector<u32> longest(const Loop& l) {
    std::vector<u32> of;
    for (u32 p = 0; p < kPhases; ++p)
        if (l.phase[p] != 0 && l.phase[p] * 20 >= l.took) of.push_back(p);
    std::stable_sort(of.begin(), of.end(), [&](u32 a, u32 b) { return l.phase[a] > l.phase[b]; });
    return of;
}

constexpr usize kNumber = std::string_view(" (9999)").size();

constexpr std::string_view kMeasures =
    "Each dimension has a loop and a thread of its own. Times are by the clock, between the borders of a loop's phases.";

}  // namespace

std::string_view name_of(Phase p) { return kNames[static_cast<u32>(p)]; }

std::vector<Thread> between(std::span<const base::ThreadTime> before, std::span<const base::ThreadTime> after) {
    std::vector<Thread> out;
    for (const base::ThreadTime& t : after) {
        const auto was = std::find_if(before.begin(), before.end(), [&](const base::ThreadTime& b) { return b.id == t.id; });
        const u64 ran = was != before.end() ? was->ran_ns : 0, wanted = was != before.end() ? was->wanted_ns : 0;
        out.push_back({t.name, t.ran_ns > ran ? t.ran_ns - ran : 0, t.wanted_ns > wanted ? t.wanted_ns - wanted : 0});
    }
    std::stable_sort(out.begin(), out.end(), [](const Thread& a, const Thread& b) { return a.ran > b.ran; });
    return out;
}

Spread spread_of(std::vector<u64>& values) {
    Spread s;
    if (values.empty()) return s;
    std::sort(values.begin(), values.end());
    for (const u64 v : values) s.mean += static_cast<double>(v);
    s.mean /= static_cast<double>(values.size());
    s.usual = values[static_cast<usize>(static_cast<double>(values.size()) * 0.95)];
    s.worst = values.back();
    return s;
}

// ---------------------------------------------------------------------------- the report, to be read

// (The head and its first three lines are FilledProfileResults.getProfilerResults's; what follows is of this server.)
std::string text_of(const Report& r) {
    std::string out;
    out += "---- Minecraft Profiler Results ----\n// ";
    out += kMeasures;
    out += "\n// This server is no Java program: nothing here is of a heap, a collector or a method.\n\n";
    out += "Version: " + r.version + "\n";
    put(out, "Time span: %llu ms\nTick span: %u ticks\n", static_cast<unsigned long long>(r.ns / 1'000'000), r.ticks);
    const double paced =
        r.dimensions.empty() || r.dimensions[0].ns_per_tick == 0 ? 20 : 1e9 / static_cast<double>(r.dimensions[0].ns_per_tick);
    put(out, "// This is approximately %.2f ticks per second. It should be %.6g ticks per second\n\n", a_second(r.ticks, r.ns),
        paced);
    for (const Report::Stood& s : r.stood)
        put(out, "%s: at one loop for %s%.3f s when this was written, and so in no table below\n\n", s.name.c_str(),
            s.since_before ? "at least " : "", static_cast<double>(s.ns) / 1e9);

    std::vector<u64> scratch;
    for (const Dimension& d : r.dimensions) {
        const Spread took = spread(d.loops, scratch, [](const Loop& l) { return l.took; });
        const Spread waited = spread(d.loops, scratch, [](const Loop& l) { return l.waited; });
        const u64 loops = d.loops.size() + d.loops_over;
        out += "== " + d.name + "\n";
        put(out, "%llu loops, %.2f a second; one has %.2f ms at the pace that is set\n", static_cast<unsigned long long>(loops),
            a_second(static_cast<double>(loops), r.ns), ms(d.ns_per_tick));
        if (d.loops_over)
            put(out, "(the last %llu of them are counted here and nowhere below)\n",
                static_cast<unsigned long long>(d.loops_over));
        if (d.under_way > d.ns_per_tick)
            put(out, "It was at a loop as this began, which took %.3f ms in all and is in none of what follows\n",
                ms(d.under_way));
        put(out, "\n%-28s %10s %10s %10s %8s\n", "", "mean ms", "95 % ms", "worst ms", "% of it");
        const auto row = [&](std::string_view name, const Spread& s) {
            put(out, "%-28.*s %10.3f %10.3f %10.3f %8.1f\n", static_cast<int>(name.size()), name.data(), ms(s.mean), ms(s.usual),
                ms(s.worst), share(s.mean, took.mean));
        };
        row("a loop", took);
        u64 worst_of_all = 0;
        for (u32 p = 0; p < kPhases; ++p) {
            const Spread s = spread(d.loops, scratch, [p](const Loop& l) { return l.phase[p]; });
            worst_of_all = std::max(worst_of_all, s.worst);
            row("  " + std::string(kNames[p]), s);
        }
        put(out, "%-28s %10.3f %10.3f %10.3f\n", "waits for the next", ms(waited.mean), ms(waited.usual), ms(waited.worst));

        put(out, "\n%-28s %10s %10s %10s\n", "", "mean", "95 %", "most");
        const auto counted = [&](const char* name, const Spread& s) {
            put(out, "%-28s %10.1f %10llu %10llu\n", name, s.mean, static_cast<unsigned long long>(s.usual),
                static_cast<unsigned long long>(s.worst));
        };
        counted("players", spread(d.loops, scratch, [](const Loop& l) { return u64{l.players}; }));
        counted("entities, players too", spread(d.loops, scratch, [](const Loop& l) { return u64{l.entities}; }));
        counted("chunks", spread(d.loops, scratch, [](const Loop& l) { return u64{l.chunks}; }));
        counted("bytes sent", spread(d.loops, scratch, [](const Loop& l) { return l.sent; }));
        counted("tasks out with workers", spread(d.loops, scratch, [](const Loop& l) { return u64{l.out}; }));

        out += "\nThe slowest:\n";
        for (const Loop* l : slowest(d)) {
            put(out, "  %.3f ms, %.3f s in:", ms(l->took), static_cast<double>(l->at) / 1e9);
            const std::vector<u32> phases = longest(*l);
            for (usize i = 0; i < phases.size(); ++i)
                put(out, "%s %.*s %.3f", i ? "," : "", static_cast<int>(kNames[phases[i]].size()), kNames[phases[i]].data(),
                    ms(l->phase[phases[i]]));
            out += '\n';
        }
        out += "\nAs it ended:\n";
        for (const auto& [name, n] : d.holds) put(out, "  %-26s %10llu\n", name.c_str(), static_cast<unsigned long long>(n));
        for (const auto& [name, n] : d.entity_types) put(out, "  %-26s %10u\n", name.c_str(), n);
        out += '\n';
    }

    out += "== The threads\n";
    if (r.threads.empty()) {
        out += "(this system does not say what each has had)\n";
        return out;
    }
    put(out, "%-28s %10s %10s %14s\n", "", "ran ms", "% of one", "had to wait ms");
    for (const Thread& t : r.threads)
        put(out, "%-28.*s %10.1f %10.1f %14.1f\n", static_cast<int>(t.name.size()), t.name.data(), ms(t.ran),
            share(static_cast<double>(t.ran), static_cast<double>(r.ns)), ms(t.wanted));
    out +=
        "\"had to wait\": it was ready, and no processor was free. tick-*: a dimension's loop; net-*: the connections; work-*: "
        "chunks\n"
        "and files; hub: joins, the console.\n";
    return out;
}

// ---------------------------------------------------------------------------- ...and to be read by a program

std::string json_of(const Report& r) {
    yyjson_mut_doc* const doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* const root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    const auto number = [&](yyjson_mut_val* to, const char* key, double v) {
        yyjson_mut_obj_add_real(doc, to, key, static_cast<double>(static_cast<i64>(v * 1000.0 + 0.5)) / 1000.0);
    };
    const auto text = [&](yyjson_mut_val* to, const char* key, std::string_view v) {
        yyjson_mut_obj_add_strncpy(doc, to, key, v.data(), v.size());
    };
    // (Keys that are a value of ours and gone with it are copied.)
    const auto key_of = [&](std::string_view key) { return yyjson_mut_strncpy(doc, key.data(), key.size()); };
    text(root, "version", r.version);
    text(root, "measures", kMeasures);
    number(root, "seconds", static_cast<double>(r.ns) / 1e9);
    yyjson_mut_obj_add_uint(doc, root, "ticks", r.ticks);
    number(root, "ticks_per_second", a_second(r.ticks, r.ns));
    yyjson_mut_val* const stood = yyjson_mut_obj_add_arr(doc, root, "stood");
    for (const Report::Stood& s : r.stood) {
        yyjson_mut_val* const v = yyjson_mut_arr_add_obj(doc, stood);
        text(v, "name", s.name);
        number(v, "at_one_loop_s", static_cast<double>(s.ns) / 1e9);
        yyjson_mut_obj_add_bool(doc, v, "since_before", s.since_before);
    }

    std::vector<u64> scratch;
    yyjson_mut_val* const dimensions = yyjson_mut_obj_add_arr(doc, root, "dimensions");
    for (const Dimension& d : r.dimensions) {
        yyjson_mut_val* const of = yyjson_mut_arr_add_obj(doc, dimensions);
        text(of, "name", d.name);
        const u64 loops = d.loops.size() + d.loops_over;
        yyjson_mut_obj_add_uint(doc, of, "loops", loops);
        yyjson_mut_obj_add_uint(doc, of, "loops_not_measured", d.loops_over);
        number(of, "loops_per_second", a_second(static_cast<double>(loops), r.ns));
        number(of, "ms_a_loop_has", ms(d.ns_per_tick));
        number(of, "under_way_as_it_began_ms", ms(d.under_way));
        const auto times = [&](yyjson_mut_val* to, std::string_view key, const Spread& s) {
            yyjson_mut_val* const v = yyjson_mut_obj(doc);
            number(v, "mean_ms", ms(s.mean)), number(v, "p95_ms", ms(s.usual)), number(v, "worst_ms", ms(s.worst));
            yyjson_mut_obj_add(to, key_of(key), v);
        };
        const auto counted = [&](std::string_view key, const Spread& s) {
            yyjson_mut_val* const v = yyjson_mut_obj(doc);
            number(v, "mean", s.mean);
            yyjson_mut_obj_add_uint(doc, v, "p95", s.usual), yyjson_mut_obj_add_uint(doc, v, "most", s.worst);
            yyjson_mut_obj_add(of, key_of(key), v);
        };
        times(of, "loop", spread(d.loops, scratch, [](const Loop& l) { return l.took; }));
        times(of, "waits", spread(d.loops, scratch, [](const Loop& l) { return l.waited; }));
        yyjson_mut_val* const phases = yyjson_mut_obj_add_obj(doc, of, "phases");
        for (u32 p = 0; p < kPhases; ++p)
            times(phases, kNames[p], spread(d.loops, scratch, [p](const Loop& l) { return l.phase[p]; }));
        counted("players", spread(d.loops, scratch, [](const Loop& l) { return u64{l.players}; }));
        counted("entities", spread(d.loops, scratch, [](const Loop& l) { return u64{l.entities}; }));
        counted("chunks", spread(d.loops, scratch, [](const Loop& l) { return u64{l.chunks}; }));
        counted("bytes_sent", spread(d.loops, scratch, [](const Loop& l) { return l.sent; }));
        counted("tasks_out", spread(d.loops, scratch, [](const Loop& l) { return u64{l.out}; }));
        yyjson_mut_val* const slow = yyjson_mut_obj_add_arr(doc, of, "slowest");
        for (const Loop* l : slowest(d)) {
            yyjson_mut_val* const v = yyjson_mut_arr_add_obj(doc, slow);
            number(v, "at_s", static_cast<double>(l->at) / 1e9);
            number(v, "ms", ms(l->took));
            yyjson_mut_val* const its = yyjson_mut_obj_add_obj(doc, v, "phases");
            for (const u32 p : longest(*l))
                yyjson_mut_obj_add(its, key_of(kNames[p]),
                                   yyjson_mut_real(doc, static_cast<double>(l->phase[p] / 1000) / 1000.0));
        }
        yyjson_mut_val* const holds = yyjson_mut_obj_add_obj(doc, of, "as_it_ended");
        for (const auto& [name, n] : d.holds) yyjson_mut_obj_add(holds, key_of(name), yyjson_mut_uint(doc, n));
        yyjson_mut_val* const types = yyjson_mut_obj_add_obj(doc, of, "entity_types");
        for (const auto& [name, n] : d.entity_types) yyjson_mut_obj_add(types, key_of(name), yyjson_mut_uint(doc, n));
    }
    yyjson_mut_val* const threads = yyjson_mut_obj_add_arr(doc, root, "threads");
    for (const Thread& t : r.threads) {
        yyjson_mut_val* const v = yyjson_mut_arr_add_obj(doc, threads);
        text(v, "name", t.name);
        number(v, "ran_ms", ms(t.ran)), number(v, "had_to_wait_ms", ms(t.wanted));
    }
    usize n = 0;
    char* const written = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &n);
    std::string out = written ? std::string(written, n) + "\n" : std::string();
    std::free(written);
    yyjson_mut_doc_free(doc);
    return out;
}

// MetricsPersister.saveCategory: a row a tick, "@tick" in front and "ticktime" in ns, as vanilla's ticking.csv has them.
std::string loops_of(const Dimension& d) {
    std::string out = "@tick,ticktime,wait";
    for (const std::string_view name : kNames) out += "," + std::string(name);
    out += ",players,entities,chunks,bytes sent,tasks out\r\n";  // (CsvOutput: RFC 4180's ends)
    for (usize i = 0; i < d.loops.size(); ++i) {
        const Loop& l = d.loops[i];
        out += std::to_string(i + 1);
        for (const u64 v : {l.took, l.waited}) out += "," + std::to_string(v);
        for (const u64 v : l.phase) out += "," + std::to_string(v);
        for (const u64 v : {u64{l.players}, u64{l.entities}, u64{l.chunks}, l.sent, u64{l.out}}) out += "," + std::to_string(v);
        out += "\r\n";
    }
    return out;
}

std::string lines_of(std::span<const std::pair<std::string, std::string>> of, std::string_view between) {
    std::string out;
    for (const auto& [key, value] : of) {
        out += key;
        out += between;
        out += value;
        out += '\n';
    }
    return out;
}

// Under the names vanilla's archive has for the like.
std::vector<Entry> files_of(const Report& r) {
    std::vector<Entry> out;
    out.push_back({"system.txt", lines_of(r.system, ": ")});
    out.push_back({"server/profiling.txt", text_of(r)});
    out.push_back({"server/profiling.json", json_of(r)});
    out.push_back({"server/gamerules.txt", lines_of(r.game_rules, "=")});
    // ("ticking-the_nether.csv", and "ticking-x/arena.csv" of x:arena: two may be called the same but for the namespace.)
    for (const Dimension& d : r.dimensions) {
        constexpr std::string_view kOwn = "minecraft:";
        std::string name = d.name.substr(d.name.starts_with(kOwn) ? kOwn.size() : 0);
        std::ranges::replace(name, ':', '/');
        out.push_back({"server/metrics/ticking-" + name + ".csv", loops_of(d)});
    }
    return out;
}

// ---------------------------------------------------------------------------- files

std::vector<u8> zip_of(std::span<const Entry> files, i64 at) {
    std::vector<u8> out;
    const auto le = [](std::vector<u8>& to, u64 v, u32 bytes) {
        for (u32 i = 0; i < bytes; ++i) to.push_back(static_cast<u8>(v >> (8 * i)));
    };
    std::tm t{};
    base::local_time(static_cast<std::time_t>(at), t);
    const u32 day = static_cast<u32>(std::clamp(t.tm_year - 80, 0, 127)) << 9 | static_cast<u32>(t.tm_mon + 1) << 5 |
                    static_cast<u32>(t.tm_mday),
              hour = static_cast<u32>(t.tm_hour) << 11 | static_cast<u32>(t.tm_min) << 5 | static_cast<u32>(t.tm_sec) / 2;
    libdeflate_compressor* const compressor = libdeflate_alloc_compressor(6);
    std::vector<u8> list, packed;
    for (const Entry& e : files) {
        const auto* bytes = reinterpret_cast<const u8*>(e.bytes.data());
        const u32 crc = world::crc32_of({bytes, e.bytes.size()});
        usize size = 0;
        if (compressor && !e.bytes.empty()) {
            packed.resize(e.bytes.size());
            size = libdeflate_deflate_compress(compressor, bytes, e.bytes.size(), packed.data(), packed.size());
        }
        const bool deflated = size != 0;  // (nought: it would not have been shorter)
        const usize stored = deflated ? size : e.bytes.size(), begins = out.size();
        const auto common = [&](std::vector<u8>& to) {
            le(to, 20, 2);        // version needed to extract
            le(to, 1u << 11, 2);  // the name is UTF-8
            le(to, deflated ? 8 : 0, 2);
            le(to, hour, 2), le(to, day, 2), le(to, crc, 4), le(to, stored, 4), le(to, e.bytes.size(), 4),
                le(to, e.name.size(), 2);
            le(to, 0, 2);  // extra field
        };
        le(out, 0x04034b50, 4);
        common(out);
        out.insert(out.end(), e.name.begin(), e.name.end());
        if (deflated)
            out.insert(out.end(), packed.begin(), packed.begin() + static_cast<std::ptrdiff_t>(size));
        else
            out.insert(out.end(), bytes, bytes + e.bytes.size());
        le(list, 0x02014b50, 4);
        le(list, 20, 2);  // version made by
        common(list);
        le(list, 0, 2), le(list, 0, 2), le(list, 0, 2), le(list, 0, 4);  // comment, disk, attributes
        le(list, begins, 4);
        list.insert(list.end(), e.name.begin(), e.name.end());
    }
    if (compressor) libdeflate_free_compressor(compressor);
    const usize list_at = out.size();
    out.insert(out.end(), list.begin(), list.end());
    le(out, 0x06054b50, 4);
    le(out, 0, 2), le(out, 0, 2), le(out, files.size(), 2), le(out, files.size(), 2), le(out, list.size(), 4),
        le(out, list_at, 4);
    le(out, 0, 2);
    return out;
}

std::string file_time(i64 seconds) {
    std::tm t{};
    base::local_time(static_cast<std::time_t>(seconds), t);
    char out[96];
    std::snprintf(out, sizeof out, "%04d-%02d-%02d_%02d.%02d.%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
                  t.tm_min, t.tm_sec);
    return out;
}

// (Ours begins with a date and ends with a version: it is none of the names that Windows keeps to itself, and none that ends in a
// count - the two other things findAvailableName looks at.)
std::string fit_name(std::string name, std::string_view ending) {
    for (char& c : name)  // SharedConstants.ILLEGAL_FILE_CHARACTERS, then [./"]
        if (std::string_view("/\n\r\t\0\f`?*\\<>|\":.", 16).find(c) != std::string_view::npos) c = '_';
    usize most = 255 - kNumber - ending.size();  // MAX_FILE_NAME (of bytes here: that is what a system counts)
    if (name.size() <= most) return name;
    while (most > 0 && (static_cast<u8>(name[most]) & 0xC0) == 0x80) --most;  // (never inside of a letter)
    name.resize(most);
    return name;
}

base::File new_file(const std::string& dir, const std::string& name, std::string_view ending, std::string& is) {
    for (u32 count = 0;; ++count) {
        is = name + (count ? " (" + std::to_string(count) + ")" : "") + std::string(ending);
        const base::File f = base::open_file((dir + "/" + is).c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenNew);
        if (f >= 0 || !base::file_taken() || count == 9999) return f;
    }
}

// ---------------------------------------------------------------------------- while it is recorded

void Recorder::changed() {
    waits_.store(clock_asked_ || asked_ || for_ || !gathered_.empty(), std::memory_order_release);
    word_.fetch_add(1, std::memory_order_acq_rel);
}

bool Recorder::start_clock() {
    std::lock_guard lock(mutex_);
    if (clock_asked_ || clock_) return false;
    clock_asked_ = true;
    changed();
    return true;
}
std::optional<Recorder::Clocked> Recorder::stop_clock(u64 now) {
    std::lock_guard lock(mutex_);
    if (!clock_) return clock_asked_ ? std::optional(Clocked{}) : std::nullopt;
    clock_ = false;
    changed();
    return Clocked{now > clock_began_ ? now - clock_began_ : 0, ticks_.load(std::memory_order_relaxed) - clock_from_};
}

bool Recorder::recording() const {
    std::lock_guard lock(mutex_);
    return for_.has_value();
}
void Recorder::start(const cmd::Source& source) {
    std::lock_guard lock(mutex_);
    asked_ = source;
    changed();
}
void Recorder::finish() {
    std::lock_guard lock(mutex_);
    finish_ = true;
}

Recorder::State Recorder::look(bool leads, u64 now) {
    std::lock_guard lock(mutex_);
    if (leads && clock_asked_) {
        clock_asked_ = false, clock_ = true;
        clock_began_ = now, clock_from_ = ticks_.load(std::memory_order_relaxed);
        changed();
    }
    if (leads && asked_ && !for_) {
        for_ = std::move(asked_);
        asked_.reset();
        finish_ = false;
        began_ = now;
        for (std::atomic<u64>& at : loop_began_) at.store(0, std::memory_order_relaxed);
        ++rounds_;
        changed();
    }
    return {word_.load(std::memory_order_relaxed), clock_, for_ ? rounds_ : 0, began_, !gathered_.empty()};
}
std::optional<Recorder::Over> Recorder::over(u64 now, u32 games) {
    std::lock_guard lock(mutex_);
    if (!for_ || (!finish_ && now - began_ <= kLasts)) return std::nullopt;
    Over over{*for_, now - began_};
    gathered_.push_back({rounds_, std::move(*for_), began_, now + kPatience, games, {}});
    for_.reset();
    finish_ = false;
    changed();
    return over;
}
void Recorder::hand(u32 round, u32 dimension, Dimension&& what) {
    std::lock_guard lock(mutex_);
    for (Gathered& g : gathered_) {
        if (g.round != round || (g.waits_for >> dimension & 1) == 0) continue;
        g.waits_for &= ~(1u << dimension);
        g.of.emplace_back(dimension, std::move(what));
    }
}
std::optional<Recorder::Whole> Recorder::take(u64 now) {
    std::lock_guard lock(mutex_);
    if (gathered_.empty() || (gathered_[0].waits_for != 0 && now < gathered_[0].until)) return std::nullopt;
    Gathered g = std::move(gathered_[0]);
    gathered_.erase(gathered_.begin());
    changed();
    std::sort(g.of.begin(), g.of.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    Whole whole{std::move(g.source), {}, {}};
    for (u32 d = 0; d < kMostDimensions; ++d) {
        if ((g.waits_for >> d & 1) == 0) continue;
        const u64 at = loop_began_[d].load(std::memory_order_relaxed);
        whole.missing.push_back({d, now - std::min(now, at ? at : g.began), at == 0});
    }
    for (auto& [dimension, what] : g.of) whole.dimensions.push_back(std::move(what));
    return whole;
}

}  // namespace server::profile
