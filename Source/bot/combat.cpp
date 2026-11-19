/**
 * @file bot/combat.cpp
 *
 * Implementation of the monster counting.
 */
#include "bot/combat.h"

#include "bot/explore.h"

#include "bot/strategy.h"

#include "utils/log.hpp"

#include "spells.h"

#include "items.h"

#include "bot/trace.h"

#include "bot/objects.h"

#include "bot/doors.h"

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

/** @brief Score the monsters and return the closest one worth attacking (-1 when none). */
int ChooseTarget(Player *player, Point self, bool escapeRun, bool swept, int &targetDistance)
{
	// Local, never a carried-over global: the old code wrote `target` straight into the
	// bot state, so a tick that found nothing returned last tick's monster - usually the
	// corpse the hero had just killed - and every swing after that went into empty air.
	int target = -1;
	// The monster that just shot the hero outranks everything, including the sticky target:
	// a ranged attacker behind a closed door is invisible to the nearest-monster scan (the
	// door tile is not walkable), so the hero used to collect loot while arrows came through
	// the door. The chase walks to the door and opens it - the route treats a shut door as
	// passable and StepTowards() issues the open.
	static int recentAttacker = -1;
	static int recentAttackerTick = 0;
	if (MyPlayerLastAttacker != recentAttacker) {
		recentAttacker = MyPlayerLastAttacker;
		recentAttackerTick = ticks;
		if (recentAttacker >= 0 && recentAttacker < static_cast<int>(MaxMonsters) && activeMonsterFlag[recentAttacker]
		    && !IsMonsterDead(Monsters[recentAttacker])) {
			TraceFmt("bot: monster %d hit the hero from (%d,%d), going after it", recentAttacker,
			    Monsters[recentAttacker].position.tile.x, Monsters[recentAttacker].position.tile.y);
		}
	}
	if (!escapeRun && recentAttacker >= 0 && recentAttacker < static_cast<int>(MaxMonsters) && ticks - recentAttackerTick < AttackerMemory) {
		const Monster &shooter = Monsters[recentAttacker];
		if (activeMonsterFlag[recentAttacker] && !IsMonsterDead(shooter) && !CanTalkToMonst(shooter)
		    && !IsMonsterUnhittable(recentAttacker) && WalkReachable(*player, shooter.position.tile)) {
			targetDistance = self.WalkingDistance(shooter.position.tile);
			return recentAttacker;
		}
	}
	// Closest living monster within walking reach.
	// Stay on the monster that was hit last: one blow each into a pack kills nobody, which is
	// exactly what the trace showed (a new target every swing, no experience for hours).
	if (attackedMonster >= 0 && attackedMonster < static_cast<int>(MaxMonsters)) {
		const Monster &sticky = Monsters[attackedMonster];
		if (activeMonsterFlag[attackedMonster] && !IsMonsterDead(sticky) && !CanTalkToMonst(sticky)
		    && !IsMonsterUnhittable(attackedMonster) && !IsMonsterIgnored(attackedMonster)
		    && !(player->getCharacterLevel() < 10 && IsForbiddenUnique(sticky))
		    && self.WalkingDistance(sticky.position.tile) <= 2) {
			targetDistance = 1;
			return attackedMonster;
		}
	}
	// Something standing on the tile the hero already faces is hit first: a surrounded hero
	// otherwise kept stepping "round" a monster beside it and never attacked anything.
	const Monster *facingMonster = FindMonsterAtPosition(self + player->_pdir);
	const int facingIndex = facingMonster != nullptr ? static_cast<int>(facingMonster - Monsters) : -1;
	if (facingMonster != nullptr && facingIndex >= 0 && activeMonsterFlag[facingIndex] && !IsMonsterDead(*facingMonster) && !CanTalkToMonst(*facingMonster) && CanMeleeAttack(*player, facingMonster->position.tile)
	    && !(player->getCharacterLevel() < 10 && IsForbiddenUnique(*facingMonster))) {
		target = static_cast<int>(facingMonster - Monsters);
	}
	// Each strategy looks at a different radius: explorer ignores distant monsters,
	// rusher skips deep fights, hunter sweeps the whole floor. Once the floor has no work
	// left except the remaining monsters, the radius stops mattering: hunt them everywhere
	// instead of wandering in circles while the last stragglers keep the stairs closed.
	const int reach = swept ? AttackRadius : (currentArm == 1 ? 6 : (currentArm == 2 ? 12 : AttackRadius));
	targetDistance = (target >= 0) ? 1 : reach + 1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		// Where the monster's body is, not where it is walking to: the hit test reads the
		// tile the hero faces, so a target scored by `.future` is scored at a place it may
		// never occupy.
		const Point position = monster.position.tile;
		if (!InDungeonBounds(position))
			continue;
		// A talkable monster is not a melee target: DoAttack() returns before the hit for it
		// (CanTalkToMonst), so the hero swung at it for ever while nothing happened.
		if (CanTalkToMonst(monster))
			continue;
		// Do not pick a fight with the Butcher or Leoric before level 10.
		if (MyPlayer != nullptr && MyPlayer->getCharacterLevel() < 10 && IsForbiddenUnique(monster))
			continue;
		// A monster standing inside a wall is unhittable: the hero swings at the wall for ever.
		// This is the "attacking air" loop the trace shows as a swing that never lands.
		if (IsTileSolid(position))
			continue;
		if (IsMonsterUnhittable(i))
			continue;                   // its blows never land: do not fight it at all
		const int distance = self.WalkingDistance(position);
		// Adjacent behind a wall is not an attackable target: the blow would land on the wall
		// and the player sees no monster there at all. Only skip the "through the wall" cases;
		// a real adjacent monster still gets fought.
		if (distance <= 1 && !CanMeleeAttack(*player, position))
			continue;
		// Do not filter monsters that are mid-step: two monsters pacing around the hero were
		// skipped every tick, so the bot wandered off instead of finishing the fight, and they
		// followed it around the floor. The walkpath clear before each swing (plus the
		// NoDirection/overlap guards) is what keeps the blows from going into the air.
		// A monster that is running away (Fallen Ones do this constantly) is a treadmill:
		// chasing it produced the "lost in the dungeon" pacing around the same few tiles
		// while loot and chests waited. Let it go unless it is already in reach.
		if (monster.goal == MonsterGoal::Retreat && distance > 2)
			continue;
		// "Ignored" is a walking decision, not a fighting one: a monster written off across
		// the floor still gets attacked when it closes to melee range. Ignoring a whole
		// crowd during a breakout otherwise left the hero standing still while it was eaten.
		if (IsMonsterIgnored(i) && distance > 2)
			continue;
		// A monster sharing the hero's tile cannot be attacked from here: the engine has no
		// direction to face and the swing goes into the air. Step aside first (below).
		if (distance == 0)
			continue;
		if (distance < targetDistance) {
			targetDistance = distance;
			target = i;
		}
	}
	// A monster sealed behind a wall is not a target: chasing it only produces routes that
	// cannot arrive (the old behaviour paced in front of closed doors for thousands of
	// ticks). Doors and barrels are passable for this test, so a monster behind a shut door
	// or a stack of barrels is still fair game: the route opens/smashes them.
	if (target >= 0 && !WalkReachable(*player, Monsters[target].position.tile)) {
		IgnoreMonster(target, ticks + 1800);
		target = -1;
	}
	if (escapeRun)
		target = -1;                    // do not stop to fight: the stairs are the way out

	return target;
}

