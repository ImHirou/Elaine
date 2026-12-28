// SPDX-License-Identifier: GPL-3.0-or-later
// mcgen: what a block sounds like. Since 26.4 that is data (data/minecraft/block_sound_set/<name>.json, BlockSoundSet.DIRECT_CODEC)
// and a block names its set; a sound the file does not name is none, and nothing is played.

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import net.minecraft.resources.Identifier;
import net.minecraft.world.level.block.state.BlockState;

final class BlockSounds {
    final String set;  // the set's name, or null: BlockSoundSet.EMPTY
    float volume = 1, pitch = 1;
    private JsonObject file = new JsonObject();

    BlockSounds(BlockState state) {
        if (state.getSounds().isEmpty()) {
            set = null;
            return;
        }
        Identifier id = state.getSounds().get().identifier();
        set = id.toString();
        String path = "/data/" + id.getNamespace() + "/block_sound_set/" + id.getPath() + ".json";
        try (var in = BlockState.class.getResourceAsStream(path)) {
            file = JsonParser.parseReader(new InputStreamReader(in, StandardCharsets.UTF_8)).getAsJsonObject();
        } catch (Exception e) {
            throw new IllegalStateException(path + " cannot be read", e);
        }
        if (file.has("volume")) volume = file.get("volume").getAsFloat();
        if (file.has("pitch")) pitch = file.get("pitch").getAsFloat();
    }

    /** The sound event's name (`which`: break, step, place, hit, fall), or null where there is none. */
    String sound(String which) {
        JsonElement e = file.get(which + "_sound");
        if (e == null) return null;
        return Identifier.parse(e.isJsonObject() ? e.getAsJsonObject().get("sound_id").getAsString() : e.getAsString()).toString();
    }
}
