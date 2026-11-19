/**
 * @file bot/move.cpp
 *
 * Implementation of the pure movement questions.
 */
#include "bot/move.h"

#include "missiles.h"

#include "bot/items.h"

#include "bot/strategy.h"

#include "bot/monsters.h"

#include "bot/level.h"

#include "bot/trace.h"

#include "utils/log.hpp"

#include "diablo.h"

#include "bot/town.h"

#include "bot/shops.h"

#include "bot/objects.h"

#include "bot/loot.h"

#include "bot/explore.h"

#include "bot/doors.h"

#include "bot/combat.h"

#include "bot/state.h"

#include "engine/point.hpp"
#include "levels/trigs.h"
#include "portal.h"
#include "player.h"

namespace devilution::bot {

/** @brief True while the player is busy with an animation or a pending action. */
bool IsBusy(const Player &player)
{
	return player._pmode != PM_STAND || player.destAction != ACTION_NONE;
}

/**
 * @brief True when a town portal stands on this tile of the current dungeon floor.
 *
 * The portal the bot casts is not a trigger in trigs[]: the engine spawns a TownPortal
 * missile at the cast point (SyncPortals), and stepping on it sends the hero to town. The
 * sweep then crossed its own portal, found itself in Tristram, walked all the way back down
 * and stepped on it again - an endless town trip that never fights anything.
 */
bool IsTownPortalTile(Point position)
{
	// In town the hero's own portal sits on a pad: stepping on it warps her straight back into
	// the dungeon. This used to return false here ("the town portal is the way down and may be
	// used"), so the path rules treated the pad as ordinary floor - the hero walked across it
	// while "walking around" after a refused step and left town without visiting a counter.
	if (leveltype == DTYPE_TOWN)
		return IsTownPortalPad(position);
	for (const Portal &portal : Portals) {
		if (!portal.open)
			continue;
		if (portal.setlvl != setlevel || portal.level != currlevel)
			continue;
		if (portal.position == position)
			return true;
	}
	return false;
}

/**
 * @brief The hero's own town portal standing on this floor, or (-1,-1) when there is none.
 *
 * The portal in the dungeon is the way home (GetPortalLevel() sends the standing hero to town),
 * so the trip home heads for it before any staircase.
 */
Point TownPortalOnThisFloor()
{
	if (leveltype == DTYPE_TOWN)
		return { -1, -1 };
	for (const Portal &portal : Portals) {
		if (portal.open && !portal.setlvl && portal.level == currlevel)
			return portal.position;
	}
	return { -1, -1 };
}


/** @brief Take one step away from @p threat (used when badly hurt). */
bool StepAway(Player &player, Point threat)
{
	const Point from = player.position.tile;
	Direction best = Direction::NoDirection;
	int bestDistance = from.WalkingDistance(threat);

	for (const Direction dir : AllDirections) {
		if (!CanStep(player, dir))
			continue;
		const int distance = (from + dir).WalkingDistance(threat);
		if (distance > bestDistance) {
			best = dir;
			bestDistance = distance;
		}
	}
	if (best == Direction::NoDirection)
		return false;
	BeginStep(player, best);
	return true;
}

/** @brief Inverse of WalkCode: which direction a walkpath entry steps in. */
Direction DirectionForWalkCode(int8_t code)
{
	for (size_t i = 0; i < WalkCode.size(); i++) {
		if (WalkCode[i] == code)
			return AllDirections[i];
	}
	return Direction::NoDirection;
}

/** @brief True when DEVX_BOT asks for a real game (hero, saves, town trips) instead of the demo. */
bool NormalMode()
{
	static const bool normal = []() {
		const char *mode = std::getenv("DEVX_BOT");
		return mode != nullptr && std::strncmp(mode, "normal", 6) == 0;
	}();
	return normal;
}

/**
 * @brief True when the engine itself considers the monster dead.
 *
 * Monster hit points are fixed point with 6 fractional bits: the engine's own attack code
 * stops when `hitPoints >> 6 <= 0`, so a monster with 1..63 points is already dead for it.
 * The bot used `hitPoints <= 0` and kept targeting those corpses - the "swings at empty
 * floor with no monsters nearby" (the game no longer draws them, the bot still counts them).
 */
bool IsMonsterDead(const Monster &monster)
{
	if (monster.isInvalid)
		return true;
	if ((monster.hitPoints >> 6) <= 0)
		return true;
	return monster.mode == MonsterMode::Death;
}

/** @brief True when the hero can walk from where she stands to @p target.
 *
 * Reads like the frontier search: the same walk rules, the same blocked book, so a sleeper
 * shut inside a pocket is not counted as a chase any more than it is counted as unexplored.
 */
bool WalkReachable(const Player &player, Point target)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static int32_t stamp = 0;
	stamp++;
	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	const Point start = player.position.tile;
	if (start == target)
		return true;
	seen[index(start)] = stamp;
	size_t head = 0;
	size_t tail = 0;
	queue[tail++] = start;
	while (head < tail) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || seen[index(next)] == stamp)
				continue;
			// The goal tile itself is usually occupied (the monster stands on it), so it can
			// never pass PosOkPlayer: reaching it still means the hero can bite.
			if (next == target)
				return true;
			// A shut door can be opened and a barrel can be smashed, so neither seals the
			// ground behind it.
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			if (!door && !IsBarrelBlocker(next) && !PosOkPlayer(player, next))
				continue;
			if (!devilution::CanStep(tile, next))
				continue;
			// Standing next to the goal is enough: a monster is attacked from an adjacent
			// tile, a chest is opened from one.
			if (next.WalkingDistance(target) <= 1)
				return true;
			seen[index(next)] = stamp;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	return false;
}

