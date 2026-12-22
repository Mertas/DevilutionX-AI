/**
 * @file bot/supervisor.cpp
 *
 * The supervisor game: a small economy layered over the bot for the human watching it.
 * Everything the hero does pays essence into the supervisor's purse - kills, streaks,
 * clean floors, banished uniques, slain story bosses - and the purse is spent on three
 * bargains (magnet loot vacuum, rage hunting-only, a second wind against the next death)
 * and ridden on automatic bets against unique monsters. The numbers live in settings.h;
 * the events arrive through the engine funnels (kill, damage, death) so no combat source
 * is special-cased, and the chronicle carries the story.
 */
#include "bot/supervisor.h"

#include <fmt/format.h>

#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "monster.h"
#include "player.h"
#include "sound_effect_enums.h"

namespace devilution::bot {
namespace {

/** @brief Minimum gap between two hero quips, so a hot streak does not shout every kill. */
constexpr int SupervisorQuipCooldownTicks = 900;
/** @brief A bet fight dragged past this many ticks is called off, lost. */
constexpr int SupervisorFightTimeoutTicks = 3600;

int lastQuipTick = -1000000;

bool IsDiabloBoss(const Monster &monster)
{
	return monster.type().type == MT_DIABLO;
}

bool IsStoryBoss(const Monster &monster)
{
	return monster.uniqueType == UniqueMonsterType::SkeletonKing
	    || monster.uniqueType == UniqueMonsterType::NaKrul
	    || IsDiabloBoss(monster);
}

/** @brief A monster worth a bet: any unique, story bosses included. */
bool IsBetTarget(const Monster &monster)
{
	return IsStoryBoss(monster) || monster.isUnique();
}

void PayEssence(int amount)
{
	essence = ClampSupervisorEssence(essence + amount);
}

/** @brief The hero says a line, at most once per cooldown window. */
void MaybeQuip(HeroSpeech speech)
{
	if (MyPlayer == nullptr || ticks - lastQuipTick < SupervisorQuipCooldownTicks)
		return;
	lastQuipTick = ticks;
	MyPlayer->Say(speech);
}

void SettleFight(bool heroWon)
{
	if (!fightTracked)
		return;
	fightTracked = false;
	if (heroWon) {
		const int payout = SupervisorBetPayout(fightStake);
		PayEssence(payout);
		NoteMoment(fmt::format("Bet won! +{} essence", payout), UiFlags::ColorWhitegold);
		MaybeQuip(HeroSpeech::OhTooEasy);
	} else {
		NoteMoment(fmt::format("Bet lost (-{} essence)", fightStake), UiFlags::ColorRed);
		MaybeQuip(HeroSpeech::BackToTheGrave);
	}
	fightStake = 0;
}

void StartBetFight(const Monster &monster)
{
	fightTracked = true;
	fightMonsterId = static_cast<int>(monster.getId());
	fightLevel = currlevel;
	fightStartTick = ticks;
	fightStake = BotSupervisorBetStake;
	essence = ClampSupervisorEssence(essence - fightStake);
	PayEssence(BotSupervisorEssenceUniqueFight);
	NoteMoment(fmt::format("Bet placed: {} essence on {} (pays {})", fightStake, monster.name(), SupervisorBetPayout(fightStake)), UiFlags::ColorGold);
	MaybeQuip(HeroSpeech::TimeToDie);
}

} // namespace

void ResetSupervisorEconomy(int startingEssence)
{
	essence = ClampSupervisorEssence(startingEssence);
	killStreak = 0;
	secondWinds = 0;
	rageUntilTick = 0;
	magnetKillsLeft = 0;
	magnetUntilTick = 0;
	secondWindArmed = false;
	fightTracked = false;
	fightMonsterId = 0;
	fightStake = 0;
	fightStartTick = 0;
	fightLevel = 0;
	cleanFloorPaidDescents = -1;
	cleanFloorPaidLevel = -1;
	lastQuipTick = -1000000;
}

int SupervisorStanding()
{
	return SupervisorStandingFor(descents);
}

bool SupervisorRageActive()
{
	return ticks < rageUntilTick;
}

bool SupervisorMagnetActive()
{
	return magnetKillsLeft > 0 && ticks < magnetUntilTick;
}

std::string_view SupervisorFightName()
{
	if (!fightTracked || fightMonsterId < 0 || fightMonsterId >= static_cast<int>(MaxMonsters))
		return {};
	return Monsters[fightMonsterId].name();
}

bool TrySupervisorBargain(int which)
{
	switch (which) {
	case 0: // Magnet: the next kills are looted en route, mid-chase included.
		if (!SupervisorCanAfford(essence, BotSupervisorMagnetCost)) {
			NoteMoment(fmt::format("Not enough essence for the magnet ({} of {})", essence, BotSupervisorMagnetCost), UiFlags::ColorRed);
			return false;
		}
		PayEssence(-BotSupervisorMagnetCost);
		magnetKillsLeft = BotSupervisorMagnetKills;
		magnetUntilTick = ticks + BotSupervisorMagnetWindowTicks;
		NoteMoment("Magnet bargain: loot vacuums to the hero", UiFlags::ColorGold);
		return true;
	case 1: // Rage: the floor passes hold on Clear while it lasts.
		if (!SupervisorCanAfford(essence, BotSupervisorRageCost)) {
			NoteMoment(fmt::format("Not enough essence for rage ({} of {})", essence, BotSupervisorRageCost), UiFlags::ColorRed);
			return false;
		}
		PayEssence(-BotSupervisorRageCost);
		rageUntilTick = ticks + BotSupervisorRageTicks;
		NoteMoment("Rage bargain: the hero hunts monsters only", UiFlags::ColorGold);
		MaybeQuip(HeroSpeech::Die);
		return true;
	case 2: // Second wind: armed until the next death spends it; clicking again refunds.
		if (secondWindArmed) {
			secondWindArmed = false;
			PayEssence(BotSupervisorSecondWindCost);
			NoteMoment("Second wind stood down (essence refunded)", UiFlags::ColorUiSilverDark);
			return true;
		}
		if (!SupervisorCanAfford(essence, BotSupervisorSecondWindCost)) {
			NoteMoment(fmt::format("Not enough essence for a second wind ({} of {})", essence, BotSupervisorSecondWindCost), UiFlags::ColorRed);
			return false;
		}
		PayEssence(-BotSupervisorSecondWindCost);
		secondWindArmed = true;
		secondWinds++;
		NoteMoment("Second wind armed: death will not take the hero this once", UiFlags::ColorWhitegold);
		return true;
	default:
		return false;
	}
}

void OnSupervisorKill(const Monster &monster)
{
	killStreak++;
	if (magnetKillsLeft > 0)
		magnetKillsLeft--;
	const int standing = SupervisorStanding();
	int pay = BotSupervisorEssencePerKill * standing;
	pay += StreakBonusFor(killStreak);
	if (monster.isUnique())
		pay += BotSupervisorEssenceUniqueKill * standing;
	if (IsStoryBoss(monster))
		pay += BotSupervisorEssenceBossKill;
	PayEssence(pay);

	if (fightTracked && static_cast<int>(monster.getId()) == fightMonsterId)
		SettleFight(true);

	if (killStreak > 0 && killStreak % 100 == 0)
		MaybeQuip(HeroSpeech::OhTooEasy);
	else if (killStreak > 0 && killStreak % 25 == 0)
		MaybeQuip(HeroSpeech::Phew);
}

void OnSupervisorDamage(const Monster &monster, int damage)
{
	if (damage <= 0 || monster.isPlayerMinion() || !IsBetTarget(monster))
		return;
	if (fightTracked) {
		if (static_cast<int>(monster.getId()) == fightMonsterId)
			return;
		// A second named boss joined mid-fight: the first bet is called off, lost.
		SettleFight(false);
	}
	if (!SupervisorCanAfford(essence, BotSupervisorBetStake))
		return;
	StartBetFight(monster);
}

void OnSupervisorDeath()
{
	SettleFight(false);
	killStreak = 0;
	PayEssence(-BotSupervisorEssenceDeathFine);
	NoteMoment(fmt::format("The supervisor feels it (-{} essence)", BotSupervisorEssenceDeathFine), UiFlags::ColorRed);
	MaybeQuip(HeroSpeech::Argh);
}

void OnSupervisorCleanFloor()
{
	if (cleanFloorPaidDescents == descents && cleanFloorPaidLevel == currlevel)
		return;
	cleanFloorPaidDescents = descents;
	cleanFloorPaidLevel = currlevel;
	const int pay = BotSupervisorEssenceCleanFloor * SupervisorStanding();
	PayEssence(pay);
	NoteMoment(fmt::format("Floor swept clean! +{} essence", pay), UiFlags::ColorGold);
	MaybeQuip(HeroSpeech::Phew);
}

void UpdateSupervisor()
{
	if (!fightTracked)
		return;
	if (currlevel != fightLevel || fightMonsterId < 0 || fightMonsterId >= static_cast<int>(MaxMonsters)) {
		SettleFight(false);
		return;
	}
	const Monster &boss = Monsters[fightMonsterId];
	if (!IsBetTarget(boss) || boss.isPlayerMinion()) {
		// The slot no longer holds the boss the bet was placed on (despawned, replaced).
		SettleFight(false);
		return;
	}
	if (boss.mode == MonsterMode::Death || boss.hitPoints <= 0) {
		SettleFight(true);
		return;
	}
	if (ticks - fightStartTick > SupervisorFightTimeoutTicks)
		SettleFight(false);
}

} // namespace devilution::bot
