#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// Automated arena runs use the normal game frame with a synthetic clock.
// The desktop app keeps its normal clock, inputs and graphics path.
struct NpcBattleOptions
{
    std::string scene = "levels/CombatTrainingGround.json";
    std::filesystem::path report = "npc-battle.json";
    std::filesystem::path script;
    std::uint32_t seed = 1;
    unsigned int iridian = 1;
    unsigned int sirius = 1;
    unsigned int ticks = 1200;
    unsigned int hz = 60;
    std::string layout = "open";
    std::string knowledge = "unaware";
    std::string profile = "full";
    bool realtime = false;
    bool playerTarget = false; // Keep a live player in authored Battle QA fixtures.
};