/** @brief Start one step in @p dir: the engine animates it from player.walkpath. */
void BeginStep(Player &player, Direction dir, Point goal)
{
	// One tile per order makes the hero stand for a frame between tiles: the walk
	// animation starts over from its first frame and the sprite visibly jerks on every
	// step. Hand the engine a short run of straight steps instead
	// continuous walk, exactly like a click down a corridor.
	size_t length = 0;
	player.walkpath[length++] = WalkCode[static_cast<size_t>(dir)];
	Point tile = player.position.tile + dir;
	int distance = (goal.x < 0) ? 0 : tile.WalkingDistance(goal);
	while (goal.x >= 0 && length < 4) {
		const Point next = tile + dir;
		// The engine's own corner rule, not just PosOkPlayer: a straight run west/east that
		// crosses a solid corner is refused by HandleWalkMode, and the hero then animates one
		// step in place while the bot keeps the run in the walkpath.
		if (!InDungeonBounds(next) || IsUnwantedStair(next) || !PosOkPlayer(player, next) || !devilution::CanStep(tile, next))
			break;
		const int nextDistance = next.WalkingDistance(goal);
		if (nextDistance >= distance)
			break;              // a straight run must keep closing on the goal
		player.walkpath[length++] = WalkCode[static_cast<size_t>(dir)];
		tile = next;
		distance = nextDistance;
	}
	player.walkpath[length] = WALK_NONE;
	player.destAction = ACTION_NONE;
	wantsMove = true;
	stepsTaken += static_cast<int>(length);
}

/**
 * @brief True for tiles that change the dungeon level (stairs, portals).
 *
 * The engine fires these triggers the moment a standing player is on the tile,
 * so a bot that wanders over them bounces between two floors. Descending is
 * done explicitly with StartNewLvl(), never by walking onto a trigger.
 */
bool IsLevelTrigger(Point position)
{
	if (IsTownPortalTile(position))
		return true;
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position != position)
			continue;
		if (trigs[i]._tmsg == WM_DIABNEXTLVL || trigs[i]._tmsg == WM_DIABPREVLVL || trigs[i]._tmsg == WM_DIABRTNLVL)
			return true;
	}
	return false;
}

/** @brief True when the tile may be entered only after its barrel is smashed. */
bool IsBarrelBlocker(Point position)
{
	int index = -1;
	return GetBarrelIndex(position, index);
}

/**
 * @brief Mirrors PlrDirOK() from player.cpp, which gates every walk step.
 *
 * PosOkPlayer() rejects walls, other players and live monsters, so the bot never
 * steps into a monster - it stops next to it and attacks instead.
 */
bool CanStep(const Player &player, Direction dir)
{
	const Point from = player.position.tile;
	const Point next = from + dir;
	if (!InDungeonBounds(next))
		return false;
	if (IsLevelTrigger(next) && !(wantTown && IsTownPortalTile(next)))
		return false;
	// The engine has the last word. PlrDirOK() is exactly what HandleWalkMode() checks, so a
	// step it refuses is a step the hero animates and never takes. This used to be a copy of
	// the engine's rules, and the two drifted apart: the bot rewrote the same refused walkpath
	// every tick while the hero stood on one tile with the walk animation running - the
	// "walks in circles" report, with 6000 ticks and not one tile of progress.
	if (!PlrDirOK(player, dir)) {
		// Only a corner refusal is worth a line: the tile itself is free, and the engine still
		// says no. An ordinary blocked tile (a monster, a wall) is the normal answer and must
		// not flood the trace.
		static int lastMismatchTick = -1000;
		if (PosOkPlayer(player, next) && ticks - lastMismatchTick > 200) {
			lastMismatchTick = ticks;
			TraceFmt("bot: the corner blocks the step: (%d,%d) to (%d,%d), future (%d,%d)",
			    from.x, from.y, next.x, next.y, player.position.future.x, player.position.future.y);
		}
		return false;
	}
	return true;
}

/**
 * @brief A staircase the current order did not ask for.
 *
 * The engine fires a level trigger the instant the hero stands on it, so a route that
 * merely crosses a staircase drops the hero on another floor in the middle of an errand.
 * That is how the hero climbed 2 -> 1 while it was still looking for the way down, and
 * then walked straight back: a loop that never fights a thing.
 */
bool IsUnwantedStair(Point position)
{
	if (IsTownPortalTile(position))
		return !wantTown;       // the fast way home when the trip home is wanted
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position != position)
			continue;
		const int message = trigs[i]._tmsg;
		if (message != WM_DIABNEXTLVL && message != WM_DIABPREVLVL && message != WM_DIABRTNLVL)
			continue;
		if (message == WM_DIABNEXTLVL && wantDescend)
			return false;
		if (message != WM_DIABNEXTLVL && wantTown)
			return false;
		return true;
	}
	return false;
}

