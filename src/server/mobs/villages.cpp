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

void Game::save_poi() {
    if (!poi_.unsaved()) return;
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    base::ByteBuf out;
    poi_.write(out);
    files_.write(dir + "/poi.bin", {out.data, out.len});
    poi_.saved();
}

}  // namespace server
