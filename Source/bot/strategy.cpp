/**
 * @file bot/strategy.cpp
 *
 * Implementation of the strategy memory.
 */
#include "bot/strategy.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <string>

#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"

namespace devilution::bot {

constexpr int ExplorePercent = 20;

/** @brief Learned mean reward of one strategy on one dungeon level. */

/** @brief Weights per dungeon level and strategy: the bot's memory between runs. */
std::array<std::array<ArmStat, ArmCount>, MaxDungeonLevel + 1> armStats {};
bool memoryLoaded = false;
int currentArm = 0;
int epochsScored = 0;
uint32_t epochExperience = 0;
int epochGold = 0;
int epochStartHp = 0;
int epochDeaths = 0;
int epochStartTick = 0;


/** @brief Where the learned weights live: this file is the bot's memory between runs. */
const char *MemoryPath()
{
	const char *path = std::getenv("DEVX_BOT_MEMORY");
	return path != nullptr && path[0] != '\0' ? path : "bot-memory.txt";
}

/** @brief Load the strategy weights accumulated by earlier runs. */
void LoadMemory()
{
	if (memoryLoaded)
		return;
	memoryLoaded = true;
	FILE *file = std::fopen(MemoryPath(), "r");
	if (file == nullptr) {
		Trace("bot: no memory file yet, learning from scratch");
		return;
	}
	int level = 0;
	int arm = 0;
	double value = 0.0;
	int pulls = 0;
	int loaded = 0;
	char text[192];
	while (std::fgets(text, sizeof(text), file) != nullptr) {
		if (text[0] == '#')
			continue;
		if (std::sscanf(text, "%d %d %lf %d", &level, &arm, &value, &pulls) != 4)
			continue;
		if (level < 1 || level > MaxDungeonLevel || arm < 0 || arm >= ArmCount)
			continue;
		// The file is hand-editable between runs: a negative pull count or a nan/inf
		// reward in it used to poison the table (ScoreEpoch divides by the pull
		// counter), so every line is sanitized before it lands (bot/settings.h).
		double cleanValue = 0;
		int cleanPulls = 0;
		const bool usable = SanitizeArmStat(value, pulls, cleanValue, cleanPulls);
		armStats[level][arm].value = cleanValue;
		armStats[level][arm].pulls = cleanPulls;
		if (usable)
			loaded++;
	}
	std::fclose(file);
	char line[192];
	std::snprintf(line, sizeof(line), "bot: memory loaded from %s (%d weights)", MemoryPath(), loaded);
	Trace(line);
}

/** @brief Write the strategy weights out so the next run starts from them. */
void SaveMemory()
{
	// Checkpointed on every descent, so a crash mid-write must not truncate the only
	// copy of the learned weights: write a sibling temp file and rename it over the
	// target (on Windows remove-then-rename when the first rename refuses).
	const std::string path = MemoryPath();
	const std::string tmpPath = path + ".tmp";
	FILE *file = std::fopen(tmpPath.c_str(), "w");
	if (file == nullptr)
		return;
	std::fprintf(file, "# learned weights: level arm meanReward pulls\n");
	for (int level = 1; level <= MaxDungeonLevel; level++) {
		for (int arm = 0; arm < ArmCount; arm++) {
			const ArmStat &stat = armStats[level][arm];
			if (stat.pulls == 0)
				continue;
			std::fprintf(file, "%d %d %.3f %d\n", level, arm, stat.value, stat.pulls);
		}
	}
	std::fclose(file);
	if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
		std::remove(path.c_str());
		std::rename(tmpPath.c_str(), path.c_str());
	}
}

/** @brief Deterministic little generator: exploration must not need SDL or time. */
uint32_t NextRandom()
{
	static uint32_t state = 2463534242u;
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state;
}

/** @brief Pick the strategy with the best learned value, sometimes at random. */
int ChooseArm(int level)
{
	if (level < 1 || level > MaxDungeonLevel)
		return 0;
	if (NextRandom() % 100 < ExplorePercent)
		return static_cast<int>(NextRandom() % ArmCount);
	int best = 0;
	double bestValue = -1e9;
	for (int arm = 0; arm < ArmCount; arm++) {
		// Optimistic start: an untried arm is always worth one epoch.
		const double value = armStats[level][arm].pulls == 0 ? 1e6 : armStats[level][arm].value;
		if (value > bestValue) {
			bestValue = value;
			best = arm;
		}
	}
	return best;
}

/** @brief Start a fresh learning epoch from the player's current numbers. */
void ResetEpoch(const Player &player)
{
	epochExperience = player._pExperience;
	epochGold = player._pGold;
	epochStartHp = player._pHitPoints;
	epochDeaths = deaths;
	epochStartTick = ticks;
}

/** @brief Score the strategy used in the epoch that just ended, then choose the next one. */
void ScoreEpoch(Player &player, const char *why)
{
	const double experience = static_cast<double>(player._pExperience) - static_cast<double>(epochExperience);
	const double gold = static_cast<double>(player._pGold) - static_cast<double>(epochGold);
	const double health = static_cast<double>(player._pHitPoints - epochStartHp) / 256.0;
	double reward = experience + gold * 0.2 + health;
	const int diedTimes = deaths - epochDeaths;
	if (diedTimes > 0)
		reward -= 500.0 * diedTimes;
	const int level = (currlevel >= 1 && currlevel <= MaxDungeonLevel) ? currlevel : 1;
	const int scored = currentArm;
	ArmStat &stat = armStats[level][scored];
	stat.pulls++;
	stat.value += (reward - stat.value) / stat.pulls;
	epochsScored++;
	currentArm = ChooseArm(level);
	ResetEpoch(player);
	char line[224];
	std::snprintf(line, sizeof(line), "bot: epoch %s level=%d scored=%d reward=%.1f value=%.2f pulls=%d next=%d",
	    why, level, scored, reward, stat.value, stat.pulls, currentArm);
	Trace(line);
	SaveMemory();
}


} // namespace devilution::bot