/** @brief Take one step that gets closer to @p target, opening doors and smashing barrels. */
bool StepTowards(Player &player, Point target)
{
	const Point from = player.position.tile;
	int bestDistance = from.WalkingDistance(target);
	Direction best = Direction::NoDirection;
	int doorIndex = -1;
	int barrelIndex = -1;
	for (const Direction dir : AllDirections) {
		const Point next = from + dir;
		if (!InDungeonBounds(next))
			continue;
		const int distance = next.WalkingDistance(target);
		if (distance >= bestDistance)
			continue;
		if (CanStep(player, dir)) {
			best = dir;
			bestDistance = distance;
			doorIndex = -1;
			barrelIndex = -1;
			continue;
		}
		int objectIndex = -1;
		// Only a closed door is worth a detour: an open door is a walkable tile.
		if (GetDoorIndex(next, objectIndex)) {
			best = dir;
			bestDistance = distance;
			doorIndex = objectIndex;
			barrelIndex = -1;
			continue;
		}
		// A barrel in the way is smashed, not walked around: it may be the only opening.
		if (GetBarrelIndex(next, objectIndex)) {
			best = dir;
			bestDistance = distance;
			barrelIndex = objectIndex;
			doorIndex = -1;
		}
	}
	if (best == Direction::NoDirection) {
		// Not one single step closes the distance. Follow the wall for a step instead of
		// standing still; the crawl may come around the obstacle (a body, a corner, a
		// doorway) that the straight-line step could not.
		if (WallFollowStep(player))
			return true;
		stepsRefused++;
		return false;
	}
	if (barrelIndex >= 0)
		return SmashBarrel(player, from + best, barrelIndex);
	if (doorIndex >= 0)
		return OperateDoor(player, from + best, doorIndex);
	BeginStep(player, best, target);
	return true;}

