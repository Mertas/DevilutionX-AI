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

#include "levels/gendung.h"

#include "bot/doors.h"
#include "bot/rooms.h"

#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/state.h"
#include "diablo.h"
#include "objects.h"
#include "monster.h"

namespace devilution::bot {

/** @brief Monsters still alive and hittable on this floor (the farm test). */
int LiveMonsterCount()
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
			continue;
		// The hero's own golem is not something to kill: counting it kept the Chamber of Bone from
		// ever looking cleared ("4 alive, 0 near") and the bot waited out the long timeout there.
		if ((monster.flags & MFLAG_GOLEM) != 0)
			continue;
		count++;
	}
	return count;
}

/**
 * @brief Living monsters that stand on the loaded map (the hero's own golem excluded).
 *
 * LiveMonsterCount() counts the whole monster array, and after a level change the monsters of the
 * floor left behind stay active in it: in a side area that made "no monsters left" impossible, so
 * the Chamber of Bone was never considered cleared. dMonster holds the monster that occupies a
 * tile (index + 1, negated while it walks), which is exactly "on this map".
 */
int LiveLevelMonsterCount()
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
			continue;
		if ((monster.flags & MFLAG_GOLEM) != 0)
			continue;
		const auto occupied = [i](Point at) {
			if (at.x < 0 || at.x >= MAXDUNX || at.y < 0 || at.y >= MAXDUNY)
				return false;
			const int value = dMonster[at.x][at.y];
			return value == i + 1 || value == -(i + 1);
		};
		if (!occupied(monster.position.tile) && !occupied(monster.position.future))
			continue;
		count++;
	}
	return count;
}

/**
 * @brief A live unique or boss on the loaded map, ready to be fought.
 *
 * The clear pass is allowed to hand the floor to the loot pass while a few stragglers are left.
 * That shortcut is right for the tenth Fallen behind a wall, and wrong for Zhar the Mad: the
 * hero walked out of floor 8 with nine monsters alive - his library among the rooms nobody had
 * opened - and the quest he ends was never finished. A unique is never a straggler.
 */
bool LiveLevelUniqueMonsterAlive()
{
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
			continue;
		if ((monster.flags & MFLAG_GOLEM) != 0)
			continue;
		if (monster.uniqueType == UniqueMonsterType::None)
			continue;
		const auto occupied = [i](Point at) {
			if (at.x < 0 || at.x >= MAXDUNX || at.y < 0 || at.y >= MAXDUNY)
				return false;
			const int value = dMonster[at.x][at.y];
			return value == i + 1 || value == -(i + 1);
		};
		if (!occupied(monster.position.tile) && !occupied(monster.position.future))
			continue;
		return true;
	}
	return false;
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
		// A monster with a talk message cannot be fought: the engine turns a blow at it into
		// TalktoMonster(), which for Snotspill means handing over whatever quest piece the hero
		// carries. Counting it as a threat froze her next to him - she "swung" (the engine
		// talked), nothing died, and the walk was cancelled every tick.
		if (CanTalkToMonst(monster))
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

/**
 * @brief Nearest live monster within @p radius that the hero can actually go and fight.
 *
 * The walk interrupt used ThreatWithin(), which only counts a monster that is hunting the
 * hero or within four tiles: a room with a sleeper in the far corner was walked past and the
 * floor was left with monsters still standing in it. Reachability is checked here, so a
 * monster sealed behind a wall does not stop the sweep for ever either.
 */
/**
 * @brief Whether the hero is healthy enough to take on the scripted uniques (the Butcher, Leoric).
 *
 * The ban exists so a wounded hero does not feed herself to them. It used to apply below level ten
 * only, which is how a level-18 hero fought the Butcher at two thirds of her health and died: the
 * rule is about the health, not the level. While she is near full she may try; below that she
 * walks away and the floor ends with the unique alive.
 */
