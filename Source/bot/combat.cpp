/**
 * @file bot/combat.cpp
 *
 * Implementation of the monster counting.
 */
#include "bot/combat.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

#include "bot/explore.h"
#include "bot/items.h"

#include "bot/strategy.h"
#include "bot/level.h"

#include "utils/log.hpp"

#include "spells.h"

#include "items.h"

#include "bot/trace.h"

#include "bot/objects.h"

#include "multi.h"

#include "levels/gendung.h"

#include "bot/doors.h"
#include "bot/rooms.h"

#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "diablo.h"
#include "objects.h"
#include "monster.h"
#include "player.h"

#include "itemdat.h"
#include "missiles.h"

namespace devilution::bot {

// Defined further down with the spell planning. ChooseTarget() asks the same two questions
// while it picks: a caster has to hold its target from casting distance exactly like the
// archer holds hers from arrow distance.
static bool MageReady(const Player &player);
static bool MageReaches(const Player &player, const Monster &monster, Point self);
static bool MageCanHurt(const Player &player, const Monster &monster);
static bool IsMageClass(const Player &player);

namespace {

/**
 * @brief Target memory that must not survive a new game.
 *
 * These used to be function statics inside ChooseTarget()/AttackOrApproach(), which made
 * them unreachable from ResetRunState(): after a restart the new world reused the same
 * monster indices, so a stale hunt anchor or door commitment was read as a different
 * monster for the rest of its clock. At file scope ResetCombatMemory() can clear them.
 */
int recentAttacker = -1;
int recentAttackerTick = 0;
int lastHitterSeen = -1;
int huntAnchor = -1;
int huntAnchorUntil = 0;
int doorCommitTarget = -1;
Point doorCommitAt {};
Point doorCommitStand {};
int doorCommitUntil = 0;
int standTarget = -1;
int standLogged = -1;
Point standSpot {};
int standUntil = 0;

} // namespace

void ResetCombatMemory()
{
	recentAttacker = -1;
	recentAttackerTick = 0;
	lastHitterSeen = -1;
	huntAnchor = -1;
	huntAnchorUntil = 0;
	doorCommitTarget = -1;
	doorCommitAt = {};
	doorCommitStand = {};
	doorCommitUntil = 0;
	standTarget = -1;
	standLogged = -1;
	standSpot = {};
	standUntil = 0;
}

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
		if (monster.isPlayerMinion())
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
		if (monster.isPlayerMinion())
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
		if (monster.isPlayerMinion())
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
		if (monster.isPlayerMinion())
			continue; // the hero's own golem is not a threat standing next to her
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
		if (monster.isPlayerMinion())
			continue; // the hero's own golem never breaks a walk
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
		if (monster.isPlayerMinion())
			continue;
		if (IsMonsterUnhittable(i))
			continue;
		const int distance = player.position.tile.WalkingDistance(monster.position.tile);
		// An ignore is a walking decision, not a fighting one: a monster written off while it
		// stood behind a shut door still has to be met when it walks up to the hero. Skipping
		// the whole entry let a pack the router had given up on eat her in melee range.
		if (IsMonsterIgnored(i) && distance > 2)
			continue;
		if (IsForbiddenUnique(monster) && !MayFightForbiddenUnique(player))
			continue;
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

bool ArrowPathClear(Point from, Point to); // defined below; ChooseTarget needs the sticky-target test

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
			if (monster.isPlayerMinion())
				continue; // never swing at the hero's own golem standing in reach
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
	const auto liveAttacker = [](int index) {
		return index >= 0 && index < static_cast<int>(MaxMonsters) && activeMonsterFlag[index]
		    && !IsMonsterDead(Monsters[index]) && !CanTalkToMonst(Monsters[index]) && !Monsters[index].isPlayerMinion();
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
	const bool errandPending = wantTown || wantDescend || manualOrder != ManualOrder::None;
	// An archer fights from up to eighteen tiles out, so a two-tile leash re-picked a target every
	// tick: the level-1 trace read shots at #31, #11, #64 and #22 within a few seconds, and every
	// pick restarted the draw - the hero took one step, loosed nothing, turned to the next one and
	// stepped back. Hold the monster she is already shooting at for as long as the line to it is
	// clean; the adjacent scan above still puts a monster in her face first.
	// A spell reaches as far as an arrow for target keeping: a caster that re-picks every tick
	// takes one step, loses the lock and restarts the cast - the archer's old disease.
	const bool shootsFromRange = HasBow(*player) || MageReady(*player);
	// A hero whose only weapon is the book cannot punch its way past a warded body: a monster
	// no school gets through is a wall to walk around, not a target to close on.
	// A Sorcerer without a bow is a book fighter whatever the book holds: a hero who cannot
	// swing and has no attack spell must not walk into the pack as if he could. The same flag
	// then keeps every body no school can hurt out of the target scan.
	const bool bookOnly = !HasBow(*player) && (MageReady(*player) || IsMageClass(*player));
	const int stickyReach = errandPending ? 1 : (shootsFromRange ? RangedMaxRange : 2);
	if (attackedMonster >= 0 && attackedMonster < static_cast<int>(MaxMonsters)) {
		const Monster &sticky = Monsters[attackedMonster];
		if (activeMonsterFlag[attackedMonster] && !IsMonsterDead(sticky) && !CanTalkToMonst(sticky) && !sticky.isPlayerMinion()
		    && !IsMonsterUnhittable(attackedMonster) && !IsMonsterIgnored(attackedMonster)
		    && !(IsForbiddenUnique(sticky) && !MayFightForbiddenUnique(*player))
		    && self.WalkingDistance(sticky.position.tile) <= stickyReach
		    && (!shootsFromRange || errandPending || ArrowPathClear(self, sticky.position.future)
	        || MageReaches(*player, sticky, self))) {
			targetDistance = 1;
			return attackedMonster;
		}
	}
	// Something standing on the tile the hero already faces is hit first: a surrounded hero
	// otherwise kept stepping "round" a monster beside it and never attacked anything.
	const Monster *facingMonster = FindMonsterAtPosition(self + player->_pdir);
	const int facingIndex = facingMonster != nullptr ? static_cast<int>(facingMonster - Monsters) : -1;
	if (facingMonster != nullptr && facingIndex >= 0 && activeMonsterFlag[facingIndex] && !IsMonsterDead(*facingMonster) && !CanTalkToMonst(*facingMonster) && !facingMonster->isPlayerMinion() && CanMeleeAttack(*player, facingMonster->position.tile)
	    && !(IsForbiddenUnique(*facingMonster) && !MayFightForbiddenUnique(*player))
	    && (!bookOnly || MageCanHurt(*player, *facingMonster))) {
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
	// Arena: the floor is a closed hall whose portal opens only when the last monster dies,
	// so a pending errand must not switch the hunt off - that is what left the hero wandering
	// the cleared rooms with two stragglers alive. Elsewhere the errand keeps its priority.
	const bool huntFloor = (gbArenaMode || !errandPending) && floorPhase == FloorPhase::Clear;
	// A hunt target is a promise. With a hundred monsters on a deep floor every tick re-scored
	// them from scratch, the pick flipped whenever two were nearly equidistant, and each flip
	// threw the walkpath away: a level-4 trace read 1803 steps walked and 25 swings landed,
	// the hero walking back and forth between two rooms and hitting nothing. Once a target is
	// chosen it is kept until it dies, becomes unreachable, or the chase runs out of time.
	static constexpr int HuntAnchorTicks = 600;
	if (huntFloor && target < 0 && huntAnchor >= 0) {
		const Monster &held = Monsters[huntAnchor];
		const bool heldValid = ticks < huntAnchorUntil && activeMonsterFlag[huntAnchor] && !IsMonsterDead(held)
		    && !CanTalkToMonst(held) && !held.isPlayerMinion() && !IsMonsterIgnored(huntAnchor)
		    && InDungeonBounds(held.position.tile) && !IsTileSolid(held.position.tile)
		    && WalkReachable(*player, held.position.tile);
		if (heldValid)
			return huntAnchor;
		huntAnchor = -1;
	}
	// The clear pass is a hunt of the whole floor, not a sweep of the next forty tiles: with no
	// errand pending every living monster is a target wherever it stands. The radius was a leash
	// against crossing half the floor after one Gloom, but the errand case below already cuts the
	// reach to one tile - and inside a hall the forty-tile cut is what left the hero walking off
	// to the loot while the last body stood forty-two tiles out and the way down stayed shut.
	int reach = huntFloor ? 100000 : (swept ? BotAttackRadius() : (currentArm == 1 ? 6 : (currentArm == 2 ? 12 : BotAttackRadius())));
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
		if (monster.isPlayerMinion())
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
			distance += huntFloor ? HuntOtherRoomPenalty : OtherRoomPenalty;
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
		// The book is the only weapon: a body whose wards stop every school is a fight the
		// hero can neither win (no melee) nor open, so it is skipped instead of approached.
		if (bookOnly && !MageCanHurt(*player, monster))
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
	// A monster the router cannot reach right now is written off, but only for a few seconds:
	// the reach field is today's map, and a door opening or a pack stepping out of a room makes
	// the same monster walkable again. Half a minute of ignore emptied a floor of targets one
	// tick at a time - seventeen alive, eleven ignored, nothing left to chase - and the hero
	// paced rooms the sweep had already walked.
	if (target >= 0 && !WalkReachable(*player, Monsters[target].position.tile)) {
		IgnoreMonster(target, ticks + 300);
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

/**
 * @brief Pixels an arrow covers per tick, mirroring what AddArrow() gives the missile.
 *
 * Arrows leave the bow at 32 pixels a tick. A Rogue's fly one pixel faster per four character
 * levels, the Warrior and Bard one per eight, and the Hellfire speed affixes stack on top. The bot
 * needs the real number: a tick of lead is a whole tile of ground for a monster that is walking.
 */
int ArrowVelocityInPixels(const Player &player)
{
	int av = 32;
	if (player._pClass == HeroClass::Rogue)
		av += (player.getCharacterLevel() - 1) / 4;
	else if (player._pClass == HeroClass::Warrior || player._pClass == HeroClass::Bard)
		av += (player.getCharacterLevel() - 1) / 8;
	if (gbIsHellfire) {
		if (HasAnyOf(player._pIFlags, ItemSpecialEffect::QuickAttack))
			av += 1;
		if (HasAnyOf(player._pIFlags, ItemSpecialEffect::FastAttack))
			av += 2;
		if (HasAnyOf(player._pIFlags, ItemSpecialEffect::FasterAttack))
			av += 4;
		if (HasAnyOf(player._pIFlags, ItemSpecialEffect::FastestAttack))
			av += 8;
	}
	return av;
}

/**
 * @brief The engine's own chance to hit for this shot, in percent.
 *
 * Mirrors MonsterMHit() in missiles.cpp: the arrow roll is the hero's ranged to-hit minus the
 * monster's armour, and then a distance penalty of dist*dist/2. That last term is what makes a
 * long shot worthless: the roll is clamped to 5..95, so ten tiles out (-50) leaves a Rogue barely
 * above the floor no matter how good her bow is, while the same monster at four tiles (-8) is a
 * real target. The bot has to know this before it empties the quiver down a corridor.
 *
 * @p dist is the number of tiles the missile crosses, which is what the engine counts into
 * Missile::_midist - one per tile, so the flight time in ticks is the honest estimate.
 */
int ArrowHitChance(const Player &player, const Monster &monster, int dist)
{
	int hper = player.GetRangedPiercingToHit();
	hper -= player.CalculateArmorPierce(monster.armorClass, false);
	hper -= (dist * dist) / 2;
	return std::clamp(hper, 5, 95);
}

namespace {
/// 1.0 in the 16.16 fixed point the engine stores its normalised vectors in.
constexpr int FixedOne = 65536;

/// An arrow that has not stood on its target tile by now never will: 256 ticks of life, and a
/// target 18 tiles out is 26 ticks of flight.
constexpr int MaxArrowFlightTicks = 48;

/**
 * @brief Screen-space heading of the tile delta @p delta, halved vertically like worldToNormalScreen().
 *
 * The screen projection is the rotation the engine uses for movement: a tile step along x costs 32
 * pixels on the horizontal axis and 16 on the vertical, and the vertical component of the unit
 * vector is divided by two again on its way to the missile. Both halves matter for the speed, so
 * both are reproduced here.
 */
void ArrowHeading(int deltaX, int deltaY, int &horizontal, int &vertical)
{
	const int screenX = deltaY - deltaX;
	const int screenY = -(deltaY + deltaX);
	// Displacement::normalized() works in float, so the result matches only if this does too.
	const float length = std::sqrt(static_cast<float>(screenX * screenX + screenY * screenY));
	if (length < 1.0F) {
		horizontal = 0;
		vertical = 0;
		return;
	}
	horizontal = static_cast<int>(static_cast<float>(screenX * FixedOne) / length);
	vertical = static_cast<int>(static_cast<float>(screenY * FixedOne) / length) / 2;
}

/// screenToMissile(): the tile offset the travelled pixels round to.
Displacement ArrowTileOffset(int pixelX, int pixelY)
{
	const int numeratorX = 2 * pixelY + pixelX;
	const int numeratorY = 2 * pixelY - pixelX;
	return Displacement {
		(numeratorX >= 0 ? numeratorX + 32 : numeratorX - 32) / 64,
		(numeratorY >= 0 ? numeratorY + 32 : numeratorY - 32) / 64,
	};
}
} // namespace

/**
 * @brief Ticks an arrow loosed at @p to spends in the air before it stands on that tile.
 *
 * This replays the engine's own arithmetic rather than approximating it, because the shape of the
 * flight is not the shape of the line. UpdateMissileVelocity() normalises the heading in screen
 * space, halves the vertical component and scales it by the arrow speed; UpdateMissilePos() then
 * adds that velocity to the travelled vector every tick and rounds the result back into a tile with
 * screenToMissile(). Two things come out of that:
 *
 *  - the tile speed is a constant 32/sqrt(2) pixels a tick, so a tile costs sqrt(2) ticks whether it
 *    is walked along an axis or diagonally - a closed form like sqrt(2 * (dx*dx + dy*dy)) agrees to
 *    within a tick, but a tick is a whole tile of lead;
 *  - the rounding makes the arrow land on a given tile one tick early or late depending on where
 *    that tile falls in the sequence of rounded offsets, and that shift is not a function of the
 *    distance in any simple way. Measured against the engine: 6 tiles along an axis is reached on
 *    tick 8, 6 tiles diagonally on tick 10, (7,3) on tick 11, (5,2) on tick 7.
 *
 * Hence the loop. It also handles the speed affix: RandomArrowVelocity rolls a fresh 16..47 range
 * every shot, so with that affix the caller does not lead at all.
 */
int ArrowFlightTicks(Point from, Point to, bool *blocked = nullptr, bool *reached = nullptr)
{
	if (blocked != nullptr)
		*blocked = false;
	if (reached != nullptr)
		*reached = false;
	if (from == to)
		return 0;
	// The flight is not the line between two tiles. MoveMissile() walks the projectile in pixels,
	// rounds the travelled offset back into a tile every tick and tests that tile - and the tiles
	// the step skipped over - with IsMissileBlockedByTile(). Replaying that is the only honest
	// answer: the old sampler looked only at the tiles a straight line crosses, so a pillar one
	// pixel off the line read as clear (shots died on it) and a gap between two pillars read as
	// blocked (good shots were never taken).
	const MissileTrace trace = TraceMissileTiles(from, to, MissileID::Arrow, ArrowVelocityInPixels(*MyPlayer), to);
	if (blocked != nullptr)
		*blocked = trace.blocked;
	if (reached != nullptr)
		*reached = trace.reached;
	return trace.ticks > 0 ? trace.ticks : 1;
}


/**
 * @brief True when an arrow loosed from @p from can reach @p to without hitting the level.
 *
 * UpdateMissileVelocity() sends the arrow along the straight isometric screen line to its target, and
 * that transform is linear, so the line the arrow visits in tile space is the straight segment from
 * the archer to the target - not merely the eight-way ray of GetDirection(). Sampling that segment
 * and asking IsMissileBlockedByTile() mirrors what the missile itself tests on every tile it enters:
 * walls (dPiece) as well as the columns, braziers and doors (dObject) that LineClearMissile() ignored.
 * The target tile is skipped - it is where the arrow is meant to end, not an obstacle on the way.
 */
void TraceArrowLine(Point from, Point to)
{
	if (from == to)
		return;
	bool blocked = false;
	bool reached = false;
	const int flight = ArrowFlightTicks(from, to, &blocked, &reached);
	const int velocity = ArrowVelocityInPixels(*MyPlayer);
	int horizontal = 0;
	int vertical = 0;
	ArrowHeading(from.x - to.x, from.y - to.y, horizontal, vertical);
	const int velocityX = horizontal * velocity;
	const int velocityY = vertical * velocity;
	int travelledX = 0;
	int travelledY = 0;
	std::string walls;
	std::string objects;
	for (int ticks = 1; ticks <= MaxArrowFlightTicks; ticks++) {
		travelledX += velocityX;
		travelledY += velocityY;
		const Point tile = from + ArrowTileOffset(travelledX >> 16, travelledY >> 16);
		if (TileHasAny(tile, TileProperties::BlockMissile)) {
			walls += " (" + std::to_string(tile.x) + "," + std::to_string(tile.y) + ")";
		}
		const Object *object = FindObjectAtPosition(tile);
		if (object != nullptr) {
			objects += " (" + std::to_string(tile.x) + "," + std::to_string(tile.y) + ")type="
			    + std::to_string(static_cast<int>(object->_otype))
			    + (object->_oMissFlag ? " pass" : " stop");
		}
		if (tile == to)
			break;
	}
	TraceFmt("bot: arrow path (%d,%d)->(%d,%d): %d ticks, arrived=%d, walls:%s, objects:%s", from.x, from.y,
	    to.x, to.y, flight, reached ? 1 : 0, walls.empty() ? " none" : walls.c_str(),
	    objects.empty() ? " none" : objects.c_str());
}

bool ArrowPathClear(Point from, Point to)
{
	if (from == to)
		return true;
	// The walk below knew only the tiles a straight line in tile coordinates crosses, and the
	// pillars of a grate stand on the floor beside that line: the sampler grazed a pillar corner
	// and vetoed a shot the arrow itself would have flown between the bars. Ask the flight
	// instead - same projection, same speed, same per-tile test the engine resolves the missile
	// with - so "clear" here means "the arrow gets there" and nothing else.
	bool blocked = false;
	ArrowFlightTicks(from, to, &blocked);
	return !blocked;
}

/**
 * @brief The tile @p monster will stand on when an arrow loosed now gets there.
 *
 * position.future is already one step ahead of the monster, but a long shot stays in the air for
 * many steps, and a monster that keeps walking meets the arrow two or three tiles further on. The
 * walk animation says how far: numberOfFrames frames per tile, so the ticks left in the step in
 * progress plus every whole step after it turn into tiles. A monster that is not walking is fed its
 * future tile unchanged, which is exact.
 */
Point LeadMonsterTile(const Monster &monster, int flightTicks)
{
	Point predicted = monster.position.future;
	if (!IsMonsterModeMove(monster.mode) || flightTicks <= 0)
		return predicted;
	// The step in progress runs from the tile the monster still stands on to position.future, and that
	// is the one true heading. monster.direction is only the facing: a monster that turns to look at
	// the hero while it keeps sliding towards its old goal would be led sideways by it.
	Direction step = Direction::NoDirection;
	if (monster.position.future != monster.position.tile)
		step = GetDirection(monster.position.tile, monster.position.future);
	if (step == Direction::NoDirection)
		step = monster.direction;
	if (step == Direction::NoDirection)
		return predicted;
	const int frames = monster.animInfo.numberOfFrames;
	const int ticksPerFrame = std::max(1, static_cast<int>(monster.animInfo.ticksPerFrame));
	if (frames <= 0)
		return predicted;

	// Ticks left before the step in progress ends, then whole tiles at the same pace.
	int remaining = (frames - static_cast<int>(monster.animInfo.currentFrame)) * ticksPerFrame
	    - static_cast<int>(monster.animInfo.tickCounterOfCurrentFrame);
	if (remaining < 0)
		remaining = 0;
	const int ticksPerTile = frames * ticksPerFrame;
	int tilesAhead = 0;
	if (flightTicks > remaining && ticksPerTile > 0)
		tilesAhead = 1 + (flightTicks - remaining) / ticksPerTile;

	Point tile = predicted;
	for (int i = 0; i < tilesAhead; i++) {
		const Point next = tile + step;
		// A wall ahead ends the walk; the monster will be standing in front of it.
		if (!InDungeonBounds(next) || TileHasAny(next, TileProperties::Solid))
			break;
		tile = next;
	}
	return tile;
}

/**
 * @brief The nearest living monster whose tile the arrow crosses on its way to @p to.
 *
 * CheckMissileCol() stops a missile on the first monster it reaches, so an arrow aimed past the
 * front rank is resolved on that rank instead: the level-1 trace read fifteen shots in a row at a
 * monster ten tiles out whose hit points never moved, while the pack in between took every arrow.
 * Firing at the body on the line is the shot the engine was going to resolve anyway - it lands,
 * the kill counts, and the miss verdict then reads the hit points of the monster that was really
 * shot at.
 */
int FirstMonsterOnArrowLine(Point from, Point to, int skip)
{
	const int dx = to.x - from.x;
	const int dy = to.y - from.y;
	const int steps = 5 * (std::abs(dx) + std::abs(dy));
	if (steps <= 0)
		return -1;
	for (int i = 1; i < steps; i++) {
		const Point tile { from.x + (dx * i) / steps, from.y + (dy * i) / steps };
		if (tile == from || tile == to || !InDungeonBounds(tile))
			continue;
		const int value = dMonster[tile.x][tile.y];
		if (value == 0)
			continue;
		const int index = std::abs(value) - 1;
		if (index < 0 || index >= static_cast<int>(MaxMonsters) || index == skip)
			continue;
		const Monster &monster = Monsters[index];
		if (!activeMonsterFlag[index] || IsMonsterDead(monster) || CanTalkToMonst(monster))
			continue;
		return index;
	}
	return -1;
}

/** @brief Swing at an adjacent monster, or walk up to a far one, guarding against empty swings. */
/**
 * @brief Plan the arrow shot at @p monster from @p self.
 *
 * One place answers "would this shot land, and is it worth the draw": the walking code asks it
 * about monsters the melee chooser never names, and AttackOrApproach asks it about the target it
 * is about to shoot, so the two can never disagree and leave the hero frozen between a step and
 * a refused draw.
 */
ArrowShot PlanArrowShot(const Player &player, const Monster &monster, Point self)
{
	ArrowShot shot;
	const Point monsterTile = monster.position.future;
	const int liveDistance = self.WalkingDistance(monsterTile);
	shot.aimTile = monsterTile;
	if (liveDistance < 1)
		return shot;
	int flightTicks = ArrowFlightTicks(self, monsterTile);
	Point aimTile = LeadMonsterTile(monster, flightTicks);
	// The lead tile sits further out than the monster stands now, so the arrow is in the air a
	// little longer than the first guess assumed, and that extra time buys a little more lead. The
	// two estimates settle on each other in two or three passes; a monster that is not walking is
	// aimed at exactly, so the loop is skipped for it.
	if (HasAnyOf(player._pIFlags, ItemSpecialEffect::RandomArrowVelocity)) {
		// The affix rolls a new arrow speed for every shot, so there is no flight time to lead
		// with: aiming at the tile the monster is stepping into is the best bet left.
		aimTile = monsterTile;
		flightTicks = ArrowFlightTicks(self, aimTile);
	} else {
		for (int pass = 0; pass < 3 && aimTile != monsterTile; pass++) {
			const int aimTicks = ArrowFlightTicks(self, aimTile);
			if (aimTicks == flightTicks)
				break;
			flightTicks = aimTicks;
			aimTile = LeadMonsterTile(monster, flightTicks);
		}
	}
	// Leading is a bet on where the monster walks. When the bet breaks the line - the monster is
	// walking into a corner, or the lead tile sits behind a wall - the tile it stands on right now
	// is the honest target: it may stop or turn before the arrow lands, so this one still hits.
	bool leadBlocked = false;
	ArrowFlightTicks(self, aimTile, &leadBlocked);
	bool standingBlocked = false;
	ArrowFlightTicks(self, monsterTile, &standingBlocked);
	if (leadBlocked && !standingBlocked)
		aimTile = monsterTile;
	bool blocked = false;
	bool reached = false;
	const int aimFlightTicks = ArrowFlightTicks(self, aimTile, &blocked, &reached);
	// The roll the engine will make, worked out before the bow is drawn: one tick of flight is
	// one tile of distance, which is exactly the dist MonsterMHit() charges dist*dist/2 for.
	const int shotChance = ArrowHitChance(player, monster, aimFlightTicks);
	// A monster already on top of her is still a shot, not a swing: the bow is the whole
	// ranged build and staving at a body inside arm's reach trades a ninety-percent arrow
	// for a fraction of the damage. KeepAwayDistance is the same rule one step out: inside
	// it the draw is taken at whatever the roll gives instead of walking the last tiles
	// into the pack to make the roll prettier.
	// blocked/reached are the flight's own verdict: ArrowFlightTicks() walks the same
	// projection and the same tile test the engine kills the missile with, so a second,
	// coarser path test here only re-litigated the pillars and threw away good shots.
	shot.aimTile = aimTile;
	shot.flightTicks = aimFlightTicks;
	shot.chance = shotChance;
	shot.blocked = blocked;
	shot.reached = reached;
	shot.canShoot = liveDistance >= 1 && HasBow(player) && !blocked && reached && aimFlightTicks > 0
	    && aimTile.WalkingDistance(self) <= RangedMaxRange
	    && (shotChance >= MinShotChance || liveDistance <= KeepAwayDistance);
	return shot;
}

// ---- The mage layer -----------------------------------------------------------------
// A hero who carries attack spells in memory (the episode hero config hands the Sorcerer a
// book of them) fires them instead of arrows. The school is picked by the damage it puts into
// this particular target - the monster's own resistance table throws out what cannot hurt it -
// the flight to the monster is traced with the very test the arrows use, and the cast is
// ordered through the engine's own queuedSpell -> ACTION_SPELLMON path, so the animation,
// the mana cost and the damage roll stay the engine's business.

/**
 * @brief How a school's damage reaches the body.
 * @details The book is not only bolts. The wave rolls along the floor, the walls are raised on
 *     the line, the ring burns around the caster and the rain falls on the whole square, and
 *     each of them needs a different question asked before the cast is worth its mana.
 */
enum class MageShape {
	Missile, ///< @brief a projectile flies all the way to the aim tile
	Line,    ///< @brief nothing flies: the fire, the beam or the wave is raised along the line
	Self,    ///< @brief centred on the caster: only the ring around him decides what burns
	Rain,    ///< @brief falls on the square around the caster: no aim and no line
};

struct MageSchool {
	SpellID spell;
	MissileID missile;
	DamageType element; ///< @brief what the monster's resistance table is asked about
	int velocityCap;    ///< @brief cap of the 16 + 2 * level speed, 0 for the beam, negative for a fixed speed
	int range;          ///< @brief furthest tile the school opens fire from
	MageShape shape = MageShape::Missile; ///< @brief where the damage lands, see above
};

// Every school is scored and the strongest one is cast, so Fireball beats Firebolt and Chain
// Lightning beats plain Lightning; a school the target is immune to never enters the score at
// all, and a resistant one enters it at half damage - the monster's table decides, not this list.
static constexpr MageSchool MageSchools[] = {
	// Bolts: something flies to the body, and the whole flight has to be clear.
	{ SpellID::ChainLightning, MissileID::ChainLightning, DamageType::Lightning, 0, 8 },
	{ SpellID::Lightning, MissileID::Lightning, DamageType::Lightning, 0, 8 },
	{ SpellID::Fireball, MissileID::Fireball, DamageType::Fire, 34, 7 },
	{ SpellID::Firebolt, MissileID::Firebolt, DamageType::Fire, 47, 7 },
	{ SpellID::HolyBolt, MissileID::HolyBolt, DamageType::Physical, 47, 8 },
	{ SpellID::BloodStar, MissileID::BloodStar, DamageType::Magic, 0, 8 },
	// The charged bolt is a lightning missile even though it burns like fire: the engine's own
	// missile table (misdat.tsv) types it Lightning, and its volley is what the spell is for.
	{ SpellID::ChargedBolt, MissileID::ChargedBolt, DamageType::Lightning, -8, 7 },
	// The elemental and the guardian summon a body of their own to fight from, so pricing
	// a summoned ally as damage landing here now would value a hundred-mana spell like a fireball.
	// They are not shots: the summoning spells keep out of the table and fight as bodies.
	// The wall is not a flying missile: it is raised on the aim tile and burns the body that
	// stands in it, and the trace is still the only question that matters here - is there a
	// clear line to that tile. The engine grows the flames itself (AddWallControl).
	{ SpellID::FireWall, MissileID::FireWall, DamageType::Fire, 0, 7, MageShape::Line },
	{ SpellID::LightningWall, MissileID::LightningWall, DamageType::Lightning, 0, 7, MageShape::Line },
	// The wave: a broad front of fire that runs along the floor away from the caster, so it is
	// cast down the line and hits whatever is caught on it - the engine's own FlameWaveControl.
	{ SpellID::FlameWave, MissileID::FlameWave, DamageType::Fire, -16, 8, MageShape::Line },
	// The inferno is a short cone of fire in front of the caster: the same line, a shorter one.
	{ SpellID::Inferno, MissileID::Inferno, DamageType::Fire, 0, 3, MageShape::Line },
	// The ring burns where the body already stands: no flight to wait for, no line to trace.
	// Radius 2 keeps the caster out of arm's length; the ring of fire reaches seven tiles.
	{ SpellID::RingOfFire, MissileID::RingOfFire, DamageType::Fire, 0, 7, MageShape::Self },
	{ SpellID::Nova, MissileID::Nova, DamageType::Lightning, 0, 2, MageShape::Self },
	{ SpellID::Immolation, MissileID::Immolation, DamageType::Fire, 0, 2, MageShape::Self },
	// The rain falls on the whole square around the caster and asks for no aim at all; its
	// booms are physical, the only spell in the book the fire ward does not answer.
	{ SpellID::Apocalypse, MissileID::ApocalypseBoom, DamageType::Physical, 0, 8, MageShape::Rain },
};

struct MageShot {
	bool canCast = false;
	SpellID spell = SpellID::Null;
	Point aimTile {};
	int level = 0;
	int mana = 0;
	int damage = 0;
	int ticks = 0;
};

static bool MageKnows(const Player &player, SpellID spell)
{
	// The engine numbers the bits from spell - 1 (GetSpellBitmask), not from the enum.
	const uint64_t bit = GetSpellBitmask(spell);
	return (player._pMemSpells & bit) != 0 && player.GetSpellLevel(spell) > 0;
}

/** @brief Whether the hero fights with spells at all.
 *  A bow in hand wins over the spellbook: the archer build was there first, and a monster that
 *  walks into arrow range must not turn its next shot into a slow cast. The mage is the hero
 *  with an attack spell and no bow to fall back on. */
static bool MageReady(const Player &player)
{
	if (HasBow(player))
		return false;
	for (const MageSchool &school : MageSchools) {
		if (MageKnows(player, school.spell))
			return true;
	}
	return false;
}

/**
 * @brief True when the book holds an attack spell the shooter's table prices.
 *
 * The point is that this reads the same table as MageReady (MageSchools). There used to be a
 * copy of the list here, and it fell behind every school added to the shooter: a Sorcerer with
 * Flame Wave, Chain Lightning or Blood Star was "no caster" to the shopping code, so Adria sold
 * him nothing blue, nothing went onto the belt, and the first dry fight left him standing with
 * mana 0, belt 0 and order=idle.
 */
bool KnowsAttackSpell(const Player &player)
{
	for (const MageSchool &school : MageSchools) {
		if (MageKnows(player, school.spell))
			return true;
	}
	return false;
}

static int MageVelocity(const MageSchool &school, int level)
{
	if (school.velocityCap < 0)
		return -school.velocityCap; // a fixed-speed missile (the charged bolt): the book cannot hurry it
	if (school.velocityCap == 0)
		return 32; // no flying missile at all (the lightning beam, the fire wall): only the line it is cast along matters
	int boost = 2 * level;
	if (boost > school.velocityCap)
		boost = school.velocityCap;
	return 16 + boost;
}

/** @brief Missiles one cast looses: the charged bolt fires a volley, every other school one. */
static int MageBolts(SpellID spell, int level)
{
	// CastSpell() looses the book's missile and then, for the charged bolt, (level / 2) + 3
	// more - see spells.cpp. Counting the volley keeps its rank honest against the fireball.
	if (spell == SpellID::ChargedBolt)
		return (level / 2) + 4;
	return 1;
}

/**
 * @brief Plans one school's cast at @p monster from @p self.
 * @param needMana False when the question is only "would the missile reach", asked while
 *                 picking targets: a dry mage still sees the monster, it just cannot burn it.
 */
static MageShot PlanMageShot(const Player &player, const Monster &monster, Point self, const MageSchool &school, bool needMana)
{
	MageShot shot;
	shot.spell = school.spell;
	shot.level = player.GetSpellLevel(school.spell);
	if (shot.level <= 0)
		return shot;
	// The monster's own resistance table, not a list kept in the bot: an element its body
	// shrugs off never leaves the book. This is the fireball that used to be thrown into a
	// fire-immune demon, and it is also what hides that demon from the target scan below
	// (MageReaches asks the same question, so a body no school can hurt is no target at all).
	if (monster.isImmune(school.missile, school.element))
		return shot;
	const Point aim = monster.position.future;
	int dx = aim.x - self.x;
	int dy = aim.y - self.y;
	if (dx < 0)
		dx = -dx;
	if (dy < 0)
		dy = -dy;
	if ((dx > dy ? dx : dy) > school.range)
		return shot;
	shot.mana = GetManaAmount(player, school.spell);
	if (shot.mana <= 0 || (needMana && shot.mana > player._pMana))
		return shot;
	// Where the damage lands decides what the test is. A missile must fly the whole way, so
	// its flight is traced; a wall, a beam, the wave or the inferno is raised along the line
	// and only the line is asked; a ring or the rain is centred on the caster and there is no
	// line at all - a body behind a pillar still burns in a fire that falls on it from above.
	const bool onLine = school.shape == MageShape::Missile || school.shape == MageShape::Line;
	MissileTrace trace {};
	if (onLine) {
		trace = TraceMissileTiles(self, aim, school.missile, MageVelocity(school, shot.level), aim);
		if (!trace.reached || trace.blocked)
			return shot;
	}
	const DamageRange damage = GetDamageAmt(school.spell, shot.level);
	// One cast is one missile for every school but the charged bolt, whose volley is one cast:
	// rank the whole volley, or a four-bolt spell looks weaker than a single fireball.
	shot.damage = (damage.min + damage.max) * MageBolts(school.spell, shot.level);
	// A resistant body takes half; the ranking must see the number the engine will apply,
	// otherwise the book keeps choosing fire into a fire-warded monster the moment the fire
	// rung is nominally the stronger one.
	if (monster.isResistant(school.missile, school.element))
		shot.damage /= 2;
	shot.aimTile = aim;
	shot.ticks = onLine ? trace.ticks : 0;
	shot.canCast = true;
	return shot;
}

/** @brief Whether any school could put its missile on @p monster from @p self, mana aside. */
static bool MageReaches(const Player &player, const Monster &monster, Point self)
{
	for (const MageSchool &school : MageSchools) {
		if (MageKnows(player, school.spell) && PlanMageShot(player, monster, self, school, false).canCast)
			return true;
	}
	return false;
}

/**
 * @brief Whether any known school gets through @p monster's wards at all.
 * @details The cheap half of MageReaches: no line trace, no mana, just the monster's own
 *     resistance table against the book. ChooseTarget() asks it before it commits to a body.
 */
static bool MageCanHurt(const Player &player, const Monster &monster)
{
	for (const MageSchool &school : MageSchools) {
		if (MageKnows(player, school.spell) && !monster.isImmune(school.missile, school.element))
			return true;
	}
	return false;
}

/** @brief The class that never swings a staff: the spellbook is the only weapon. */
static bool IsMageClass(const Player &player)
{
	return player._pClass == HeroClass::Sorcerer;
}

/**
 * @brief True when no attack spell in the book can be paid for from the current pool.
 *
 * A dying pool is not the same thing as dry hands, so the cheapest known school decides: as
 * long as one of them fits the mana bar the mage keeps casting. The belt is the caller's
 * business - a blue flask still in the pack is a reason to fight on, not to leave.
 */
bool MageOutOfMana(const Player &player)
{
	if (!IsMageClass(player) || !MageReady(player))
		return false;
	for (const MageSchool &school : MageSchools) {
		if (!MageKnows(player, school.spell))
			continue;
		const int cost = GetManaAmount(player, school.spell);
		if (cost > 0 && cost <= player._pMana)
			return false;
	}
	return true;
}

/** @brief Whether the book itself can open the door home right now, mana included. */
bool MageCanCastTownPortal(const Player &player)
{
	if (!MageKnows(player, SpellID::TownPortal))
		return false;
	const int cost = GetManaAmount(player, SpellID::TownPortal);
	return cost > 0 && cost <= player._pMana;
}

/** @brief Casts the book's town portal where the hero stands; the stair order walks him in. */
bool MageCastTownPortal(Player &player)
{
	if (!MageCanCastTownPortal(player))
		return false;
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	player.queuedSpell.spellId = SpellID::TownPortal;
	player.queuedSpell.spellType = SpellType::Spell;
	player.queuedSpell.spellFrom = 0;
	player.queuedSpell.spellLevel = player.GetSpellLevel(SpellID::TownPortal);
	player.destAction = ACTION_SPELL;
	player.destParam1 = player.position.tile.x;
	player.destParam2 = player.position.tile.y;
	player.destParam3 = player.queuedSpell.spellLevel;
	return true;
}

/** @brief Orders the best-ranked spell at @p target. False when none is worth or able to fly. */
static bool MageAttack(Player *player, Point self, int target)
{
	if (!MageReady(*player))
		return false;
	if (player->destAction == ACTION_SPELLMON)
		return true; // the engine is playing the cast out; re-ordering restarts its frames
	MageShot best;
	int bestScore = -1;
	const int hp = Monsters[target].hitPoints;
	for (const MageSchool &school : MageSchools) {
		if (!MageKnows(*player, school.spell))
			continue;
		const MageShot shot = PlanMageShot(*player, Monsters[target], self, school, true);
		if (!shot.canCast)
			continue;
		// The strongest cast that fits the pool wins, with one exception: when even the
		// cheapest rung is certain to kill - its lowest roll covers the life the monster
		// has left - that cast is the best one, because it ends the fight and keeps the
		// big spell for the next body. Mana breaks ties; the unaffordable rungs already
		// fell out in the plan.
		const DamageRange roll = GetDamageAmt(school.spell, shot.level);
		const bool warded = Monsters[target].isResistant(school.missile, school.element);
		const int bolts = MageBolts(school.spell, shot.level);
		const int floorDamage = warded ? (roll.min / 2) * bolts : roll.min * bolts;
		// A volley scatters around the aim tile, and a wall, a wave, a ring or the rain burns
		// an area the body may walk off before it lands twice: none of them promises the kill
		// a single missile does, so only a bolt flown to the tile counts as a certain one.
		const bool singleMissile = bolts == 1 && school.shape == MageShape::Missile;
		const int score = singleMissile && floorDamage >= hp ? 1 << 20 : shot.damage;
		if (score > bestScore || (score == bestScore && shot.mana < best.mana)) {
			best = shot;
			bestScore = score;
		}
	}
	if (!best.canCast) {
		// A dry caster is not finished yet: one flask buys the next shot, while a hero
		// with no weapon in hand and no mana is only walking in to die. The gulp costs a
		// tick and the next tick plans the shot again.
		if (player->_pMaxMana > 0 && player->_pMana * 100 < player->_pMaxMana * BotManaPercent() && DrinkManaPotion(*player))
			return true;
		return false;
	}
	// A spell is not loosed in the middle of a step either. The engine draws the caster from the
	// tile he is stepping into until the step ends, and the next walk snaps him back - the same
	// blink the bow had (see the archer below, "the bot teleports"). Play the step out first and
	// the cast goes off from the tile he really stands on.
	if (FinishStep(*player))
		return true;
	player->Stop();
	TraceFmt("bot: mage casts spell %d at monster %d from (%d,%d) aim (%d,%d) %d ticks, lvl %d, mana %d/%d, dmg %d",
	    static_cast<int>(best.spell), target, self.x, self.y, best.aimTile.x, best.aimTile.y, best.ticks, best.level,
	    best.mana, player->_pMana, best.damage / 2);
	player->queuedSpell.spellId = best.spell;
	player->queuedSpell.spellType = SpellType::Spell;
	player->queuedSpell.spellFrom = 0;
	player->queuedSpell.spellLevel = best.level;
	player->_pRSpell = best.spell;
	player->_pRSplType = SpellType::Spell;
	player->destAction = ACTION_SPELLMON;
	player->destParam1 = target;
	// A cast is the mage's attack: the progress watchdog and the quiet counter must see the
	// fight he is in, or a winning exchange reads as idling and the errand layer walks off.
	attacksMade++;
	spellsCast++;
	lastCombatTick = ticks;
	return true;
}
/**
 * @brief The nearest monster a clean, worthwhile arrow reaches from @p self, or -1.
 *
 * The hero walks to loot, to a quest and to the stairs with a bow in hand and used to pass shot
 * after shot: the fight code was only asked about monsters inside DefenseRadius, so anything
 * farther was "not a job" and the archer walked past it into melee. This is the question the
 * walking code asks instead: not "is it close", but "would the arrow land from here".
 */
int ShootableMonster(const Player &player, Point self, int radius, int &distance)
{
	distance = 0;
	if (!HasBow(player) && !MageReady(player))
		return -1;
	int best = -1;
	int bestDistance = radius + 1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || monster.isInvalid || IsMonsterDead(monster))
			continue;
		if ((monster.hitPoints >> 6) <= 0)
			continue;
		if (CanTalkToMonst(monster))
			continue;               // the engine turns a shot at it into a conversation
		if (monster.isPlayerMinion())
			continue; // a shot at the hero's own golem is not a shot at the pack
		if (IsMonsterIgnored(i) || IsMonsterUnhittable(i))
			continue;
		const int walk = self.WalkingDistance(monster.position.future);
		if (walk < 1 || walk > radius || walk >= bestDistance)
			continue;
		if (!PlanArrowShot(player, monster, self).canShoot && !MageReaches(player, monster, self))
			continue;
		best = i;
		bestDistance = walk;
	}
	if (best < 0)
		return -1;
	distance = bestDistance;
	return best;
}

/**
 * @brief Whether the hero can put a blow or an arrow into @p monster from @p self right now.
 *
 * The door errand asks this before it lets a monster break the door order. A body on the far
 * side of a wall corner or a shut door cannot be hit from where the hero stands - and, since a
 * blow or an arrow needs the same line, it cannot hit her either. Counting it as "already on
 * top of her" is what froze the level-2 run: the trace read door (47,86), chase (49,86),
 * hold-range (49,86) over and over while the door that led to the monster stayed shut.
 */
static bool CanHitFromHere(const Player &player, Point self, int monster)
{
	if (monster < 0 || monster >= static_cast<int>(MaxMonsters))
		return false;
	const Monster &target = Monsters[monster];
	if (CanMeleeAttack(player, target.position.future) || CanMeleeAttack(player, target.position.tile))
		return true;
	if (!HasBow(player) && !MageReady(player))
		return false;
	return PlanArrowShot(player, target, self).canShoot || MageReaches(player, target, self);
}

bool AttackOrApproach(Player *player, Point self, int target, int targetDistance)
{
	// The target can die between ChooseTarget() and this call (a trap, a stray blow, another
	// monster killing it). Swinging at the corpse is exactly the "attacks never land" loop
	// the engine log shows, so re-check the slot here as well.
	if (target >= 0 && (target >= static_cast<int>(MaxMonsters) || Monsters[target].isPlayerMinion() || !activeMonsterFlag[target] || IsMonsterDead(Monsters[target])))
		return false;
	// The action is already ordered: re-ordering it every tick restarted the swing animation
	// and the hit frame never arrived (7000 orders, no kills). Trust the engine to play the
	// swing out; the mode check is deliberately narrow because PM_ATTACK lingers on its own.
	if (player->destAction == ACTION_ATTACKMON || player->destAction == ACTION_ATTACK)
		return true;
	// The spell is this hero's ranged build: the cast goes out before the arrow logic is
	// even asked, because a mage has no bow and PlanArrowShot could only answer "no".
	if (target >= 0 && MageAttack(player, self, target))
		return true;
	// The Sorcerer never trades blows: the staff stays on his back. Once the pool cannot pay for
	// a single school and the belt is out of blue flasks there is nothing left to fight with -
	// the book's portal (or a scroll) opens the way home and the stair order walks him through.
	if (target >= 0 && currlevel > 0 && MageOutOfMana(*player) && CountManaPotions(*player) == 0) {
		static int lastDryTrace = -100000;
		if (ticks - lastDryTrace >= 120) {
			lastDryTrace = ticks;
			TraceFmt("bot: mage dry (mana %d/%d, no flasks) - leaving the fight", player->_pMana, player->_pMaxMana);
		}
		GoTown(*player, "out of mana");
		return true;
	}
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
		// The door is the way to the target, not a reason to stop fighting. A different monster
		// already on top of her is hit first: the door is still there after the fight, the hit
		// points spent on the handle are not. The trace showed doors opened while the pack stood
		// two tiles away - the chooser was committed to a monster behind that door, so the door
		// errand ran tick after tick with the pack swinging at her back. Anything fightable inside
		// three tiles answers first; a monster *behind* the door is not reachable, so the case
		// this branch was written for still opens the door.
		static bool doorDeferBusy = false;
		static int doorDeferTraceTick = 0;
		if (doorChosen && !doorDeferBusy) {
			const int onShoulder = ApproachableMonster(*player, 3);
			// A monster the hero cannot reach with a blow or an arrow from here is not on top
			// of her: it may be the one waiting on the far side of this very door, with the
			// wall between the two tiles. Deferring to it restarted the chase order every
			// tick while the next tick dropped the door order again.
			if (onShoulder >= 0 && onShoulder != target && CanHitFromHere(*player, self, onShoulder)) {
				const int nearDistance = self.WalkingDistance(Monsters[onShoulder].position.tile);
				if (ticks - doorDeferTraceTick >= 120) {
					doorDeferTraceTick = ticks;
					TraceFmt("bot: door at (%d,%d) waits, monster %d is %d tiles away", door.x, door.y, onShoulder, nearDistance);
				}
				doorDeferBusy = true;
				const bool acted = AttackOrApproach(player, self, onShoulder, nearDistance);
				doorDeferBusy = false;
				return acted;
			}
			// The door stays first only when nobody within three tiles can be hit from here.
			// Say so once in a while: this is the branch that ends the door/chase/hold-range
			// carousel, and without a line in the trace it is invisible.
			static int doorSkipTraceTick = 0;
			if (doorChosen && onShoulder >= 0 && onShoulder != target && ticks - doorSkipTraceTick >= 120) {
				doorSkipTraceTick = ticks;
				TraceFmt("bot: door at (%d,%d) goes first, monster %d at %d tiles cannot be hit from (%d,%d)",
				    door.x, door.y, onShoulder, self.WalkingDistance(Monsters[onShoulder].position.tile), self.x, self.y);
			}
		}
		// Bodies on her: the door waits, whatever the chooser thinks. This is the "in a crowd
		// she suddenly goes to open a door" report - the committed monster stood behind a door,
		// the pack on her back was not "approachable" by the defer rule above, and the errand
		// walked her to the handle. A door is not worth a swing in the back.
		// Only a monster that can actually be hit from where the hero stands vetoes the door.
		// ThreatWithin() counted a body behind a wall corner too, and the level-2 trace froze
		// in front of the handle at (47,86): the Burning Dead two tiles away took no damage,
		// the arrow stopped on the corner after one tick, and the only walk route to it ran
		// through the door the veto kept shut. A pack swinging at her back is hittable and
		// still vetoes; a monster nobody can touch does not.
		bool underFire = false;
		for (int i = 0; i < static_cast<int>(MaxMonsters) && !underFire; i++) {
			const Monster &monster = Monsters[i];
			if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
				continue;
			if (monster.isPlayerMinion())
				continue;
			if (self.WalkingDistance(monster.position.tile) > 2)
				continue;
			underFire = CanHitFromHere(*player, self, i);
		}
		if (doorChosen && !underFire) {
			static int doorKeepTraceTick = 0;
			if (ticks - doorKeepTraceTick >= 120) {
				doorKeepTraceTick = ticks;
				TraceFmt("bot: door at (%d,%d) kept, nothing within 2 tiles can be hit from (%d,%d)",
				    door.x, door.y, self.x, self.y);
			}
		}
		if (doorChosen && underFire)
			doorChosen = false;
		if (doorChosen) {
			if (self.WalkingDistance(door) <= 1) {
				// ACTION_OPERATE wants the OBJECT INDEX in destParam1, not the tile. Passing x/y made
				// the engine ignore the order, so this branch re-issued it every tick for ever ("the
				// door at (80,86) blocks monster 19" hundreds of times a second with the hero planted
				// next to it) and the door was never actually opened. OperateDoor() does it properly
				// and already carries the "this door will not open" fallback.
				int doorIndex = -1;
				if (GetDoorIndex(door, doorIndex) && OperateDoor(*player, door, doorIndex)) {
					SetOrderDetail("a door");
					NoteOrder("door", door);
					lastCombatTick = ticks;
					TraceFmt("bot: the door at (%d,%d) blocks monster %d, opening it", door.x, door.y, target);
				}
				return true;
			}
			if (PathTo(*player, doorStand, false)) {
				SetOrderDetail("a door");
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
	if (target >= 0 && (Monsters[target].isInvalid || (Monsters[target].hitPoints >> 6) <= 0))
		target = -1;
	if (target >= 0) {
		// A monster that is mid-step already occupies the tile it is walking to: M_StartWalk()
		// sets position.future and marks dMonster there at once, and DoAttack() resolves the
		// blow through FindMonsterAtPosition(tile + _pdir). Aiming at position.tile therefore
		// swung at the tile the monster had just left - the hero played the swing, hit nothing
		// and stepped after the shadow again. Everything below uses the future tile.
		Point monsterTile = Monsters[target].position.future;
		int liveDistance = self.WalkingDistance(monsterTile);
		// The arrow dies on the first body it touches, so a shot aimed over the front rank never
		// reaches its mark: the trace read fifteen arrows in a row at a monster ten tiles out
		// whose hit points never moved while the pack in between took every one, and the miss
		// verdict blamed the wrong monster. Aim at the body on the line instead - that is the
		// shot the engine resolves anyway, so it lands and the kill counts.
		const int blocker = HasBow(*player) ? FirstMonsterOnArrowLine(self, monsterTile, target) : -1;
		// The hero's own golem on the line stops the arrow, but shooting it is no shot at the
		// pack behind it: hold fire and close the distance instead (canShoot below).
		const bool minionOnLine = blocker >= 0 && Monsters[blocker].isPlayerMinion();
		if (blocker >= 0 && !minionOnLine
		    && !(IsForbiddenUnique(Monsters[blocker]) && !MayFightForbiddenUnique(*player))) {
			target = blocker;
			monsterTile = Monsters[target].position.future;
			liveDistance = self.WalkingDistance(monsterTile);
		}
		// An archer fights from a distance. The old code walked her into the pack for every class:
		// the bow was fired only from the tile next to the monster, which is the one place a
		// ranged hero never wants to stand.
		// A clean line at any length was the old rule, and the arrows still did not land: the engine
		// charges dist*dist/2 on the to-hit roll (missiles.cpp, MonsterMHit), so an eleven-tile shot
		// from a level-one bow is a five-percent coin toss that no amount of lead can fix. The archer
		// therefore only looses when the roll is worth taking and closes the distance otherwise - the
		// walk is the price of the hit. Inside that range the lead still matters: the arrow spends
		// about one tick per tile in the air and a walking monster does not wait for it.

		const ArrowShot shot = PlanArrowShot(*player, Monsters[target], self);
		const Point aimTile = shot.aimTile;
		const int flightTicks = shot.flightTicks;
		const int shotChance = shot.chance;
		const bool canShoot = shot.canShoot && !minionOnLine;
		// The plan's own verdict on why the bow was not drawn from here: which gate refused
		// it, at what distance, and with what roll. Without this the closing read as the
		// distance penalty doing it, when it may be the flight test or the hit roll.
		if (!canShoot && liveDistance <= 8 && ticks % 30 == 0)
			TraceFmt("bot: no shot at monster %d from %d tiles: chance=%d blocked=%d reached=%d flight=%d", target,
			    liveDistance, shotChance, shot.blocked ? 1 : 0, shot.reached ? 1 : 0, flightTicks);
		// An aim that can no longer be shot must be disarmed: the engine keeps loosing arrows at
		// destParam for as long as destAction stays ACTION_RATTACK (player.cpp re-issues the draw on
		// the release frame), so a stale order would empty the bow into a column or a corpse.
		if (!canShoot && player->destAction == ACTION_RATTACK)
			player->destAction = ACTION_NONE;
		// No sidestep to a "shooting spot" here. It was tried: whenever the flight was blocked the
		// archer stepped to the nearest tile with a clean line. At a doorway that tile is behind
		// her, so she stepped away from the monster, the chase pulled her back on the next tick,
		// and the two orders ping-ponged - the hero jerked on the spot for as long as the trace
		// ran. Walking in and letting the flight test say when a shot exists is simpler and is
		// what a player does: the pillar comes out of the line as she closes, and if it does not,
		// the sword is the answer.
		if (canShoot) {
			// A pack in her face is not a firing position: twenty-five bodies two tiles
			// wide out-swing any quiver, and the arrows traded there cost more health
			// than they take. One step out of the ring first - at most once every
			// twenty ticks, and only when the step is really free. ThreatWithin() returns
			// the nearest monster index, not a count: "ThreatWithin(...) >= 3" was true
			// for any monster past the third slot, so she stepped away from a lone
			// skeleton and lost the shot. The ring is counted now, and a step that cannot
			// be taken falls through to the shot from where she stands.
			static int kiteTick = -1000;   // last step out of the ring
			const bool packOnTop = liveDistance <= 2 && NearbyMonsters(*player, 2) >= 3;
			if (packOnTop && ticks - kiteTick >= 20 && player->_pmode == PM_STAND) {
				// A walk begun under a draw is a jump, not a step: the draw is what writes
				// position.temp (the aim tile). Disarm it for the step, and put the draw
				// back when the step is refused - a cornered archer has nowhere to go and
				// must loose from where she stands instead of burning the tick on a step
				// that never happens (the user: "pressed from all sides she skips shots").
				const action_id armed = player->destAction;
				player->destAction = ACTION_NONE;
				if (StepAway(*player, monsterTile)) {
					kiteTick = ticks;
					SetOrderDetail("open ground");
					NoteOrder("kite", self);
					TraceFmt("bot: kites out of %d monsters on her, monster %d at %d tiles", NearbyMonsters(*player, 2), target, liveDistance);
					lastCombatTick = ticks;
					return true;
				}
				player->destAction = armed;
			}
			// A shot is not loosed in the middle of a step. The draw leaves walk mode at once, and
			// the sprite is drawn from the tile the hero is stepping into until that mode ends: he
			// blinks one tile ahead on the shot and back again when the next step starts, which is
			// exactly the "the bot teleports" report. FinishStep() plays the step out (its own last
			// frame lands the tile on the next engine pass) and the arrow goes out next tick from
			// the tile it really starts on.
			if (FinishStep(*player))
				return true;
			player->Stop();
			SetOrderDetail(Monsters[target].name());
			NoteOrder("shoot", aimTile);
			// With a bow in hand the melee order plays the swing animation and no arrow ever exists:
			// ranged shots are ACTION_RATTACK, and the engine turns it into StartRangeAttack() on the
			// next ProcessPlayers() pass. DoRangeAttack() then builds the arrow from position.temp on
			// the release frame (frame _pAFNum - 1), and the order is re-issued by player.cpp at that
			// same frame for as long as it stays armed - so the animation, not a bot-side timer, sets
			// the rate of fire. Writing the aim here on every tick of the draw (instead of once per
			// shot) is what puts the arrow where a walking monster is about to step; re-ordering the
			// whole attack each tick, as the old code did, only restarted the animation.
			// Mid-draw means the draw is already running and this write only refreshes its aim;
			// the engine's release frame (player.cpp:1413) re-issues the draw for as long as
			// destAction stays ACTION_RATTACK, so the animation sets the rate of fire. Only a
			// fresh draw is one shot: counting every tick of a draw would inflate attacksMade
			// and tell the watchdog that a hero plinking at nothing is making progress.
			const bool midDraw = player->_pmode == PM_RATTACK && player->destAction == ACTION_RATTACK;
			player->destAction = ACTION_RATTACK;
			player->destParam1 = aimTile.x;
			player->destParam2 = aimTile.y;
			// position.temp is the tile a walk is landing on: DoWalk() copies it into position.tile
			// on the last frame. Writing the aim into it whenever the bot re-aims threw the hero
			// onto the monster's tile - jumps of three to seven tiles in one tick, the user's
			// "the bot teleports by tiles" report. Only a running draw owns temp (the engine's own
			// StartRangeAttack writes it from destParam on a fresh one).
			if (midDraw)
				player->position.temp = WorldTilePosition { static_cast<WorldTileCoord>(aimTile.x), static_cast<WorldTileCoord>(aimTile.y) };
			if (!midDraw) {
				attacksMade++;
				TraceFmt("bot: shoots monster %d from %d tiles, aim (%d,%d) %d ticks out, %d%% to hit, hp %d (%s)", target,
				    liveDistance, aimTile.x, aimTile.y, flightTicks, shotChance, Monsters[target].hitPoints >> 6,
				    IsMonsterModeMove(Monsters[target].mode) ? "leading a walker" : "standing still");
				// One sample per streak, not one per arrow. The draw re-arms itself every ten or so
				// ticks, and taking the sample afresh on every shot pushed the verdict's own
				// deadline out with it: the check "flight ticks + 20 since the shot" never came
				// due, so a monster that could not be hit at all was never written off and the
				// archer emptied the quiver at it for a whole floor (fifteen arrows at one tile
				// in the trace, not one hit point lost). The clock starts at the first shot that
				// found the target unhurt and restarts only when the hit points move or the
				// target changes.
				if (shootTarget != target || Monsters[target].hitPoints != shotHitsBefore) {
					shotHitsBefore = Monsters[target].hitPoints;
					shotAtTick = ticks;
				}
				shootTarget = target;
				shotFlightTicks = flightTicks;
				shotFrom = self;
				shotAimTile = aimTile;
			}
			attackedMonster = target;
			shootTarget = target;
			shootTick = ticks;
			lastCombatTick = ticks;
			return true;
		}
		// No hunting for a nicer firing position, no backing off: the shot is taken from the tile the
		// hero already stands on. Stepping to a 'clean spot' is what made the archer stroll into
		// the pack before loosing anything, and the back-off step read as teleporting. If the line
		// is blocked from here the shot is simply not taken this tick and normal navigation
		// (quest, stairs, loot) decides where to go next.
		// A bow in hand, a good roll and a corner one tile out: the flight dies before it reaches
		// the body, so the old code walked the rest of the way in and fought the pack at arm's
		// length - the trace showed her standing beside the monster and swinging a bow at empty
		// air. A player takes one sidestep instead and shoots from the doorway. Try the eight
		// neighbours, keep a tile the arrow reaches from and that does not shorten the distance,
		// and play the step out like any other walk. One look every 25 ticks: a sidestep is a
		// reposition, not a dance, and a walking monster breaks the line again anyway.
		if (HasBow(*player) && shot.blocked && aimTile.WalkingDistance(self) <= RangedMaxRange) {
			static int sideStepTick = -1000;
			if (ticks - sideStepTick >= 25) {
				sideStepTick = ticks;
				Point best {};
				int bestDistance = -1;
				for (const Direction dir : AllDirections) {
					const Point next = self + dir;
					if (!PosOkPlayer(*player, next))
						continue;
					const int nextDistance = next.WalkingDistance(monsterTile);
					// A step that backs further out of range only turns into a walk back in on the
					// next tick (the old sidestep did exactly that at every doorway), and a step that
					// closes in is the melee walk this branch exists to avoid.
					if (nextDistance > KeepAwayDistance && nextDistance > liveDistance)
						continue;
					if (!PlanArrowShot(*player, Monsters[target], next).canShoot)
						continue;
					if (nextDistance > bestDistance) {
						bestDistance = nextDistance;
						best = next;
					}
				}
				if (bestDistance >= 0 && StepTowards(*player, best)) {
					SetOrderDetail(Monsters[target].name());
					NoteOrder("shoot-step", best);
					lastCombatTick = ticks;
					TraceFmt("bot: bow sidestep to (%d,%d) for a clear line to monster %d, dist %d", best.x, best.y, target, bestDistance);
					return true;
				}
			}
		}
		// A bow does not charge. Walking in from three tiles to one is what the order "chasing
		// skeleton" was: the walk line was open, so the hero stepped in until the body was
		// adjacent and the first arrow left the bow in melee, with the pack already swinging.
		// A ranged hero holds the range instead - one step back, because a corner one tile out
		// clears from two tiles away, and the next tick takes the shot the step opened. Only
		// when the arrow physically cannot fly: a missed roll or a weak chance is no reason to
		// give ground.
		if (HasBow(*player) && shot.blocked && liveDistance <= 3) {
			static int holdRangeTick = -1000;
			if (ticks - holdRangeTick >= 12) {
				holdRangeTick = ticks;
				if (StepAway(*player, monsterTile)) {
					SetOrderDetail(Monsters[target].name());
					NoteOrder("hold-range", monsterTile);
					attackedMonster = target;
					lastCombatTick = ticks;
					TraceFmt("bot: holding the range from monster %d at %d tiles, stepping off", target, liveDistance);
					return true;
				}
			}
		}
		if (liveDistance <= 1 && !IsMageClass(*player)) {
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
			// the hero has not reached yet - and, because the sprite is drawn from the tile he
			// is stepping into, stopping mid-step made it blink a tile forward and back as well.
			// FinishStep() lands the step and drops the rest of the run; the swing follows on the
			// next tick, from a standing hero.
			if (FinishStep(*player))
				return true;
			player->Stop();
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
		// Diagnostic: why the bow did not loose before she walked in.
		if (HasBow(*player) && liveDistance <= 6) {
			static int lastBowWhyTick = -1000;
			if (ticks - lastBowWhyTick > 20) {
				lastBowWhyTick = ticks;
				// What stopped the arrow, tile and object, so a blocked shot can be read off the trace
				// without guessing at pillars and door frames.
				const MissileTrace why = TraceMissileTiles(self, aimTile, MissileID::Arrow, ArrowVelocityInPixels(*player), aimTile);
				const Object *stopper = FindObjectAtPosition(why.stop);
				TraceFmt("bot: bow closing, no shot: dist=%d chance=%d blocked=%d reached=%d flight=%d stop=(%d,%d) obj=%d pass=%d walkdist=%d",
				    liveDistance, shotChance, shot.blocked ? 1 : 0, shot.reached ? 1 : 0, shot.flightTicks,
				    why.stop.x, why.stop.y, stopper == nullptr ? -1 : static_cast<int>(stopper->_otype),
				    stopper == nullptr ? -1 : (stopper->_oMissFlag ? 1 : 0), aimTile.WalkingDistance(self));
			}
		}
		// The caster's side of the same report: reach, line and mana are the three ways a
		// shot goes missing, and a run without this line cannot say which one it was.
		if (!HasBow(*player) && MageReady(*player) && liveDistance <= RangedAttackRange) {
			static int lastMageWhy = -1000;
			if (ticks - lastMageWhy >= 30) {
				lastMageWhy = ticks;
				TraceFmt("bot: mage holds at %d, no cast (mana %d, reach %d, shield %d)", liveDistance, player->_pMana, MageReaches(*player, Monsters[target], self) ? 1 : 0, player->pManaShield);
			}
		}
		if (!HasBow(*player) && !MageReady(*player) && liveDistance <= 3 && OpenLineOfWalk(*player, self, monsterTile) && StepTowards(*player, monsterTile)) {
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
		// With a bow in hand the goal is a firing stand, never the body. The order read
		// "chasing skeleton" all the way in and the first arrow left the bow at one tile:
		// the walk goal was the monster's own tile, so the only place the line happened to
		// be clear was the one place a ranged hero never wants to stand.
		//
		// The stand is a tile in the band the shot is worth taking from - KeepAwayDistance
		// to RangedAttackRange - where the flight is already clear. The band matters at
		// both ends. The first cut scanned two to KeepAwayDistance tiles and kept the
		// cheapest tile; the cheapest tile is the one nearest the hero, so the moment she
		// was five tiles out every candidate sat on the near edge of the ring and "go to
		// the firing stand" was a walk into the pack that stopped two tiles short. And
		// because the stand was only computed outside KeepAwayDistance, the walk goal at
		// one to four tiles stayed the monster's tile: one pillar across the line and she
		// charged the body, then shot it point-blank. Full band, no distance guard, and a
		// monster with no stand at all is left alone rather than walked into.
		Point walkGoal = monsterTile;
		// The spell book is a bow that shoots fire: a caster keeps the same band the archer
		// keeps, and the stand search below asks the spellbook where the arrow code asks the bow.
		const bool bowInHand = HasBow(*player);
		// A dry caster keeps the band too: walking into the body is never the way back from
		// an empty pool - the retreat in AttackOrApproach opens the book's portal and leaves.
		const bool caster = !bowInHand && MageReady(*player);
		auto canFireFrom = [&](Point spot) {
			if (bowInHand)
				return PlanArrowShot(*player, Monsters[target], spot).canShoot;
			return MageReaches(*player, Monsters[target], spot);
		};
		if (bowInHand || caster) {
			if (standTarget != target || ticks >= standUntil) {
				const Point previous = standSpot;
				standTarget = target;
				standUntil = ticks + 60;
				standSpot = Point { -1, -1 };
				int bestCost = 1 << 20;
				// A spot that still works is not traded for one that merely ties. Without this the
				// search re-picked the first equal-cost tile on every expiry (the scan order never
				// changes), so the hero stepped sideways onto it and the next expiry stepped him
				// back - the jerk the archer never shows because she fires from wherever she is.
				if (previous.x >= 0) {
					const int heldDistance = previous.WalkingDistance(monsterTile);
					if (heldDistance >= KeepAwayDistance && heldDistance <= RangedAttackRange && PosOkPlayer(*player, previous) && canFireFrom(previous)) {
						standSpot = previous;
						bestCost = self.WalkingDistance(previous);
					}
				}
				for (int dy = -RangedAttackRange; dy <= RangedAttackRange; dy++) {
					for (int dx = -RangedAttackRange; dx <= RangedAttackRange; dx++) {
						const Point spot { monsterTile.x + dx, monsterTile.y + dy };
						const int toMonster = spot.WalkingDistance(monsterTile);
						if (toMonster < KeepAwayDistance || toMonster > RangedAttackRange)
							continue;
						if (!PosOkPlayer(*player, spot))
							continue;
						if (!canFireFrom(spot))
							continue;
						const int cost = self.WalkingDistance(spot);
						if (cost < bestCost) {
							bestCost = cost;
							standSpot = spot;
						}
					}
				}
				if (standSpot.x < 0) {
					// No clean line anywhere in the band: a monster in a nook. Take the
					// closest tile that can shoot at all, but still never its own body.
					for (int dy = -(KeepAwayDistance - 1); dy <= KeepAwayDistance - 1; dy++) {
						for (int dx = -(KeepAwayDistance - 1); dx <= KeepAwayDistance - 1; dx++) {
							const Point spot { monsterTile.x + dx, monsterTile.y + dy };
							const int toMonster = spot.WalkingDistance(monsterTile);
							if (toMonster < 2 || toMonster >= KeepAwayDistance)
								continue;
							if (!PosOkPlayer(*player, spot))
								continue;
							if (!canFireFrom(spot))
								continue;
							const int cost = self.WalkingDistance(spot);
							if (cost < bestCost) {
								bestCost = cost;
								standSpot = spot;
							}
						}
					}
				}
			}
			if (standSpot.x >= 0) {
				walkGoal = standSpot;
				if (standLogged != standTarget) {
					standLogged = standTarget;
					TraceFmt("bot: firing stand (%d,%d) for monster %d, %d tiles off", standSpot.x, standSpot.y, target, standSpot.WalkingDistance(monsterTile));
				}
			} else if (caster) {
				// A nook defeats the band, not the spell: walk to where the line opens and cast
				// from there (walkGoal keeps the monster's tile).
				if (standLogged == target) {
					standLogged = -1;
					TraceFmt("bot: no firing stand for monster %d, closing to cast", target);
				}
			} else {
				if (standLogged == target) {
					standLogged = -1;
					TraceFmt("bot: no firing stand for monster %d, holding the range", target);
				}
				// Nowhere to shoot from and the body is off limits for a bow: swallow
				// the tick rather than walk into the pack, and write the body off briefly
				// so the sweep picks other work instead of re-choosing this target every tick.
				IgnoreMonster(target, ticks + 300);
				return false;
			}
		}
		if (PathTo(*player, walkGoal, false)) {
			SetOrderDetail(Monsters[target].name());
			NoteOrder("chase", walkGoal);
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
		// A monster three tiles away is not behind a wall pocket: the usual reason a step will not
		// be taken is another monster standing in the doorway, and that clears in a second or two.
		// Writing it off for the full twenty seconds is what let the archer walk away from a pack
		// it could almost touch and come back to it a minute later.
		const int giveUpTicks = liveDistance <= 4 ? 160 : 1200;
		IgnoreMonster(target, ticks + giveUpTicks);
		TraceFmt("bot: monster %d at (%d,%d) has no step towards it, leaving it for %d ticks", target, monsterTile.x, monsterTile.y, giveUpTicks);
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

/** @brief True when the route's very first step lands on a live monster's tile. */
static bool FirstStepOntoMonster(const Player &player)
{
	if (player.walkpath[0] == WALK_NONE)
		return false;
	const Direction first = DirectionForWalkCode(player.walkpath[0]);
	if (first == Direction::NoDirection)
		return false;
	const Point next = player.position.tile + first;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		if (monster.position.tile == next)
			return true;
	}
	return false;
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
		if (monster.isPlayerMinion())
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
				if (PathTo(player, tile, false)) {
					// A route whose first step lands on a monster never starts: the engine's
					// PosOkPlayer() refuses that tile, so the hero stood in the middle of the
					// pack, re-planned the same step every tick and died there. Drop such a
					// route and look for another way out; when none is left the caller fights.
					if (!FirstStepOntoMonster(player))
						return true;
					player.Stop();
				}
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
		if (monster.isPlayerMinion())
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