bool StairErrand(Player &player)
{
	static const int downMessages[] = { WM_DIABNEXTLVL };
	static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
	if (!wantTown && !wantDescend)
		return false;
	const bool toTown = wantTown;
	Point stair {};
	// A remembered staircase comes first: the layout is stable for the level seed, so after
	// a town trip this walks straight to the way down instead of re-exploring the floor.
	// The hero's own town portal stands on this floor when the trip home was planned with a
	// scroll: stepping into it is the way home. It is a missile, not a trig, so the stair
	// search cannot find it and it comes first here.
	const Point portalHome = toTown ? TownPortalOnThisFloor() : Point { -1, -1 };
	const Point portalBack = (!toTown && leveltype == DTYPE_TOWN) ? TownPortalInTown() : Point { -1, -1 };
	const bool remembered = portalHome.x < 0 && portalBack.x < 0 && RememberedStair(toTown, stair);
	bool found = portalHome.x >= 0 || portalBack.x >= 0 || remembered
	    || (toTown ? FindStair(player, upMessages, 2, stair) : FindStair(player, downMessages, 1, stair));
	if (portalHome.x >= 0)
		stair = portalHome;
	if (portalBack.x >= 0) {
		stair = portalBack;
		if (ticks % 600 == 0)
			TraceFmt("bot: back to the dungeon through the town portal at (%d,%d)", portalBack.x, portalBack.y);
	}
	if (found && !remembered)
		RememberStair(toTown, stair);
	if (!found) {
		// A floor with no such staircase at all can never satisfy the order on foot. The old
		// code simply returned "nothing to walk to" for ever, so the bot that had reached
		// the bottom of the dungeon (level 16 has no stairs down) sat on it until the run
		// ended, and a town without its down trigger was just as final. After the grace the
		// engine call finishes the trip, exactly as it does for unreachable stairs.
		if (ticks - stairIssuedTick > StairGiveUpTicks) {
			if (toTown) {
				Trace("bot: this level has no way up, climbing out by the engine call");
				SettleForLevelChange(player);
				StartNewLvl(player, WM_DIABPREVLVL, 0);
				levelStartTick = ticks;
				quietTicks = 0;
				levelTicks = 0;
				stairsGuard = 90;
			} else {
				Trace("bot: this level has no stairs down, taking the engine call");
				ForceDescend(player);
			}
			wantTown = false;
			wantDescend = false;
			stairIssuedTick = ticks;
			stairOrderTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			return false;
		}
		if (ticks % 300 == 0)
			TraceFmt("bot: no %s stairs on level %d", toTown ? "way up" : "way down", currlevel);
		return false;   // nothing to walk to on this floor: the caller decides what is next
	}
	if (player.position.tile == stair) {
		if (ticks - stairIssuedTick < NewLvlGrace)
			return true;    // standing on the staircase: the engine changes the floor
		// The trigger never fired: a town portal that expired, or a tile that is not a stair
		// at all. Waiting there froze the hero while monsters ate her, so take the engine's
		// level change instead of standing on the spot for ever.
		TraceFmt("bot: stood on the %s tile for %d ticks without a level change, forcing it", toTown ? "way up" : "way down", ticks - stairIssuedTick);
		if (toTown) {
			SettleForLevelChange(player);
			StartNewLvl(player, WM_DIABPREVLVL, 0);
			levelStartTick = ticks;
			quietTicks = 0;
			levelTicks = 0;
			stairsGuard = 90;
		} else {
			ForceDescend(player);
			wantTown = false;
			wantDescend = false;
		}
		stairIssuedTick = ticks;
		stairOrderTick = ticks;
		stairBestDist = 1 << 20;
		stairGoal = Point { -1, -1 };
		return false;
	}
	// A stair order used to outrank combat: the hero kept walking to the stairs with a
	// monster chewing on her back and died on the way up. A monster in melee breaks the
	// errand and hands the tick back to the combat code; the stairs are resumed when the
	// fight is over. The last step onto the staircase above is deliberately checked first
	// so a hero standing next to the stairs with a monster on her heels still escapes.
	// A hurt hero running home does not stop for a monster in melee: standing in the pack is
	// what killed her. She takes the hits on the way to the stairs instead. The same goes for
	// a floor that is already over the hard cap: better to push through the crowd to the stairs
	// than to stand in it and trade blows with monsters whose blows never land.
	const bool escapeRun = toTown && player._pHitPoints * 2 < player._pMaxHP && CountBeltPotions(player) == 0;
	const bool pushThrough = escapeRun || (!toTown && (skipSweepAfterTown || levelTicks > LevelLimit));
	// A monster in melee outranks the walk whatever its ignore flag says: the combat code
	// attacks anything within two tiles, so standing still instead of fighting froze the hero.
	const int meleeThreat = ThreatWithin(player, 1);
	if (!pushThrough && meleeThreat >= 0 && !IsMonsterUnhittable(meleeThreat))
		return false;
	if (IsBusy(player))
		return true;
	// The give-up clock measures a floor walked without getting any closer, not the length
	// of the walk itself. A town crossing is longer than the old window, and the bot used
	// to drop the route halfway, wander the town and let a forced level change look like a
	// teleport. Every tile of progress restarts the clock.
	const int stairDistance = player.position.tile.WalkingDistance(stair);
	if (stairDistance < stairBestDist) {
		stairBestDist = stairDistance;
		stairOrderTick = ticks;
	}
	// Exactly how a player clicks the stairs: one step into the tile, the trigger fires.
	// This has to be checked before any give-up logic, or a hero already standing next to
	// the stairs would still be teleported down instead of taking the last step.
	if (stairDistance == 1 && PosOkPlayer(player, stair)) {
		const Direction dir = GetDirection(player.position.tile, stair);
		if (dir != Direction::NoDirection) {
			player.walkpath[0] = WalkCode[static_cast<size_t>(dir)];
			player.walkpath[1] = WALK_NONE;
			wantsMove = true;
			stepsTaken += 1;
			return true;
		}
	}
	// A route that exists is not progress. The planner happily re-issues a walk through a
	// shut door or around a pocket, the hero paces the same tiles, experience stands still
	// and the floor is never left. No improvement in distance for a long window means the
	// walk is hopeless and the engine's level change is the way out.
	if (ticks - stairOrderTick > StairGiveUpTicks * 3) {
		Trace(toTown ? "bot: the walk home makes no progress, forcing the climb out" : "bot: the walk to the stairs makes no progress, forcing the level change");
		if (toTown) {
			SettleForLevelChange(player);
			StartNewLvl(player, WM_DIABPREVLVL, 0);
			levelStartTick = ticks;
			quietTicks = 0;
			levelTicks = 0;
			stairsGuard = 90;
		} else {
			ForceDescend(player);
			wantTown = false;
			wantDescend = false;
		}
		stairIssuedTick = ticks;
		stairOrderTick = ticks;
		stairBestDist = 1 << 20;
		stairGoal = Point { -1, -1 };
		return false;
	}
	Point goal = stair;
	if (!PosOkPlayer(player, goal)) {
		// A staircase tile is often an object the pathfinder refuses, so walk to the
		// tile beside it first and let the step above carry the hero in.
		int best = 1 << 20;
		for (const Direction dir : AllDirections) {
			const Point next = stair + dir;
			if (!PosOkPlayer(player, next))
				continue;
			const int distance = player.position.tile.WalkingDistance(next);
			if (distance < best) {
				best = distance;
				goal = next;
			}
		}
	}
	if (PathTo(player, goal, true)) {
		// A route that exists is not progress. Resetting the clock here meant a hero who
		// kept re-planning the same hopeless route never reached the give-up branch and
		// could pace one corridor for hundreds of thousands of ticks.
		if (goal != stairGoal) {
			stairGoal = goal;
			stairOrderTick = ticks;
		}
		return true;
	}
	if (ticks % 300 == 0)
		TraceFmt("bot: stairs pending self=(%d,%d) stair=(%d,%d) goal=(%d,%d) dist=%d best=%d okS=%d",
		    player.position.tile.x, player.position.tile.y, stair.x, stair.y, goal.x, goal.y,
		    stairDistance, stairBestDist, PosOkPlayer(player, stair) ? 1 : 0);
	// A full route needs the floor to be known, and the stairs usually sit in a room the
	// bot has not seen yet. Walking greedily closes the gap attempt by attempt instead of
	// throwing the order away and re-issuing it from the same tile forever.
	if (StepTowards(player, goal))
		return true;
	if (ticks - stairOrderTick <= StairGiveUpTicks && ticks - stairIssuedTick <= StairHardLimit) {
		if (ticks % 60 == 0)
			TraceFmt("bot: no route to stairs at (%d,%d) via (%d,%d), ok=%d dist=%d", stair.x, stair.y, goal.x, goal.y, PosOkPlayer(player, stair) ? 1 : 0, stairDistance);
		return false;   // keep the order alive and explore a route from here
	}
	// No progress for a whole window. Before forcing the change, check whether there is
	// still ground the hero has not seen: a route to the stairs often only appears once
	// the room in front of them is known, and forcing then is the teleport the walk is
	// meant to avoid.
	Point frontier {};
	if (ticks - stairIssuedTick <= StairHardLimit && FindExplorationTarget(player, player.position.tile, frontier))
		return false;
	Trace(toTown ? "bot: stairs home unreachable, forcing the climb out" : "bot: stairs unreachable, forcing the level change");
	if (toTown) {
		// Never walk deeper when the hero is on her way home.
		SettleForLevelChange(player);
		StartNewLvl(player, WM_DIABPREVLVL, 0);
		levelStartTick = ticks;
		quietTicks = 0;
		levelTicks = 0;
		stairsGuard = 90;
	} else {
		ForceDescend(player);
		wantTown = false;
		wantDescend = false;
	}
	stairIssuedTick = ticks;
	stairOrderTick = ticks;
	stairBestDist = 1 << 20;
	stairGoal = Point { -1, -1 };
	return false;}