bool MayFightForbiddenUnique(const Player &player)
{
	// Two thirds of the health is no margin against the scripted uniques: the Butcher took a
	// full-health hero from six thousand points to forty in a dozen swings and the hit stun
	// never let her take a step, so the potion is the only thing that buys a way out. No potion,
	// no fight - the floor ends with the unique alive and the next visit brings a full belt.
	return player._pHitPoints > player._pMaxHP * 7 / 10 && CountBeltPotions(player) > 0;
}

int ApproachableMonster(const Player &player, int radius)
{
	int best = -1;
	int bestDistance = radius + 1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
			continue;
		if (IsMonsterUnhittable(i) || IsMonsterIgnored(i))
			continue;
		if (IsForbiddenUnique(monster) && !MayFightForbiddenUnique(player))
			continue;
		const int distance = player.position.tile.WalkingDistance(monster.position.tile);
		if (distance > radius || distance >= bestDistance)
			continue;
		if (!WalkReachable(player, monster.position.tile))
			continue;
		best = i;
		bestDistance = distance;
	}
	return best;
}

/** @brief Score the monsters and return the closest one worth attacking (-1 when none). */
/**
 * @brief True when the hero can walk the straight line to @p to without opening or smashing
 *        anything on the way.
 *
 * The raw chase is myopic: StepTowards only tries to shrink the walking distance, and its
 * wall-follow fallback walks into a shut door or a wall pocket just as happily as it walks
 * across an open room. At three tiles that reads in the trace as "the bot chases a monster
 * behind a closed door": the hero paced in front of the door and stepped back every third
 * tick for thousands of ticks. A shut door, a barrel or a wall on the line means the route
 * search (which opens doors) has to take over instead.
 */
