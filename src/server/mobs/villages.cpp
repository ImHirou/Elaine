// SPDX-License-Identifier: GPL-3.0-or-later
// Villages: the file the points of interest are kept in between two runs (docs/conventions/villages.md).
#include <cstdio>

#include "base/log.hpp"
#include "server/game.hpp"

namespace server {

// `poi.bin`, beside the dimension's chunks: where every point of interest is, and who holds how much of it. Read as the world
// opens, on this thread, as the maps are; the chunks correct it as they come (poi::Index::adopt). Without it every bed is free
// until somebody takes it, and what lies in a chunk is found when the chunk comes.
void Game::load_poi() {
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    std::FILE* f = std::fopen((dir + "/poi.bin").c_str(), "rb");
    if (!f) return;
    std::vector<u8> bytes;
    u8 part[4096];
    for (usize n; (n = std::fread(part, 1, sizeof part, f)) > 0 && bytes.size() < Files::kMaxSize;)
        bytes.insert(bytes.end(), part, part + n);
    std::fclose(f);
    if (!poi_.read(bytes)) LOG_WARN("%s/poi.bin is not whole: what it lacks is known when its chunks come", dir.c_str());
}

// "golemSpawnConditionsMet(timestamp) && !brain.hasMemoryValue(GOLEM_DETECTED_RECENTLY)" - of whoever has slept within a day
// (LAST_SLEPT). A villager has no mind yet and remembers neither: none wants one. (THE ONE PLACE: whoever gives a villager its
// brain answers here.)
bool Game::villager_wants_golem(u32) { return false; }

// With every autosave in which one came, went, was taken or given back - and where villagers live one always was. Encoded by this
// thread, which has the index, and written by a worker: in one go that is 2 ms of 20 000 chunks that have any (0.1 ms of 2000: a
// cache miss or two a chunk, whoever goes through them, so a copy for a worker to encode would cost as much) - hence so many a
// tick.
void Game::save_poi() {
    if (poi_.unsaved() && !poi_.writing() && !info_.chunk_dir(dimension_).empty()) poi_.begin_file();
}

void Game::tend_poi_file() {
    if (!poi_.write_some(512)) return;  // (50 us)
    files_.write(info_.chunk_dir(dimension_) + "/poi.bin", {poi_.file().data, poi_.file().len});
}

// The server stops: all of it, as it is now.
void Game::finish_poi() {
    do {
        while (poi_.writing()) tend_poi_file();
        save_poi();
    } while (poi_.writing());
}

}  // namespace server