/** @brief The engine call that actually changes the floor; only used as a last resort. */
void ForceDescend(Player &player)
{
	lastOrderWhy = "force descend";
	if (NormalMode() && currlevel >= TargetDungeonLevel) {
		goalReached = true;
		Trace("bot: GOAL reached, no forced descent past the target");
		return;
	}
	// Endless mode: keep going down; past the last level the dungeon starts over.
	int maxLevel = MaxDungeonLevel;
	if (const char *maxEnv = std::getenv("DEVX_BOT_MAXLVL"); maxEnv != nullptr && std::atoi(maxEnv) > 0)
		maxLevel = std::atoi(maxEnv);
	int nextLevel = currlevel + 1;
	if (NormalMode()) {
		// Normal mode: town goes back to the deepest floor reached, and the goal depth ends
		// the line instead of starting the dungeon over.
		nextLevel = (currlevel == 0) ? savedLevel : currlevel + 1;
		if (nextLevel > TargetDungeonLevel)
			nextLevel = TargetDungeonLevel;
	} else if (nextLevel > maxLevel) {
		nextLevel = 1;
		laps++;
	}
	char line[128];
	std::snprintf(line, sizeof(line), "bot: descend call from level %d to %d (lap %d, covered %d tiles)", currlevel, nextLevel, laps, VisitedTiles());
	Trace(line);
	descents++;
	Trace("bot: descending");
	SettleForLevelChange(player);
	StartNewLvl(player, WM_DIABNEXTLVL, nextLevel);
	levelStartTick = ticks;
	lastCombatTick = ticks;
	quietTicks = 0;
	levelTicks = 0;
	stairsGuard = 90;
	// The floor changed, so its own weights apply from here; the weight file is
	// checkpointed on every descent so even a killed run keeps what it learned.
	currentArm = ChooseArm(currlevel >= 1 && currlevel <= MaxDungeonLevel ? currlevel : 1);
	ResetEpoch(player);
	SaveMemory();}

/** @brief Order the walk down to the next dungeon level; the hero takes the stairs herself. */
void Descend(Player &player)
{
	// The run has a goal depth. Reaching it means the descent is over: go home and idle
	// never dive past the target (the old behaviour kept going to level 16 and died there).
	if (NormalMode() && (currlevel >= TargetDungeonLevel || (currlevel == 0 && savedLevel >= TargetDungeonLevel))) {
		if (!goalReached) {
			goalReached = true;
			TraceFmt("bot: GOAL: target level %d reached, staying home instead of going deeper", TargetDungeonLevel);
		}
		if (currlevel > 0)
			GoTown(player, "goal reached");
		return;
	}
	if (grindFloor > 0) {
		if (savedLevel > grindFloor)
			savedLevel = grindFloor;
		if (currlevel >= grindFloor) {
			// The floor has been swept: a town round trip reloads it, and that used to be the
			// way to find monsters again. A reload keeps the monsters the level already lost
			// so once the floor is empty the farm only produces town trips and never a fight.
			const int farmable = LiveMonsterCount();
			if (farmable >= 5 && NearbyMonsters(player, 30) > 0) {
				if (!wantTown) {
					if (IsBusy(player))
						player.Stop();
					GoTown(player, "farming for a level");
					townLeaveSwept = false;     // come back and fight, not walk to the stairs
				}
				return;
			}
			TraceFmt("bot: nothing left to farm on level %d (%d monsters), resuming the descent", currlevel, farmable);
			grindFloor = 0;
		}
	}
	lastOrderWhy = "stairs down";
	if (wantDescend)
		return;                     // that order is already being carried out
	if (wantTown)
		return;                     // the walk home is worth more than one more floor
	wantDescend = true;
	wantTown = false;
	stairOrderTick = ticks;
	stairIssuedTick = ticks;
	stairBestDist = 1 << 20;
	stairGoal = Point { -1, -1 };
	char line[128];
	std::snprintf(line, sizeof(line), "bot: looking for the stairs down from level %d", currlevel);
	Trace(line);}