static bool OpenLineOfWalk(const Player &player, Point from, Point to)
{
	const int spanX = to.x - from.x;
	const int spanY = to.y - from.y;
	const int steps = (std::abs(spanX) > std::abs(spanY)) ? std::abs(spanX) : std::abs(spanY);
	if (steps == 0)
		return true;
	if (steps > 6)
		return false;
	Point tile = from;
	for (int i = 0; i < steps; i++) {
		const int restX = to.x - tile.x;
		const int restY = to.y - tile.y;
		const Point next { tile.x + ((restX > 0) - (restX < 0)), tile.y + ((restY > 0) - (restY < 0)) };
		if (next == to)
			return true;
		int doorIndex = -1;
		if (GetDoorIndex(next, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed)
			return false;
		if (!InDungeonBounds(next) || !PosOkPlayer(player, next) || !CanStep(player, GetDirection(tile, next)))
			return false;
		tile = next;
	}
	return true;
}

int ChooseTarget(Player *player, Point self, bool escapeRun, bool swept, int &targetDistance)
{
	// Local, never a carried-over global: the old code wrote `target` straight into the
	// bot state, so a tick that found nothing returned last tick's monster - usually the
	// corpse the hero had just killed - and every swing after that went into empty air.
	int target = -1;
	// Fight what is next to the hero before anything else. The trace showed the hero surrounded by
	// four monsters while it kept ordering a chase on one nine tiles away, alternating that order
	// with a side-step around a corner - it never turned to the pack that was hitting it.
	if (!escapeRun) {
		int nearest = -1;
		int nearestDistance = 1 << 20;
		for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
			const Monster &monster = Monsters[i];
			if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
				continue;
			if (!CanMeleeAttack(*player, monster.position.tile))
				continue;
			if (IsForbiddenUnique(monster) && !MayFightForbiddenUnique(*player))
				continue;
			const int distance = self.WalkingDistance(monster.position.tile);
			if (distance < nearestDistance) {
				nearestDistance = distance;
				nearest = i;
			}
		}
		if (nearest >= 0) {
			targetDistance = nearestDistance;
			return nearest;
		}
	}
	// The monster that just shot the hero outranks everything, including the sticky target:
	// a ranged attacker behind a closed door is invisible to the nearest-monster scan (the
	// door tile is not walkable), so the hero used to collect loot while arrows came through
	// the door. The chase walks to the door and opens it - the route treats a shut door as
	// passable and StepTowards() issues the open.
	static int recentAttacker = -1;
	static int recentAttackerTick = 0;
	static int lastHitterSeen = -1;
	const auto liveAttacker = [](int index) {
		return index >= 0 && index < static_cast<int>(MaxMonsters) && activeMonsterFlag[index]
		    && !IsMonsterDead(Monsters[index]) && !CanTalkToMonst(Monsters[index]);
	};
	if (MyPlayerLastAttacker != lastHitterSeen) {
		lastHitterSeen = MyPlayerLastAttacker;
		// A line of archers all shoot, and every hit used to switch the target to the newest
		// shooter: the hero ran along the shooting gallery without ever finishing one - "it
		// gets lost among the shooters". A new attacker is only adopted once the current one
		// is dead or its memory expired; while it lives, its clock is kept fresh.
		const bool keep = liveAttacker(recentAttacker) && ticks - recentAttackerTick < AttackerMemory;
		if (keep) {
			recentAttackerTick = ticks;
		} else if (liveAttacker(lastHitterSeen)) {
			recentAttacker = lastHitterSeen;
			recentAttackerTick = ticks;
			TraceFmt("bot: monster %d hit the hero from (%d,%d), going after it", recentAttacker,
			    Monsters[recentAttacker].position.tile.x, Monsters[recentAttacker].position.tile.y);
		}
	}
	if (!escapeRun && liveAttacker(recentAttacker) && ticks - recentAttackerTick < AttackerMemory) {
		const Monster &shooter = Monsters[recentAttacker];
		if (!IsMonsterUnhittable(recentAttacker) && WalkReachable(*player, shooter.position.tile)) {
			targetDistance = self.WalkingDistance(shooter.position.tile);
			return recentAttacker;
		}
	}
	// Closest living monster within walking reach.
	// Stay on the monster that was hit last: one blow each into a pack kills nobody, which is
	// exactly what the trace showed (a new target every swing, no experience for hours).
	// With the descent already ordered the sticky target must be adjacent too - held at two
	// tiles it kept the hero stepping back and forth behind the pack instead of leaving.
	const bool errandPending = wantTown || wantDescend;
	if (attackedMonster >= 0 && attackedMonster < static_cast<int>(MaxMonsters)) {
		const Monster &sticky = Monsters[attackedMonster];
		if (activeMonsterFlag[attackedMonster] && !IsMonsterDead(sticky) && !CanTalkToMonst(sticky)
		    && !IsMonsterUnhittable(attackedMonster) && !IsMonsterIgnored(attackedMonster)
		    && !(IsForbiddenUnique(sticky) && !MayFightForbiddenUnique(*player))
		    && self.WalkingDistance(sticky.position.tile) <= (errandPending ? 1 : 2)) {
			targetDistance = 1;
			return attackedMonster;
		}
	}
	// Something standing on the tile the hero already faces is hit first: a surrounded hero
	// otherwise kept stepping "round" a monster beside it and never attacked anything.
	const Monster *facingMonster = FindMonsterAtPosition(self + player->_pdir);
	const int facingIndex = facingMonster != nullptr ? static_cast<int>(facingMonster - Monsters) : -1;
	if (facingMonster != nullptr && facingIndex >= 0 && activeMonsterFlag[facingIndex] && !IsMonsterDead(*facingMonster) && !CanTalkToMonst(*facingMonster) && CanMeleeAttack(*player, facingMonster->position.tile)
	    && !(IsForbiddenUnique(*facingMonster) && !MayFightForbiddenUnique(*player))) {
		target = static_cast<int>(facingMonster - Monsters);
	}
	// Each strategy looks at a different radius: explorer ignores distant monsters,
	// rusher skips deep fights, hunter sweeps the whole floor. Once the floor has no work
	// left except the remaining monsters, the radius stops mattering: hunt them everywhere
	// instead of wandering in circles while the last stragglers keep the stairs closed.
	// On the way to the stairs only what stands in the way is worth a fight. Hunting the
	// whole floor with the descent already decided is how the hero ran from one side of a
	// pocket to the other instead of walking around the wall to the steps.
	// The Clear pass walks on the floor map, not on what happens to be visible: every monster the
	// engine keeps on the level has a tile in Monsters[], so there is no reason to sweep blind.
	// The small radius is what the player sees as "circling with nothing to do" - the diagnostics
	// showed 109 monsters alive on the level and near30=0, so every candidate was out of reach.
	const bool huntFloor = !errandPending && floorPhase == FloorPhase::Clear;
	// A hunt target is a promise. With a hundred monsters on a deep floor every tick re-scored
	// them from scratch, the pick flipped whenever two were nearly equidistant, and each flip
	// threw the walkpath away: a level-4 trace read 1803 steps walked and 25 swings landed,
	// the hero walking back and forth between two rooms and hitting nothing. Once a target is
	// chosen it is kept until it dies, becomes unreachable, or the chase runs out of time.
	static constexpr int HuntAnchorTicks = 600;
	static int huntAnchor = -1;
	static int huntAnchorUntil = 0;
	if (huntFloor && target < 0 && huntAnchor >= 0) {
		const Monster &held = Monsters[huntAnchor];
		const bool heldValid = ticks < huntAnchorUntil && activeMonsterFlag[huntAnchor] && !IsMonsterDead(held)
		    && !CanTalkToMonst(held) && (held.flags & MFLAG_GOLEM) == 0 && !IsMonsterIgnored(huntAnchor)
		    && InDungeonBounds(held.position.tile) && !IsTileSolid(held.position.tile)
		    && WalkReachable(*player, held.position.tile);
		if (heldValid)
			return huntAnchor;
		huntAnchor = -1;
	}
	int reach = (swept || huntFloor) ? AttackRadius : (currentArm == 1 ? 6 : (currentArm == 2 ? 12 : AttackRadius));
	// With the descent already ordered the hero fights only what it cannot walk past: a monster
	// in the next tile, or the one that just hit it (that branch above keeps its own reach).
	// Anything further is the "гоняется за мобами" the player called out - the level-4 trace
	// showed the hero crossing half the floor after a Gloom thirty tiles away while an order to
	// go down was pending. Reach 1 leaves only adjacent, attackable monsters in the scan.
	if (errandPending)
		reach = 1;
	targetDistance = (target >= 0) ? 1 : reach + 1;
	const int selfRoom = RoomAt(self);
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
		if (IsForbiddenUnique(monster) && (MyPlayer == nullptr || !MayFightForbiddenUnique(*MyPlayer)))
			continue;
		// A monster standing inside a wall is unhittable: the hero swings at the wall for ever.
		// This is the "attacking air" loop the trace shows as a swing that never lands.
		if (IsTileSolid(position))
			continue;
		if (IsMonsterUnhittable(i))
			continue;                   // its blows never land: do not fight it at all
		// The room the hero stands in comes first: chasing a monster into another room while one
		// is still standing here is exactly the cross-floor ping-pong the player keeps seeing. A
		// monster elsewhere only wins when nothing is left in this room.
		int distance = self.WalkingDistance(position);
		if (selfRoom >= 0 && RoomAt(position) != selfRoom)
			distance += huntFloor ? CrossRoomPenalty : SameRoomPenalty;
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
	if (huntFloor && target >= 0 && targetDistance > 10) {
		static int lastHuntTrace = 0;
		if (ticks - lastHuntTrace >= 150) {
			lastHuntTrace = ticks;
			TraceFmt("floor hunt: %d monsters known on level, target #%d at (%d,%d) d=%d",
			    LiveLevelMonsterCount(), target, Monsters[target].position.tile.x,
			    Monsters[target].position.tile.y, targetDistance);
		}
	}
	if (target >= 0 && !WalkReachable(*player, Monsters[target].position.tile)) {
		IgnoreMonster(target, ticks + 1800);
		target = -1;
	}
	if (escapeRun)
		target = -1;                    // do not stop to fight: the stairs are the way out

	// Remember the pick so the next tick does not throw its walkpath away (see above).
	if (huntFloor && target >= 0) {
		if (huntAnchor != target) {
			huntAnchor = target;
			huntAnchorUntil = ticks + HuntAnchorTicks;
		}
	} else if (target < 0) {
		huntAnchor = -1;
	}

	return target;
}

