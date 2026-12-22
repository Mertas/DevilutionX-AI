#include "bot/settings.h"



#include <gtest/gtest.h>

#include <limits>
#include <span>

namespace devilution::bot {
namespace {

TEST(BotSettingsTest, ClampBotRangeBounds)
{
	EXPECT_EQ(ClampBotRange(5, 1, 10, 3), 5);
	EXPECT_EQ(ClampBotRange(-4, 1, 10, 3), 1);
	EXPECT_EQ(ClampBotRange(42, 1, 10, 3), 10);
	// An inverted range (hand-edited ini) must not produce an out-of-range value.
	EXPECT_EQ(ClampBotRange(5, 10, 1, 3), 3);
}

TEST(BotSettingsTest, ClampBotPercentFallsBackOnNonPositive)
{
	EXPECT_EQ(ClampBotPercent(60, 60), 60);
	EXPECT_EQ(ClampBotPercent(0, 60), 60);
	EXPECT_EQ(ClampBotPercent(-5, 25), 25);
	EXPECT_EQ(ClampBotPercent(150, 60), 100);
	EXPECT_EQ(ClampBotPercent(1, 60), 1);
}

TEST(BotSettingsTest, SnapBotIntPicksNearestStop)
{
	constexpr int entries[] = { 20, 30, 40, 50, 60, 70, 80 };
	EXPECT_EQ(SnapBotInt(60, entries), 60);
	EXPECT_EQ(SnapBotInt(57, entries), 60);
	EXPECT_EQ(SnapBotInt(53, entries), 50);
	EXPECT_EQ(SnapBotInt(0, entries), 20);
	EXPECT_EQ(SnapBotInt(1000, entries), 80);
	// Ties keep the smaller stop, so a slider parked midway does not flicker.
	EXPECT_EQ(SnapBotInt(35, entries), 30);
	EXPECT_EQ(SnapBotInt(42, std::span<const int> {}), 42);
	// Extreme values must not overflow the difference (abs(INT_MIN) is UB in int).
	EXPECT_EQ(SnapBotInt(std::numeric_limits<int>::min(), entries), 20);
	EXPECT_EQ(SnapBotInt(std::numeric_limits<int>::max(), entries), 80);
}

TEST(BotSettingsTest, SanitizeArmStatRejectsPoisonedMemoryLines)
{
	double value = -1;
	int pulls = -1;
	// A normal line passes through untouched.
	EXPECT_TRUE(SanitizeArmStat(123.5, 7, value, pulls));
	EXPECT_DOUBLE_EQ(value, 123.5);
	EXPECT_EQ(pulls, 7);
	// %lf in a hand-edited bot-memory.txt parses "nan"/"inf" successfully; both
	// must become a neutral 0 instead of poisoning every later comparison.
	EXPECT_FALSE(SanitizeArmStat(std::numeric_limits<double>::quiet_NaN(), 3, value, pulls));
	EXPECT_DOUBLE_EQ(value, 0.0);
	EXPECT_EQ(pulls, 3);
	EXPECT_FALSE(SanitizeArmStat(std::numeric_limits<double>::infinity(), 3, value, pulls));
	EXPECT_DOUBLE_EQ(value, 0.0);
	// A negative pull count used to reach ScoreEpoch's division by the counter.
	EXPECT_FALSE(SanitizeArmStat(10.0, -2, value, pulls));
	EXPECT_EQ(pulls, 0);
	// Absurd magnitudes clamp instead of overflowing the learned table.
	EXPECT_TRUE(SanitizeArmStat(5.0e12, 2000000, value, pulls));
	EXPECT_LE(value, 1.0e9);
	EXPECT_EQ(pulls, 1000000);
}

TEST(BotSettingsTest, ParseBotTickEnvRejectsMalformedValues)
{
	EXPECT_EQ(ParseBotTickEnv("250"), 250);
	EXPECT_EQ(ParseBotTickEnv(nullptr), -1);
	EXPECT_EQ(ParseBotTickEnv(""), -1);
	EXPECT_EQ(ParseBotTickEnv("abc"), -1);
	EXPECT_EQ(ParseBotTickEnv("0"), -1);
	EXPECT_EQ(ParseBotTickEnv("-30"), -1);
	// strtol prefix behaviour is kept for trailing junk, but the result must be positive.
	EXPECT_EQ(ParseBotTickEnv("12x"), 12);
	EXPECT_EQ(ParseBotTickEnv("999999999999999999999"), std::numeric_limits<int>::max());
}

TEST(BotSettingsTest, ParseBotEnvIntClampsAndFallsBack)
{
	EXPECT_EQ(ParseBotEnvInt("7", -1), 7);
	EXPECT_EQ(ParseBotEnvInt("0", -1), 0); // zero is a real value here (hero slot 0)
	EXPECT_EQ(ParseBotEnvInt("-3", -1), -3);
	EXPECT_EQ(ParseBotEnvInt("12x", -1), 12);
	EXPECT_EQ(ParseBotEnvInt(nullptr, 1), 1);
	EXPECT_EQ(ParseBotEnvInt("", 1), 1);
	EXPECT_EQ(ParseBotEnvInt("abc", 1), 1);
	EXPECT_EQ(ParseBotEnvInt("999999999999999999999", -1), std::numeric_limits<int>::max());
	EXPECT_EQ(ParseBotEnvInt("-999999999999999999999", -1), std::numeric_limits<int>::min());
}

} // namespace
TEST(BotSettingsTest, BotMaxLevelFollowsTheGame)
{
	// The depth cap is the game's own: Hellfire runs to the Crypt floor 24 (Cornerstone,
	// Na-Krul); plain Diablo ends at 16 and a deeper target would generate floors that
	// do not exist.
	EXPECT_EQ(BotMaxLevelFor(true), 24);
	EXPECT_EQ(BotMaxLevelFor(false), 16);
}

TEST(BotSettingsTest, SupervisorEssenceArithmetic)
{
	EXPECT_EQ(ClampSupervisorEssence(-5), 0);
	EXPECT_EQ(ClampSupervisorEssence(0), 0);
	EXPECT_EQ(ClampSupervisorEssence(12345), 12345);
	EXPECT_EQ(ClampSupervisorEssence(2000000), 999999);
	EXPECT_TRUE(SupervisorCanAfford(BotSupervisorEssenceStart, BotSupervisorWrathCost));
	EXPECT_FALSE(SupervisorCanAfford(BotSupervisorWrathCost - 1, BotSupervisorWrathCost));
	EXPECT_TRUE(SupervisorCanAfford(BotSupervisorWrathCost, BotSupervisorWrathCost));
	EXPECT_EQ(StreakBonusFor(0), 0);
	EXPECT_EQ(StreakBonusFor(24), 0);
	EXPECT_EQ(StreakBonusFor(25), BotSupervisorEssenceStreakBonus);
	EXPECT_EQ(StreakBonusFor(50), BotSupervisorEssenceStreakBonus);
	EXPECT_EQ(SupervisorBetPayout(BotSupervisorBetStake), BotSupervisorBetStake * BotSupervisorBetMultiplier);
	EXPECT_EQ(SupervisorStandingFor(0), 1);
	EXPECT_EQ(SupervisorStandingFor(2), 1);
	EXPECT_EQ(SupervisorStandingFor(3), 2);
	EXPECT_EQ(SupervisorStandingFor(30), 11);
	EXPECT_TRUE(SupervisorGambleWon(0));
	EXPECT_TRUE(SupervisorGambleWon(BotSupervisorGambleWinChancePercent - 1));
	EXPECT_FALSE(SupervisorGambleWon(BotSupervisorGambleWinChancePercent));
	EXPECT_FALSE(SupervisorGambleWon(-1));
	EXPECT_GT(SupervisorWrathDamageFor(20, 10, 3), SupervisorWrathDamageFor(20, 10, 1));
	EXPECT_GT(SupervisorWrathDamageFor(20, 10, 1), SupervisorWrathDamageFor(10, 10, 1));
	EXPECT_GT(SupervisorWrathDamageFor(10, 10, 1), SupervisorWrathDamageFor(10, 5, 1));
}

} // namespace devilution::bot