/**
 * @brief True when the breadth-first search can actually reach @p goal from the hero.
 *
 * Picking a counter tile by "nearest free neighbour" is what sent the hero into Pepin's
 * stall: the floor behind the counter is free and walkable but sealed by walls, so the
 * walk turned into a ping-pong against that wall until the visit timed out. Only tiles
 * the route search itself reaches are worth walking to.
 */
bool ReachableTo(Player &player, Point goal)
{
	static std::array<uint32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static uint32_t stamp = 0;
	stamp++;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	const Point start = player.position.future;
	if (!InDungeonBounds(start) || !InDungeonBounds(goal))
		return false;
	if (start == goal)
		return true;
	seen[index(start)] = stamp;
	queue[0] = start;
	size_t head = 0;
	size_t tail = 1;
	while (head < tail) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next))
				continue;
			if (next == goal)
				return true;
			if (seen[index(next)] == stamp)
				continue;
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			if (!door && !IsBarrelBlocker(next) && !PosOkPlayer(player, next))
				continue;
			if (IsUnwantedStair(next))
				continue;
			seen[index(next)] = stamp;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	return false;
}

bool PathTo(Player &player, Point target, bool endspace)
{
	// The breadth-first search below costs several milliseconds and every caller asks again on
	// the next tick, which is what capped the bot near 90 ticks/s. While the route already in
	// walkpath still aims at the same tile, keep walking it instead of searching again - but
	// only while its first step is still a step the hero can take. A monster that walked into
	// that tile after the route was laid made the cache keep a dead route for ever: the hero
	// repeated a refused step, and the chase branch below returned before any re-plan.
	static Point routeTarget { -1, -1 };
	if (player.walkpath[0] != WALK_NONE && target == routeTarget) {
		const Direction first = DirectionForWalkCode(player.walkpath[0]);
		if (first == Direction::NoDirection)
			return false;
		// The engine walks from position.tile, not from the future tile a pending step aims
		// at, and it refuses an east/west step whose corner is solid (PlrDirOK). The old test
		// read the *future* tile and only asked PosOkPlayer, so a corner-cutting step (the
		// engine pathfinder cuts them) looked walkable for ever: the hero stood on one tile
		// while the walk animation restarted every tick - the "walks in circles" report, with
		// thousands of ticks and not one tile of progress.
		const Point next = player.position.tile + first;
		int doorIndex = -1;
		const bool shutDoor = GetDoorIndex(next, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed;
		// A shut door or a barrel on the first step needs an order, not a walk: fall through
		// to the route builder below, which stops there and issues it. An ordinary legal step
		// is simply kept, so the route does not get re-planned every tick.
		if (!shutDoor && !IsBarrelBlocker(next) && CanStep(player, first)) {
			wantsMove = true;
			return true;
		}
	}
	routeTarget = Point { -1, -1 };

	for (int8_t &step : player.walkpath)
		step = WALK_NONE;
	// Search the level ourselves first: the engine pathfinder has a node budget, cuts wall
	// corners and walks straight over a staircase it was never told to take.
	if (!RouteTo(player, target)) {
		MakePlrPath(player, target, endspace);
		PathBlockedByStair(player);
		// The engine pathfinder cuts wall corners, and a route whose first step the engine's
		// own PlrDirOK() refuses is a route the hero animates in place and never walks. Drop
		// it so the waypoint fallbacks below look for a legal first step.
		if (player.walkpath[0] != WALK_NONE) {
			const Direction first = DirectionForWalkCode(player.walkpath[0]);
			if (first == Direction::NoDirection || !CanStep(player, first))
				std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
		}
	}
	if (player.walkpath[0] == WALK_NONE) {
		// FindPath gives up when the goal lies beyond its node budget, which is why a far
		// staircase or vendor used to look unreachable: walk there in legs instead.
		const Point start = player.position.future;
		const int dx = target.x - start.x;
		const int dy = target.y - start.y;
		const int span = std::max(std::abs(dx), std::abs(dy));
		for (int leg = std::min(span, 22); leg >= 3 && player.walkpath[0] == WALK_NONE; leg -= 2) {
			const Point waypoint { start.x + (dx * leg) / span, start.y + (dy * leg) / span };
			MakePlrPath(player, waypoint, true);
			PathBlockedByStair(player);
		}
	}
	if (player.walkpath[0] == WALK_NONE) {
		// The legs above walk straight at the goal and only work in open space. In a
		// labyrinth the route has to be searched: take a waypoint from the breadth-first
		// route and let the engine cover that short leg.
		for (const int steps : { 12, 5, 2 }) {
			const Point waypoint = FloodWaypoint(player, target, steps);
			if (waypoint.x < 0)
				break;
			MakePlrPath(player, waypoint, true);
			PathBlockedByStair(player);
			if (player.walkpath[0] != WALK_NONE)
				break;
		}
	}
	if (player.walkpath[0] == WALK_NONE) {
		// Last resort: one greedy step that shortens the distance, so a wall is walked
		// around leg by leg instead of the errand being declared impossible.
		const Point start = player.position.future;
		Point best {};
		int bestDistance = start.WalkingDistance(target);
		for (const Direction dir : AllDirections) {
			const Point next = start + dir;
			if (!PosOkPlayer(player, next))
				continue;
			if (IsUnwantedStair(next))
				continue;
			if (!devilution::CanStep(start, next))
				continue;               // the engine refuses a step through a solid corner
			const int distance = next.WalkingDistance(target);
			if (distance < bestDistance) {
				bestDistance = distance;
				best = next;
			}
		}
		if (bestDistance < start.WalkingDistance(target))
			MakePlrPath(player, best, true);
	}
	if (player.walkpath[0] == WALK_NONE)
		return false;
	routeTarget = target;

	Point tile = player.position.future;
	size_t length = 0;
	for (const int8_t code : player.walkpath) {
		if (code == WALK_NONE)
			break;
		const Direction dir = DirectionForWalkCode(code);
		if (dir == Direction::NoDirection)
			break;
		tile += dir;
		int doorIndex = -1;
		// A shut door blocks the way even though PosOkPlayer() cannot see objects. The old
		// test also required PosOkPlayer() to be false, so the walkpath kept the step onto
		// the closed door, the engine refused it, the next plan produced the same route, and
		// the hero paced in front of the door for ever. Stop at the first shut door and open
		// it; an open door is ordinary floor.
		if (GetDoorIndex(tile, doorIndex)) {
			const bool shut = doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed;
			if (shut) {
				if (tile == doorIgnored && ticks < doorIgnoreUntil)
					break;              // this door refuses to open: give up on the route
				player.walkpath[length] = WALK_NONE;
				if (length == 0) {
					OperateDoor(player, tile, doorIndex);
					return true;
				}
				break;
			}
		}
		// An unbroken barrel in the way: walk up to it, then smash it on the next order.
		int barrelIndex = -1;
		if (GetBarrelIndex(tile, barrelIndex)) {
			player.walkpath[length] = WALK_NONE;
			if (length == 0) {
				SmashBarrel(player, tile, barrelIndex);
				return true;
			}
			break;
		}
		length++;
	}
	if (length == 0) {
		// Log where the route died: without this the trace only showed "nothing happened".
		if (ticks % 120 == 0)
			TraceFmt("bot: no route to (%d,%d) from (%d,%d) (engine pathfinder and BFS both failed)", target.x, target.y, player.position.tile.x, player.position.tile.y);
		return false;
	}
	wantsMove = true;
	stepsTaken += static_cast<int>(length);
	return true;
}

/** @brief Remember this floor's staircase, so a re-entry can walk straight to it. */
void RememberStair(bool toTown, Point stair)
{
	if (currlevel > MaxDungeonLevel)
		return;
	if (toTown) {
		upStairMemory[currlevel] = stair;
		upStairKnown[currlevel] = true;
	} else {
		downStairMemory[currlevel] = stair;
		downStairKnown[currlevel] = true;
	}
}

/**
 * @brief The remembered staircase, accepted only while a matching trigger still stands there.
 *
 * A regenerated level can move the stairs; validating against the live trigger list keeps a
 * stale memory from sending the hero at a wall.
 */
bool RememberedStair(bool toTown, Point &stair)
{
	if (currlevel > MaxDungeonLevel)
		return false;
	if (!(toTown ? upStairKnown[currlevel] : downStairKnown[currlevel]))
		return false;
	const Point remembered = toTown ? upStairMemory[currlevel] : downStairMemory[currlevel];
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position != remembered)
			continue;
		const bool up = trigs[i]._tmsg == WM_DIABPREVLVL || trigs[i]._tmsg == WM_DIABRTNLVL;
		const bool down = trigs[i]._tmsg == WM_DIABNEXTLVL;
		if ((toTown && up) || (!toTown && down)) {
			stair = remembered;
			return true;
		}
	}
	return false;
}

