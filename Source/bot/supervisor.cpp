/**
 * @file bot/supervisor.cpp
 *
 * The supervisor game: a small economy layered over the bot for the human watching it.
 * Everything the hero does pays essence into the supervisor's purse - kills, streaks,
 * clean floors, banished uniques, slain story bosses - and the purse is spent on three
 * bargains (a wrath of falling Apocalypse, a gamble on fate's coin, a second wind against
 * the next death)
 * and ridden on automatic bets against unique monsters. The numbers live in settings.h;
 * the events arrive through the engine funnels (kill, damage, death) so no combat source
 * is special-cased, and the chronicle carries the story.
 */
#include "bot/supervisor.h"

#include <algorithm>
#include <cstdlib>

#include <fmt/format.h>

#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "missiles.h"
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

/** @brief Any live, non-minion monster inside the Wrath rectangle (the Apocalypse's +/-8 tiles). */
bool AnyMonsterNearHero()
{
	if (MyPlayer == nullptr)
		return false;
	const WorldTilePosition hero = MyPlayer->position.tile;
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		const Monster &monster = Monsters[ActiveMonsters[i]];
		if (monster.isPlayerMinion() || monster.hitPoints <= 0 || monster.mode == MonsterMode::Death)
			continue;
		const int dx = std::abs(monster.position.tile.x - hero.x);
		const int dy = std::abs(monster.position.tile.y - hero.y);
		if (std::max(dx, dy) <= 8)
			return true;
	}
	return false;
}

/** @brief A 0-99 fate roll from an LCG over the run's own counters (ticks, kills, purse). */
int SupervisorRollPercent()
{
	unsigned seed = static_cast<unsigned>(ticks) * 2654435761u
	    ^ static_cast<unsigned>(kills) * 40503u
	    ^ static_cast<unsigned>(essence) * 65599u
	    ^ static_cast<unsigned>(descents) * 97u;
	seed = seed * 1103515245u + 12345u;
	return static_cast<int>((seed >> 16) % 100);
}

} // namespace

void ResetSupervisorEconomy(int startingEssence)
{
	essence = ClampSupervisorEssence(startingEssence);
	killStreak = 0;
	secondWinds = 0;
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

std::string_view SupervisorFightName()
{
	if (!fightTracked || fightMonsterId < 0 || fightMonsterId >= static_cast<int>(MaxMonsters))
		return {};
	return Monsters[fightMonsterId].name();
}

bool TrySupervisorBargain(int which)
{
	switch (which) {
	case 0: { // Wrath: the Apocalypse rains on every monster near the hero.
		if (!SupervisorCanAfford(essence, BotSupervisorWrathCost)) {
			NoteMoment(fmt::format("Not enough essence for wrath ({} of {})", essence, BotSupervisorWrathCost), UiFlags::ColorRed);
			return false;
		}
		if (MyPlayer == nullptr || MyPlayerIsDead || !AnyMonsterNearHero()) {
			NoteMoment("Wrath finds no monster near the hero", UiFlags::ColorRed);
			return false;
		}
		PayEssence(-BotSupervisorWrathCost);
		const int damage = SupervisorWrathDamageFor(MyPlayer->getCharacterLevel(), currlevel, SupervisorStanding());
		Missile *const wrath = AddMissile(MyPlayer->position.tile, MyPlayer->position.tile, MyPlayer->_pdir, MissileID::Apocalypse, TARGET_MONSTERS, *MyPlayer, damage, 0);
		if (wrath != nullptr)
			wrath->_midam = damage; // AddApocalypse rolled the vanilla dice; this wrath is heavier.
		NoteMoment("Wrath of the supervisor: the sky falls", UiFlags::ColorGold);
		MaybeQuip(HeroSpeech::Die);
		return true;
	}
	case 1: // Gamble: stake essence on fate's coin - no monster, no bot setting, just nerve.
		if (!SupervisorCanAfford(essence, BotSupervisorGambleStake)) {
			NoteMoment(fmt::format("Not enough essence to gamble ({} of {})", essence, BotSupervisorGambleStake), UiFlags::ColorRed);
			return false;
		}
		PayEssence(-BotSupervisorGambleStake);
		if (SupervisorGambleWon(SupervisorRollPercent())) {
			PayEssence(BotSupervisorGamblePayout);
			NoteMoment(fmt::format("Fate smiled: +{} essence", BotSupervisorGamblePayout), UiFlags::ColorWhitegold);
			MaybeQuip(HeroSpeech::Phew);
		} else {
			NoteMoment(fmt::format("Fate is cruel: -{} essence", BotSupervisorGambleStake), UiFlags::ColorRed);
			MaybeQuip(HeroSpeech::Argh);
		}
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
