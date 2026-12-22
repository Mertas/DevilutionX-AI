/**
 * @file bot/settings.cpp
 *
 * Live readings of the Gameplay "Bot ..." options. See settings.h for why
 * every decision that used to read a constexpr now asks a getter here.
 */
#include "bot/settings.h"

#include <cstdlib>

#include "bot/state.h"
#include "game_mode.hpp"

#include "options.h"

namespace devilution::bot {

namespace {

void SeedTargetLevelFromEnvOnce()
{
	static bool seeded = false;
	if (seeded)
		return;
	seeded = true;
	const char *goal = std::getenv("DEVX_BOT_GOAL");
	if (goal == nullptr)
		return;
	const int value = ParseBotEnvInt(goal, -1);
	if (value >= 1 && value <= 24)
		GetOptions().Gameplay.botTargetLevel.SetValue(value);
}

} // namespace

int BotHealPercent()
{
	return ClampBotPercent(*GetOptions().Gameplay.botHealPercent, 60);
}

int BotManaPercent()
{
	return ClampBotPercent(*GetOptions().Gameplay.botManaPercent, 25);
}

int BotPotionStock()
{
	return ClampBotRange(*GetOptions().Gameplay.botPotionStock, 0, 200, 15);
}

int BotManaStock()
{
	return ClampBotRange(*GetOptions().Gameplay.botManaStock, 0, 200, 10);
}

int BotMaxLevel()
{
	// Hellfire's Nest (17-20) and Crypt (21-24) hold quests the bot runs like any other floor;
	// plain Diablo ends at 16, and a deeper target there would generate floors that do not exist.
	return BotMaxLevelFor(gbIsHellfire);
}

int BotTargetLevel()
{
	SeedTargetLevelFromEnvOnce();
	return ClampBotRange(*GetOptions().Gameplay.botTargetLevel, 1, BotMaxLevel(), 16);
}

int BotAttackRadius()
{
	const int value = *GetOptions().Gameplay.botAttackRadius;
	return value <= 0 ? 40 : ClampBotRange(value, 1, 500, 40);
}

int BotGoldReserve()
{
	return ClampBotRange(*GetOptions().Gameplay.botGoldReserve, 0, 1000000, 250);
}

int BotUpgradeMargin()
{
	return ClampBotRange(*GetOptions().Gameplay.botUpgradeMargin, 0, 10000, 15);
}

int BotLootMinValue()
{
	return ClampBotRange(*GetOptions().Gameplay.botLootMinValue, 0, 1000000, 100);
}

bool BotPickupLoot()
{
	return *GetOptions().Gameplay.botPickupLoot;
}

bool BotOpenContainers()
{
	return *GetOptions().Gameplay.botOpenContainers;
}

bool BotBuyUpgrades()
{
	return *GetOptions().Gameplay.botBuyUpgrades;
}

bool BotUseStash()
{
	return *GetOptions().Gameplay.botUseStash;
}

void ApplyBotAutoOnStart()
{
	GetOptions().Gameplay.botAuto.SetValue(true);
}

void SeedBotOptionsFromEnv()
{
	static bool seeded = false;
	if (seeded)
		return;
	seeded = true;
	SeedTargetLevelFromEnvOnce();
	// DEVX_BOT_PANEL also lands here with runtimeBotActive set (diablo.cpp), so a
	// panel-started bot gets the same "the launch asked for it" treatment.
	if (std::getenv("DEVX_BOT") != nullptr || runtimeBotActive)
		ApplyBotAutoOnStart();
}

} // namespace devilution::bot