/** @brief The open town portal standing in town, or (-1,-1) when there is none. */
Point TownPortalInTown()
{
	if (leveltype != DTYPE_TOWN)
		return { -1, -1 };
	for (const Missile &missile : Missiles) {
		if (missile._mitype == MissileID::TownPortal && !missile._miDelFlag)
			return missile.position.tile;
	}
	return { -1, -1 };
}

/**
 * @brief Reject a route that steps on a staircase the bot has not ordered.
 *
 * Clearing the walkpath here lets PathTo fall through to its breadth-first fallback,
 * which knows to route around staircases.
 * @return true when the route was dropped.
 */
bool PathBlockedByStair(Player &player)
{
	Point tile = player.position.future;
	for (const int8_t code : player.walkpath) {
		if (code == WALK_NONE)
			break;
		tile += DirectionForWalkCode(code);
		if (IsUnwantedStair(tile)) {
			std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
			return true;
		}
	}
	return false;
}

/**
 * @brief Breadth-first route over the whole level, written straight into the walkpath.
 *
 * The engine pathfinder gives up beyond its node budget and happily cuts wall corners, so
 * the bot searches the level itself: every reachable tile is considered, a diagonal step
 * needs both of its corner tiles free, and a staircase the bot did not order is skipped.
 */
bool RouteTo(Player &player, Point goal)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> prev;
	static std::array<uint32_t, MAXDUNX * MAXDUNY> visited;
	static std::array<Point, MAXDUNX * MAXDUNY> queue;
	static uint32_t stamp = 0;

	const Point start = player.position.tile;
	if (!InDungeonBounds(start) || !InDungeonBounds(goal) || start == goal)
		return false;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	++stamp;
	size_t head = 0;
	size_t tail = 0;
	queue[tail++] = start;
	visited[index(start)] = stamp;
	prev[index(start)] = -1;

	bool found = false;
	while (head < tail && !found) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || visited[index(next)] == stamp)
				continue;
			if (IsUnwantedStair(next))
				continue;
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			// A shut door counts as floor for the search. Cutting it out here meant every
			// room in the dungeon sat behind a closed door the router refused to cross, so
			// far staircases and vendors came back "no route" while they were plainly
			// walkable. The walkpath build below stops at the first shut door, and the door
			// handler opens it, so the route is still walked panel by panel.
			(void)doorIndex;
			if (!door && !IsBarrelBlocker(next) && next != goal && !PosOkPlayer(player, next))
				continue;
			// A diagonal step cuts its corner when either side tile is solid; the engine
			// refuses such a step, and the hero only bumps the wall trying to take it.
			if (!devilution::CanStep(tile, next))
				continue;
			visited[index(next)] = stamp;
			prev[index(next)] = static_cast<int32_t>(index(tile));
			queue[tail++] = next;
			if (next == goal) {
				found = true;
				break;
			}
		}
	}
	if (!found)
		return false;

	// The whole route, goal first. It used to be cut at MaxPathLength entries, which meant
	// the chain stopped near the goal and never reached the hero: the code below then
	// joined the hero straight to a tile twenty-odd steps away and walked a fabricated
	// first leg followed by the last few steps of the real route. Any errand further than
	// 25 tiles (most stairs, most vendors) was routed that way.
	static std::array<Point, MAXDUNX * MAXDUNY> chain {};
	int length = 0;
	for (int32_t at = static_cast<int32_t>(index(goal)); at >= 0; at = prev[static_cast<size_t>(at)]) {
		chain[length++] = Point { at % MAXDUNX, at / MAXDUNX };
		if (at == static_cast<int32_t>(index(start)) || length >= static_cast<int>(chain.size()))
			break;
	}
	if (length < 2 || chain[length - 1] != start)
		return false;

	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	Point from = start;
	int count = 0;
	// Keep the steps nearest the hero: the walkpath is walked from this end, so a long
	// route is walked in legs of MaxPathLength-1 steps instead of losing its beginning.
	const int lastStep = std::max(0, (length - 1) - (static_cast<int>(MaxPathLength) - 1));
	for (int i = length - 2; i >= lastStep && count < static_cast<int>(MaxPathLength) - 1; i--) {
		const Direction dir = GetDirection(from, chain[i]);
		if (dir == Direction::NoDirection)
			break;
		player.walkpath[count++] = WalkCode[static_cast<size_t>(dir)];
		from = chain[i];
	}
	player.walkpath[count] = WALK_NONE;
	return count > 0;
}

