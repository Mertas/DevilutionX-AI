/**
 * @file bot/combat.cpp
 *
 * Implementation of the monster counting.
 */
#include "bot/combat.h"

#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/state.h"
#include "diablo.h"
#include "monster.h"

namespace devilution::bot {

/** @brief Monsters still alive and hittable on this floor (the farm test). */
int LiveMonsterCount()
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (activeMonsterFlag[i] && !IsMonsterDead(Monsters[i]) && !CanTalkToMonst(Monsters[i]))
			count++;
	}
	return count;
}

int NearbyMonsters(const Player &player, int radius)
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		const int distance = player.position.tile.WalkingDistance(monster.position.tile);
		// A monster the pathfinder cannot reach
		// reason to stay on the floor: the hero already stopped chasing it for a while.
		if (IsMonsterIgnored(i) && distance > 2)
			continue;
		// A neighbour dozing behind the next wall is not a chase: only a monster that has
		// the hero as its target counts, plus anything near enough to bite regardless.
		const bool hunting = monster.goal == MonsterGoal::Attack && monster.enemy == MyPlayerId;
		// Hunting or not, a monster the hero cannot walk to is not a chase. These used to sit
		// behind a wall inside the radius, hold the descent for the whole timer and then trip
		// the "never made contact" escape, which cut the sweep short on floor after floor.
		if (distance <= 2) {
			count++;
		} else if (hunting && distance <= radius && WalkReachable(player, monster.position.tile)) {
			count++;
		}
	}
	return count;
}

/**
 * @brief Closest living monster within @p radius tiles, or -1.
 *
 * Used to break a walk: a hero who keeps strolling while something is charging her ends
 * up with a knife in the back and a route she never finishes. "Do not walk past monsters"
 * is a rule of the crawl, not a preference of one strategy.
 */
int ThreatWithin(const Player &player, int radius)
{
	int best = -1;
	int bestDistance = radius + 1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		const int distance = player.position.tile.WalkingDistance(monster.position.tile);
		// Sleeping neighbours behind a wall are the exploration code's business, not a
		// reason to abort a route: only a monster that has the hero as its target, or one
		// near enough to bite regardless, is worth breaking step for.
		const bool hunting = monster.goal == MonsterGoal::Attack && monster.enemy == MyPlayerId;
		if (!hunting && distance > 4)
			continue;
		if (distance < bestDistance) {
			bestDistance = distance;
			best = i;
		}
	}
	return best;
}

} // namespace devilution::bot
