// SPDX-License-Identifier: GPL-3.0-or-later
// Villages: the file the points of interest are kept in between two runs, and a place that is given back from another dimension
// (docs/conventions/villages.md).
#include <cstdio>

#include "base/log.hpp"
#include "server/game.hpp"
#include "server/mobs/villager.hpp"
#include "server/note.hpp"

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

// GolemRandomStrollInVillageGoal.doesVillagerWantGolem: "villager.wantsToSpawnGolem(level.getGameTime())".
bool Game::villager_wants_golem(u32 row) { return Villagers::wants_to_spawn_golem(*this, row); }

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

// Villager.releasePoi, of the place a memory names: "poiLevel = server.getLevel(memory.dimension()); type =
// poiLevel.getPoiManager().getType(memory.pos()); if (type.isPresent() && POI_MEMORIES.get(memoryType).test(this, type.get()))
// poiManager.release(memory.pos())". The index of another dimension is another thread's: that one is told, and has it back a loop
// later than vanilla (docs/conventions/dimensions.md).
void Game::release_place(const ai::Place& at, world::poi::Types held) {
    const proto::BlockPos pos{at.pos[0], at.pos[1], at.pos[2]};
    if (LIKELY(at.dimension == dimension_)) {
        if (poi_.exists(pos, held)) poi_.release(pos);
        return;
    }
    Note note;
    note.kind = Note::kPlaceFree;
    note.to = static_cast<u8>(at.dimension);
    note.map = held;
    note.x = pos.x, note.y = pos.y, note.z = pos.z;
    send_note(note, {});
}
void Game::on_place_free(const Note& note) {
    const proto::BlockPos pos{static_cast<i32>(note.x), static_cast<i32>(note.y), static_cast<i32>(note.z)};
    if (poi_.exists(pos, note.map)) poi_.release(pos);
}

}  // namespace server