/**
 * @brief Shortest route over walkable tiles, handed out as a waypoint a few steps ahead.
 *
 * The engine pathfinder gives up once the goal lies beyond its node budget, and the
 * greedy step below is blind: it only walks to strictly nearer tiles, so a staircase
 * behind a wall (enter the room from the other side) looked unreachable and the bot
 * counted hundreds of refused steps. A breadth-first search over the whole map always
 * knows the way, and the engine then only has to cover a short leg to the waypoint.
 */
Point FloodWaypoint(Player &player, Point target, int steps)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static std::array<Point, MAXDUNX * MAXDUNY> prev {};
	static int32_t searchId = 0;
	searchId++;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	const Point start = player.position.future;
	if (!InDungeonBounds(start) || !InDungeonBounds(target))
		return { -1, -1 };

	seen[index(start)] = searchId;
	prev[index(start)] = start;
	queue[0] = start;
	size_t head = 0;
	size_t tail = 1;
	Point reached { -1, -1 };
	while (head < tail) {
		const Point tile = queue[head++];
		if (tile == target || tile.WalkingDistance(target) <= 1) {
			reached = tile;
			break;
		}
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || seen[index(next)] == searchId)
				continue;
			// A shut door is passable for the search: the walkpath is cut at the first
			// closed door below, so the hero opens it before walking through. Refusing
			// doors here made every room behind a shut door look unreachable.
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			// An unbroken barrel can be smashed, so the ground behind it is not sealed.
			const bool barrel = IsBarrelBlocker(next);
			// The goal itself may be a staircase tile an object sits on, so let the
			// search enter it even when the engine refuses to stand there.
			if (!door && !barrel && !PosOkPlayer(player, next) && next != target)
				continue;
			if (IsUnwantedStair(next))
				continue;
			seen[index(next)] = searchId;
			prev[index(next)] = tile;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	if (reached.x < 0)
		return { -1, -1 };

	Point chain[128];
	int length = 0;
	for (Point tile = reached; tile != start && length < 128; tile = prev[index(tile)])
		chain[length++] = tile;
	if (length == 0)
		return { -1, -1 };
	const int pick = std::min(length, steps) - 1;
	const Point waypoint = chain[length - 1 - pick];
	return waypoint == start ? Point { -1, -1 } : waypoint;
}

std::array<Point, MaxDungeonLevel + 1> downStairMemory {};
std::array<Point, MaxDungeonLevel + 1> upStairMemory {};
std::array<bool, MaxDungeonLevel + 1> downStairKnown {};
std::array<bool, MaxDungeonLevel + 1> upStairKnown {};

} // namespace devilution::bot
