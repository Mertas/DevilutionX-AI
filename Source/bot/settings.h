/**
 * @file bot/settings.h
 *
 * The bot's fine-grained tunables. Every value here is a Gameplay option
 * (Source/options.h, "Bot ..." entries) so it can be changed in the
 * Settings menu and -- for the core subset -- from the ESC menu
 * (Options -> Bot Settings) while a game is already running: the getters
 * read GetOptions() on every call and the decision code asks them per
 * tick, so a change applies on the next decision instead of the next
 * launch. The defaults are the constants the bot used to hard-code.
 *
 * The pure helpers at the top are header-only and dependency-free so the
 * clamping/snapping/validation logic can be unit-tested without linking
 * the engine (see test/bot_settings_test.cpp).
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <span>

namespace devilution::bot {

/** @brief Clamp @p value into [lo, hi]; a nonsensical range yields @p fallback. */
inline int ClampBotRange(int value, int lo, int hi, int fallback)
{
	if (lo > hi)
		return fallback;
	return std::clamp(value, lo, hi);
}

/** @brief A percent option: non-positive hand-edited values fall back, the rest clamp to 1..100. */
inline int ClampBotPercent(int value, int fallback)
{
	if (value <= 0)
		return fallback;
	return std::clamp(value, 1, 100);
}

/** @brief Nearest entry to @p value (ties keep the smaller entry); empty list returns @p value. */
inline int SnapBotInt(int value, std::span<const int> entries)
{
	if (entries.empty())
		return value;
	// Differences in 64-bit: |INT_MIN - positive| overflows a plain int (and abs(INT_MIN) is UB).
	const auto distance = [](int a, int b) {
		const long long diff = static_cast<long long>(a) - b;
		return diff < 0 ? -diff : diff;
	};
	int best = entries.front();
	long long bestDiff = distance(value, best);
	for (const int entry : entries.subspan(1)) {
		const long long diff = distance(value, entry);
		if (diff < bestDiff) {
			best = entry;
			bestDiff = diff;
		}
	}
	return best;
}

/**
 * @brief Validate one `bot-memory.txt` line's numbers before they enter the strategy table.
 *
 * The file is hand-editable and survives between runs, so a corrupt or edited line must not
 * poison the learned weights: `sscanf("%lf")` happily parses "nan"/"inf", and a negative
 * pull count made ScoreEpoch divide by its own counter on the way to zero. Non-finite
 * rewards become 0, pulls clamp to a sane range.
 * @return true when the original numbers were usable as-is (for the "loaded" count).
 */
inline bool SanitizeArmStat(double value, int pulls, double &cleanValue, int &cleanPulls)
{
	cleanPulls = std::clamp(pulls, 0, 1000000);
	cleanValue = std::isfinite(value) ? std::clamp(value, -1.0e9, 1.0e9) : 0.0;
	return std::isfinite(value) && pulls >= 0;
}

/**
 * @brief Parse an integer environment value without atoi()'s undefined overflow.
 *
 * Unset, empty and digit-less values yield @p fallback. A numeric prefix is
 * accepted ("12x" -> 12, matching strtol), and magnitudes beyond int range
 * clamp to INT_MIN/INT_MAX so callers can range-check the result safely.
 */
inline int ParseBotEnvInt(const char *value, int fallback)
{
	if (value == nullptr || value[0] == '\0')
		return fallback;
	char *end = nullptr;
	const long parsed = std::strtol(value, &end, 10);
	if (end == value)
		return fallback;
	return static_cast<int>(std::clamp(parsed, static_cast<long>(std::numeric_limits<int>::min()), static_cast<long>(std::numeric_limits<int>::max())));
}

/**
 * @brief Parse a "fire at tick N" dev-hook environment value (DEVX_BOT_TEST*).
 *
 * Unset, empty, malformed or non-positive values never fire (-1). The hooks
 * used to atoi() the environment on every tick, so a typo like "abc" became
 * 0 and fired on the very first tick. Absurd magnitudes clamp to INT_MAX
 * (effectively never) instead of atoi()'s undefined overflow.
 */
inline int ParseBotTickEnv(const char *value)
{
	const int tick = ParseBotEnvInt(value, -1);
	return tick > 0 ? tick : -1;
}

// -- Live getters (definitions in settings.cpp, reading GetOptions()). --

/** @brief HP percent below which the bot drinks a healing potion in the field (default 60). */
int BotHealPercent();
/** @brief Mana percent below which a dry caster drinks a mana flask (default 25). */
int BotManaPercent();
/** @brief Healing potions the town visit stocks up to, belt and pack together (default 15). */
int BotPotionStock();
/** @brief Mana flasks a caster keeps in the pack and on the belt (default 10). */
int BotManaStock();
/**
 * @brief Deepest dungeon level of the run (default 16).
 *
 * DEVX_BOT_GOAL, when set and valid, seeds the option once at first use so the
 * documented environment launch keeps working; after that the option (ESC
 * slider or Settings menu) is the value that counts.
 */
/** @brief Deepest floor that exists in this game: 24 in Hellfire, 16 in Diablo. */
inline int BotMaxLevelFor(bool hellfire)
{
	return hellfire ? 24 : 16;
}
int BotMaxLevel();
int BotTargetLevel();
/** @brief Tiles away a monster still counts as a sweep target (default 40). */
int BotAttackRadius();
/** @brief Gold kept back in the purse when shopping (default 250). */
int BotGoldReserve();
/** @brief Gear-score gain an upgrade must show over the worn piece (default 15). */
int BotUpgradeMargin();
/** @brief Gold value a junk drop must beat to be picked up with a nearly full pack (default 100). */
int BotLootMinValue();

/** @brief The bot picks up loot (quest items are always taken). */
bool BotPickupLoot();
/** @brief The bot opens containers and smashes barrels (quest levers/books still used). */
bool BotOpenContainers();
/** @brief The bot buys gear upgrades in town (off: only unarmed or empty slot). */
bool BotBuyUpgrades();
/** @brief The bot uses the shared stash for uniques, gold banking and shopping money. */
bool BotUseStash();

/**
 * @brief Force "Auto-play (bot)" on: a launch that asked for the bot (DEVX_BOT
 * environment or the panel's Start button) must not be silently vetoed by a
 * stale `false` in the ini -- that was a bot that traced "started" and never
 * issued an order.
 */
void ApplyBotAutoOnStart();

/** @brief One-time startup seeding from the environment (DEVX_BOT, DEVX_BOT_GOAL). */
void SeedBotOptionsFromEnv();

} // namespace devilution::bot
