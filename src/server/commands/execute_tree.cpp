// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/execute_tree.hpp"

#include <string>

namespace server {

using cmd::Stage;

namespace {

// Of a line that ends in a condition: Run::tested carries it out, and here is only that a line may end there.
i32 ends_here(cmd::Invocation&) { return 0; }

}  // namespace

// Every part of it is a stage; a condition may end a line as well (addConditional: "argument.fork(...).executes(...)").
void enter_execute(cmd::Registry& r) {
    const auto stage = [&](const std::string& part, cmd::Onward how) {
        const bool ends = how.stage >= Stage::kIfBlock && how.stage <= Stage::kIfSlots && how.stage != Stage::kIfFunction;
        r.redirect("execute " + part, cmd::kGamemasters, "execute", how, ends ? &ends_here : nullptr);
    };
    r.redirect("execute run", cmd::kGamemasters, "");
    for (const bool wanted : {true, false}) {  // addConditionals
        const auto condition = [&](const std::string& what, Stage is, u8 which = 0) {
            stage((wanted ? "if " : "unless ") + what, {is, true, wanted, which});
        };
        condition("block <pos:block_pos> <block:block_predicate>", Stage::kIfBlock);
        condition("biome <pos:block_pos> <biome:biome_or_tag>", Stage::kIfBiome);
        condition("loaded <pos:block_pos>", Stage::kIfLoaded);
        condition("dimension <dimension:dimension>", Stage::kIfDimension);
        const std::string score = "score <target:score_holder> <targetObjective:objective> ";
        for (u8 i = 0; const std::string compare : {"=", "<", "<=", ">", ">="})  // (cmd::Compare)
            condition(score + compare + " <source:score_holder> <sourceObjective:objective>", Stage::kIfScore, i++);
        condition(score + "matches <range:int_range>", Stage::kIfScoreIn);
        const std::string blocks = "blocks <start:block_pos> <end:block_pos> <destination:block_pos> ";
        condition(blocks + "all", Stage::kIfBlocks, 0);
        condition(blocks + "masked", Stage::kIfBlocks, 1);
        condition("entity <entities:entities>", Stage::kIfEntity);
        condition("predicate <predicate:loot_predicate>", Stage::kIfPredicate);
        condition("function <name:function>", Stage::kIfFunction);
        condition("stopwatch <id:stopwatch> <range:float_range>", Stage::kIfStopwatch);
        // (DataCommands.SOURCE_PROVIDERS, ItemCommands.SOURCE_PROVIDERS)
        for (const std::string of : {"entity <source:entity>", "block <source:block_pos>", "storage <source:storage>"})
            condition("data " + of + " <path:nbt_path>", Stage::kIfData);
        for (const std::string of : {"entity <source:entities>", "block <source:block_pos>"}) {
            condition("items " + of + " <slots:slot_source> <item_predicate:item_predicate>", Stage::kIfItems);
            condition("slots " + of + " <slots:slot_source>", Stage::kIfSlots);
        }
    }
    stage("as <targets:entities>", {Stage::kAs, true});
    stage("at <targets:entities>", {Stage::kAt, true});
    for (const bool result : {true, false}) {  // wrapStores
        const std::string store = result ? "store result " : "store success ";
        stage(store + "score <targets:score_holders> <objective:objective>", {Stage::kStoreScore, false, result});
        stage(store + "bossbar <id:boss_bar> value", {Stage::kStoreBar, false, result, 0});
        stage(store + "bossbar <id:boss_bar> max", {Stage::kStoreBar, false, result, 1});
        for (const std::string of : {"entity <target:entity>", "block <target:block_pos>", "storage <target:storage>"})
            for (u8 i = 0; const std::string number : {"int", "float", "short", "long", "double", "byte"})  // (cmd::Number)
                stage(store + of + " <path:nbt_path> " + number + " <scale:double>", {Stage::kStoreData, false, result, i++});
    }
    stage("positioned <pos:vec3>", {Stage::kPositioned});
    stage("positioned as <targets:entities>", {Stage::kPositionedAs, true});
    stage("positioned over <heightmap:heightmap>", {Stage::kPositionedOver});
    stage("rotated <rot:rotation>", {Stage::kRotated});
    stage("rotated as <targets:entities>", {Stage::kRotatedAs, true});
    stage("facing entity <targets:entities> <anchor:anchor>", {Stage::kFacingEntity, true});
    stage("facing <pos:vec3>", {Stage::kFacing});
    stage("align <axes:swizzle>", {Stage::kAlign});
    stage("anchored <anchor:anchor>", {Stage::kAnchored});
    stage("in <dimension:dimension>", {Stage::kIn});
    stage("summon <entity:summonable>", {Stage::kSummon});
    for (u8 i = 0; const std::string whose :  // createRelationOperations (cmd::Relation)
                   {"owner", "leasher", "target", "attacker", "vehicle", "controller", "origin", "passengers"})
        stage("on " + whose, {Stage::kOn, true, false, i++});
}

void enter_function(cmd::Registry& r) {
    r.end("function <name:function>", cmd::kGamemasters, Stage::kFunction);
    r.end("function <name:function> <arguments:nbt_compound>", cmd::kGamemasters, Stage::kFunction);
    for (const std::string of : {"entity <source:entity>", "block <source:block_pos>", "storage <source:storage>"})
        for (const std::string at : {"", " <path:nbt_path>"})
            r.end("function <name:function> with " + of + at, cmd::kGamemasters, Stage::kFunction);
}

void enter_return(cmd::Registry& r) {
    r.end("return <value:int>", cmd::kGamemasters, Stage::kReturn);
    r.end("return fail", cmd::kGamemasters, Stage::kReturnFail);
    r.redirect("return run", cmd::kGamemasters, "", {Stage::kReturnRun});
}

}  // namespace server