/** @brief Swing at an adjacent monster, or walk up to a far one, guarding against empty swings. */
bool AttackOrApproach(Player *player, Point self, int target, int targetDistance)
{
	// The target can die between ChooseTarget() and this call (a trap, a stray blow, another
	// monster killing it). Swinging at the corpse is exactly the "attacks never land" loop
	// the engine log shows, so re-check the slot here as well.
	if (target >= 0 && (target >= static_cast<int>(MaxMonsters) || !activeMonsterFlag[target] || IsMonsterDead(Monsters[target])))
		return false;
	// The action is already ordered: re-ordering it every tick restarted the swing animation
	// and the hit frame never arrived (7000 orders, no kills). Trust the engine to play the
	// swing out; the mode check is deliberately narrow because PM_ATTACK lingers on its own.
	if (player->destAction == ACTION_ATTACKMON || player->destAction == ACTION_ATTACK)
		return true;
	if (target >= 0) {
		const Point position = Monsters[target].position.tile;
		if (targetDistance <= 1) {
			if (!CanMeleeAttack(*player, position)) {
				// A wall or a corner sits between the two tiles: the blow would land on the
				// wall and the player would see no monster at all. Let it go instead.
				IgnoreMonster(target, ticks + 600);
				return true;
			}
			// Swing only when the monster really is on the tile the hero will face.
			// DoAttack() resolves the blow through FindMonsterAtPosition(tile + _pdir), so a
			// swing that misses is one where the monster stepped off the facing tile between
			// the order and the hit frame: the visible "hits into nowhere", where the
			// animation played and nothing was hit.
			// The engine's ACTION_ATTACKMON computes the facing itself from the monster's
			// position; the old pre-check ("is it exactly on the tile the hero faces") used
			// position.tile, so any monster mid-step - every fleeing Fallen One - failed the
			// test and the hero kept "stepping round" it for hours without one blow. Let the
			// engine swing; the loop guard below gives up if the blows really never land.
			{
				// The engine refuses some attacks that look adjacent: a corner between the two
				// tiles, a monster shoved into a wall. Hammering it every tick froze the bot for
				// thousands of ticks in builds 50-60, so count hits that actually land.
				const int targetHits = Monsters[target].hitPoints;
				// A monster that keeps moving is not a monster whose blows "never land": the swing
				// resolves on the tile the hero faced at the hit frame, and a sidestepping target
				// leaves it. Counting those as air swings wrote off healthy monsters ("attacks
				// only some of them") and the give-up path then stepped away from the fight.
				const Point targetTile = Monsters[target].position.tile;
				if (loopMonster != target || loopMonsterHits != targetHits || loopMonsterTile != targetTile) {
					loopMonster = target;
					loopMonsterHits = targetHits;
					loopMonsterTile = targetTile;
					loopSince = ticks;
				} else if (ticks - loopSince > AttackLoopTicks) {
					// The blows really never land (inside a wall, a corner the engine cannot
					// connect through). Ban it for a long while and step away, or the hero
					// stands there swinging at empty air for ever.
					MarkUnhittable(target, ticks + 6000);
					IgnoreMonster(target, ticks + 6000);
					loopMonster = -1;
					attackedMonster = -1;
					swingTarget = -1;
					Log("bot: attacks on monster {} at ({}, {}) never land, giving up", target, position.x, position.y);
					StepAway(*player, position);
					return true;
				}
				// Adjacent: same effect as clicking on the monster.
				// Mid-swing the engine is already playing this blow out, and it clears
				// destAction as soon as the frame is consumed at the end of _pmode.
				// Re-issuing on every tick restarted the animation before its hit frame,
				// which is what made the hero swing at empty floor over and over.
				if (player->_pmode == PM_ATTACK && attackedMonster == target) {
					lastCombatTick = ticks;
					return true;
				}
				// The engine's ACTION_ATTACKMON turns the hero with
				// GetDirection(player.position.future, monster.position.future). If the two
				// future tiles coincide (a monster stepping onto the hero, or the hero onto
				// it) that direction is NoDirection: the swing goes into the air at best and
				// StartAttack() with an invalid facing is not safe. Step aside instead.
				// The engine's attack check uses the *future* tiles and only fires within one
				// step; ordering a blow at a target that walked two tiles away made CheckNewPath
				// turn the order into a walk, and the bot kept re-ordering it (the "swing never
				// landed" burst before the crash). Re-verify the live distance before every blow.
				const Point playerFuture = player->position.future;
				const Point monsterFuture = Monsters[target].position.future;
				const int nowDistance = self.WalkingDistance(Monsters[target].position.tile);
				if (nowDistance > 1 || std::abs(playerFuture.x - monsterFuture.x) > 1 || std::abs(playerFuture.y - monsterFuture.y) > 1) {
					StepTowards(*player, Monsters[target].position.tile);
					return true;
				}
				const Direction attackDirection = GetDirection(playerFuture, monsterFuture);
				if (attackDirection == Direction::NoDirection) {
					TraceFmt("bot: monster %d has no direction from the hero (future overlap), stepping aside", target);
					StepAway(*player, Monsters[target].position.future);
					return true;
				}
				TraceFmt("bot: swing-order self=(%d,%d) fut=(%d,%d) pdir=%d tgt=%d tile=(%d,%d) tfut=(%d,%d) dist=%d mode=%d hp=%d talk=%d hits=%d air=%d",
				    self.x, self.y, player->position.future.x, player->position.future.y, static_cast<int>(player->_pdir),
				    target, position.x, position.y, Monsters[target].position.future.x, Monsters[target].position.future.y,
				    targetDistance, static_cast<int>(Monsters[target].mode), Monsters[target].hitPoints,
				    static_cast<int>(Monsters[target].talkMsg), swingsLanded, swingsIntoAir);
				// The engine picks the swing direction from position.future, not position.tile
				// (player.cpp, ACTION_ATTACKMON: GetDirection(player.position.future, ...)).
				// While a step is pending future is the tile the hero is stepping onto, so the
				// blow is aimed from a tile the hero is not standing on yet and lands on
				// nothing: the trace showed 241 swings at one monster with no damage while
				// future != tile. Stop() lands the pending step, which puts future back on
				// tile, and also clears the stale walkpath the old comment warned about.
				if (player->position.future != player->position.tile)
					player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
				NoteOrder("attack", position);
				player->destAction = ACTION_ATTACK;
				player->destParam1 = position.x;
				player->destParam2 = position.y;
				attacksMade++;
				if (swingTarget < 0) {
					// Take one blood sample per swing: the resolution check at the top of
					// Tick() only judges the swing it ordered.
					swingTarget = target;
					swingHitsBefore = targetHits;
					swingAtTick = ticks;
					swingTile = position;
				}
				attackedMonster = target;
				lastCombatTick = ticks;
				Log("bot: attack monster {} at ({}, {})", target, position.x, position.y);
				return true;
			}
		}
		// Keep the side of the wall the hero already picked. The two ways round are the
		// same length, so a fresh plan from the next tile breaks the tie the other way and
		// the hero paces in front of the door for thousands of ticks.
		if (chaseTarget == target && lastMovedDir != Direction::NoDirection) {
			const Point step = self + lastMovedDir;
			if (PosOkPlayer(*player, step) && step.WalkingDistance(position) <= self.WalkingDistance(position)
			    && StepTowards(*player, step)) {
				NoteOrder("chase-same", step);
				lastCombatTick = ticks;
				return true;
			}
		}
		// Far away: let the engine pathfinder route the whole way there.
		if (PathTo(*player, position, false)) {
			NoteOrder("chase", position);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		if (StepTowards(*player, position)) {
			NoteOrder("chase-raw", position);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		// No straight-line step gets closer: give up on this one for a while. A full-level
		// BFS already failed inside PathTo, so the monster sits behind a shut door or a wall
		// pocket. Retrying every 200 ticks made the hero pace the same four tiles for
		// thousands of ticks; a long timeout lets exploration find the way in instead.
		IgnoreMonster(target, ticks + 1200);
		Log("bot: monster {} at ({}, {}) has no path to it, leaving it for a while", target, position.x, position.y);
	}

	return false;
}

/**
 * @brief True when a melee blow from the hero can actually land on @p target.
 *
 * Adjacent by coordinates is not the same as hittable: a monster in the room behind a wall
 * can be one tile away diagonally, and the hero then swings into the wall while the player
 * sees no monster at all ("swinging at air with no monsters nearby"). This applies the
 * engine's corner rule for the attack direction (the destination tile is occupied by the
 * monster itself, so only the corner geometry matters).
 */
bool CanMeleeAttack(const Player &player, Point target)
{
	const Point from = player.position.tile;
	const Direction dir = GetDirection(from, target);
	if (dir == Direction::NoDirection || from + dir != target)
		return false;
	if (dir == Direction::East && IsTileSolid(from + Direction::SouthEast))
		return false;
	if (dir == Direction::West && IsTileSolid(from + Direction::SouthWest))
		return false;
	return true;
}

/** @brief Run for it: walk to the reachable tile that is furthest from the nearest monster.
 *  Used when the hero is badly hurt with nothing left in the belt
 *  health keeps trading blows and dies, and a death costs the whole floor. */
bool FleeStep(Player &player)
{
	const Point from = player.position.tile;
	int threat = -1;
	int threatDistance = 21;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		const int distance = from.WalkingDistance(monster.position.tile);
		if (distance < threatDistance) {
			threatDistance = distance;
			threat = i;
		}
	}
	if (threat < 0)
		return false;
	const Point danger = Monsters[threat].position.tile;
	const int stepX = from.x > danger.x ? 9 : (from.x < danger.x ? -9 : 0);
	const int stepY = from.y > danger.y ? 9 : (from.y < danger.y ? -9 : 0);
	const Point corner {
		std::clamp(from.x + stepX, 1, MAXDUNX - 2),
		std::clamp(from.y + stepY, 1, MAXDUNY - 2),
	};
	// The far corner itself is usually a wall: widen the search until a tile is both
	// walkable and clearly further from the monster than where the hero stands now.
	for (int ring = 0; ring <= 10; ring++) {
		for (int dy = -ring; dy <= ring; dy++) {
			for (int dx = -ring; dx <= ring; dx++) {
				if (std::max(std::abs(dx), std::abs(dy)) != ring)
					continue;
				const Point tile { corner.x + dx, corner.y + dy };
				if (tile.x <= 0 || tile.y <= 0 || tile.x >= MAXDUNX - 1 || tile.y >= MAXDUNY - 1)
					continue;
				if (tile.WalkingDistance(danger) <= threatDistance + 3)
					continue;
				if (PathTo(player, tile, false))
					return true;
			}
		}
	}
	return false;
}

/** @brief A monster standing on the hero's own tile cannot be hit: step aside first. */
bool StepOffOwnTile(Player *player, Point self)
{
	// A monster sharing the hero's tile: step aside so it becomes a normal adjacent target.
	// Swinging at it from the same tile has no direction to face and only feeds the "air".
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		if (monster.position.tile != self)
			continue;
		TraceFmt("bot: monster %d is standing on the hero's tile, stepping aside", i);
		if (StepAway(*player, self))
			return true;
		// No free tile around: the hero is boxed in by the pack. Falling through (instead of
		// returning every tick) lets her attack the adjacent monsters anyway; standing frozen
		// in the overlap was the "does nothing" state.
	}

	return false;
}

} // namespace devilution::bot
