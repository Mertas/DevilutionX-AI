/**
 * @file bot/strategy.h
 *
 * The bot's memory between runs: which strategy paid off on which dungeon level, plus the
 * epoch bookkeeping that scores it.
 */
#pragma once

#include <array>
#include <cstdint>

#include "bot/state.h"

#include "player.h"

namespace devilution::bot {

/** @brief Learned mean reward of one strategy on one dungeon level. */
struct ArmStat {
	double value = 0.0;
	int pulls = 0;
};

/** @brief Weights per dungeon level and strategy: the bot's memory between runs. */
extern std::array<std::array<ArmStat, 3>, MaxDungeonLevel + 1> armStats;
extern bool memoryLoaded;
extern int currentArm;
extern int epochsScored;
extern std::uint32_t epochExperience;
extern int epochGold;
extern int epochStartHp;
extern int epochDeaths;
extern int epochStartTick;

const char *MemoryPath();
void LoadMemory();
void SaveMemory();
int ChooseArm(int level);
void ResetEpoch(const Player &player);
void ScoreEpoch(Player &player, const char *why);

} // namespace devilution::bot