/** @brief True when the hero's left hand holds a bow: she fights from a distance. */
bool HasBow(const Player &player)
{
	const Item &weapon = player.InvBody[INVLOC_HAND_LEFT];
	return !weapon.isEmpty() && weapon._itype == ItemType::Bow;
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
	if (target >= 0 && self.WalkingDistance(Monsters[target].position.tile) > 1) {
		// A shut door between the hero and the monster is the reason the chase paces along the
		// wall: the route to the room goes the long way round and the door itself is never
		// touched. A door that stands closer to the monster than the hero does is exactly a door
		// on the way, so it is opened before the chase continues.
		Point door {};
		Point doorStand {};
		// One door per errand. FindClosedDoor() answers with the nearest shut door every tick,
		// and as the hero walked the answer flipped between two doors of the same room: the
		// trace showed "act door at (83,36)" / "act door at (79,38)" alternating for hundreds
		// of ticks and neither door opened. The chosen door is kept until it is open, the
		// target changes, the stand tile is taken or the errand runs out of time.
		constexpr int DoorCommitTicks = 900;
		static int doorCommitTarget = -1;
		static Point doorCommitAt {};
		static Point doorCommitStand {};
		static int doorCommitUntil = 0;
		int commitIndex = -1;
		bool doorChosen = false;
		if (doorCommitTarget == target && ticks < doorCommitUntil && GetDoorIndex(doorCommitAt, commitIndex)
		    && PosOkPlayer(*player, doorCommitStand)) {
			door = doorCommitAt;
			doorStand = doorCommitStand;
			doorChosen = true;
		} else if (FindClosedDoor(*player, door, doorStand)
		    && door.WalkingDistance(Monsters[target].position.tile) < self.WalkingDistance(Monsters[target].position.tile)) {
			doorCommitTarget = target;
			doorCommitAt = door;
			doorCommitStand = doorStand;
			doorCommitUntil = ticks + DoorCommitTicks;
			doorChosen = true;
		}
		if (doorChosen) {
			if (self.WalkingDistance(door) <= 1) {
				// ACTION_OPERATE wants the OBJECT INDEX in destParam1, not the tile. Passing x/y made
				// the engine ignore the order, so this branch re-issued it every tick for ever ("the
				// door at (80,86) blocks monster 19" hundreds of times a second with the hero planted
				// next to it) and the door was never actually opened. OperateDoor() does it properly
				// and already carries the "this door will not open" fallback.
				int doorIndex = -1;
				if (GetDoorIndex(door, doorIndex) && OperateDoor(*player, door, doorIndex)) {
					SetOrderDetail("door");
					NoteOrder("door", door);
					lastCombatTick = ticks;
					TraceFmt("bot: the door at (%d,%d) blocks monster %d, opening it", door.x, door.y, target);
				}
				return true;
			}
			if (PathTo(*player, doorStand, false)) {
				SetOrderDetail("door");
				NoteOrder("door", doorStand);
				attackedMonster = target;
				lastCombatTick = ticks;
				return true;
			}
			// The walk to the door stand failed: drop the commitment so the next tick is free to
			// pick again instead of repeating the same impossible errand.
			doorCommitTarget = -1;
		}
	}
	if (target >= 0) {
		// A monster that is mid-step already occupies the tile it is walking to: M_StartWalk()
		// sets position.future and marks dMonster there at once, and DoAttack() resolves the
		// blow through FindMonsterAtPosition(tile + _pdir). Aiming at position.tile therefore
		// swung at the tile the monster had just left - the hero played the swing, hit nothing
		// and stepped after the shadow again. Everything below uses the future tile.
		const Point monsterTile = Monsters[target].position.future;
		const int liveDistance = self.WalkingDistance(monsterTile);
		// An archer fights from a distance. The old code walked her into the pack for every class:
		// the bow was fired only from the tile next to the monster, which is the one place a
		// ranged hero never wants to stand.
		if (liveDistance > 1 && liveDistance <= RangedAttackRange && HasBow(*player)
		    && LineClearMissile(self, monsterTile)) {
			// One order per shot. The engine restarts the draw-and-loose animation whenever a second
			// order lands mid-way, so the arrow never leaves the bow: the old code queued the same
			// shot on every tick and the monster walked through a rain of nothing.
			if (shootTarget == target && ticks - shootTick < 14) {
				lastCombatTick = ticks;
				return true;
			}
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			if (player->position.future != player->position.tile)
				player->Stop();
			SetOrderDetail(Monsters[target].name());
			NoteOrder("shoot", monsterTile);
			player->destAction = ACTION_ATTACK;
			player->destParam1 = monsterTile.x;
			player->destParam2 = monsterTile.y;
			attacksMade++;
			attackedMonster = target;
			shootTarget = target;
			shootTick = ticks;
			lastCombatTick = ticks;
			TraceFmt("bot: shoots monster %d at (%d,%d) from %d tiles", target, monsterTile.x, monsterTile.y, liveDistance);
			return true;
		}
		if (liveDistance <= 1) {
			if (!CanMeleeAttack(*player, monsterTile) && !CanMeleeAttack(*player, Monsters[target].position.tile)) {
				// A wall or a corner sits between the two tiles: the blow would land on the
				// wall and the player would see no monster at all. Let it go instead.
				IgnoreMonster(target, ticks + 600);
				return true;
			}
			// The engine refuses some attacks that look adjacent: a corner between the two
			// tiles, a monster shoved into a wall. Hammering it every tick froze the bot for
			// thousands of ticks in builds 50-60, so count hits that actually land.
			const int targetHits = Monsters[target].hitPoints;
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
				TraceFmt("bot: attacks on monster %d at (%d,%d) never land, giving up", target, monsterTile.x, monsterTile.y);
				StepAway(*player, monsterTile);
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
			const Point playerFuture = player->position.future;
			if (std::abs(playerFuture.x - monsterTile.x) > 1 || std::abs(playerFuture.y - monsterTile.y) > 1) {
				StepTowards(*player, monsterTile);
				return true;
			}
			const Direction attackDirection = GetDirection(playerFuture, monsterTile);
			if (attackDirection == Direction::NoDirection) {
				TraceFmt("bot: monster %d has no direction from the hero (future overlap), stepping aside", target);
				StepAway(*player, monsterTile);
				return true;
			}
			TraceFmt("bot: swing-order self=(%d,%d) fut=(%d,%d) pdir=%d tgt=%d tile=(%d,%d) tfut=(%d,%d) dist=%d mode=%d hp=%d talk=%d hits=%d air=%d",
			    self.x, self.y, playerFuture.x, playerFuture.y, static_cast<int>(player->_pdir),
			    target, monsterTile.x, monsterTile.y, Monsters[target].position.future.x, Monsters[target].position.future.y,
			    liveDistance, static_cast<int>(Monsters[target].mode), Monsters[target].hitPoints,
			    static_cast<int>(Monsters[target].talkMsg), swingsLanded, swingsIntoAir);
			// ACTION_ATTACK aims from position.tile (the engine computes GetDirection(tile,
			// destParam)), so a pending step must land first or the blow is aimed from a tile
			// the hero has not reached yet.
			if (player->position.future != player->position.tile)
				player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			SetOrderDetail(Monsters[target].name());
			NoteOrder("attack", monsterTile);
			player->destAction = ACTION_ATTACK;
			player->destParam1 = monsterTile.x;
			player->destParam2 = monsterTile.y;
			attacksMade++;
			if (swingTarget < 0) {
				// Take one blood sample per swing: the resolution check at the top of
				// Tick() only judges the swing it ordered.
				swingTarget = target;
				swingHitsBefore = targetHits;
				swingAtTick = ticks;
				swingTile = monsterTile;
			}
			attackedMonster = target;
			lastCombatTick = ticks;
			TraceFmt("bot: attack monster %d at (%d,%d)", target, monsterTile.x, monsterTile.y);
			return true;
		}
		// Close in and in the open: walk straight at it. The tie-break shortcut below is for
		// long routes round a wall, and in the open it flipped the step north-south beside a
		// monster that stood two tiles east - the hero danced between (67,32) and (67,33)
		// while the route east was re-planned every other tick.
		if (liveDistance <= 3 && OpenLineOfWalk(*player, self, monsterTile) && StepTowards(*player, monsterTile)) {
			SetOrderDetail(Monsters[target].name());
			NoteOrder("chase-raw", monsterTile);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		// Route first. PathTo keeps the plan it already laid (same goal, 120 ticks) and
		// returns at once while its first step is legal, so the hero follows one route
		// instead of re-deciding the way round a wall on every tick.
		// This used to come after the direction shortcut, and the shortcut hijacked the
		// plan: WalkingDistance() is Chebyshev, so a step straight *away* from the monster
		// along the dominant axis reads as "not further" (max(9, 5) == max(9, 6)) and the
		// guard let it through. The level-2 trace paced (61,62) -> (61,73) -> (61,62) with
		// a monster sitting nine tiles east, never once running the route the router had.
		if (PathTo(*player, monsterTile, false)) {
			SetOrderDetail(Monsters[target].name());
			NoteOrder("chase", monsterTile);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		// No route at all: keep the side of the wall the hero already picked. The two ways
		// round are the same length, so a fresh plan from the next tile breaks the tie the
		// other way and the hero paces in front of the door for thousands of ticks.
		// The step also has to shorten the straight-line walk: with no route to plan
		// against, a step that actually adds distance is a step in the wrong direction.
		if (liveDistance > 3 && chaseTarget == target && lastMovedDir != Direction::NoDirection) {
			const Point step = self + lastMovedDir;
			if (PosOkPlayer(*player, step) && step.ManhattanDistance(monsterTile) < self.ManhattanDistance(monsterTile)
			    && StepTowards(*player, step)) {
				SetOrderDetail(Monsters[target].name());
				NoteOrder("chase-same", step);
				lastCombatTick = ticks;
				return true;
			}
		}
		if (StepTowards(*player, monsterTile)) {
			SetOrderDetail(Monsters[target].name());
			NoteOrder("chase-raw", monsterTile);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		// Before writing it off: a shut door between the hero and the monster stops the route
		// search but not the hero. Open the nearest shut door that brings us closer and try
		// again next tick - the old code ignored the monster and let the sweep send the hero
		// off to pick up coins, then the retry found the same door and the cycle repeated.
		Point door {};
		Point doorStand {};
		if (FindClosedDoor(*player, door, doorStand) && door.WalkingDistance(monsterTile) < self.WalkingDistance(monsterTile) + 2) {
			if (PathTo(*player, doorStand, false)) {
				NoteOrder("door", door);
				lastCombatTick = ticks;
				return true;
			}
		}
		// No path and no door in the way: give up on this one for a while. A full-level BFS
		// already failed inside PathTo, so the monster sits behind a wall pocket.
		IgnoreMonster(target, ticks + 1200);
		TraceFmt("bot: monster %d at (%d,%d) has no path to it, leaving it for a while", target, monsterTile.x, monsterTile.y);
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