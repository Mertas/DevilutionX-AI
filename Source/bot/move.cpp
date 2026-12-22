/**
 * @file bot/move.cpp
 *
 * Implementation of the pure movement questions.
 */
#include "bot/move.h"

#include "missiles.h"

#include <cstdio>

#include "bot/items.h"

#include "bot/strategy.h"

#include "bot/monsters.h"

#include "bot/level.h"

#include "bot/trace.h"

#include "utils/log.hpp"

#include "diablo.h"
#include "multi.h"

#include "bot/town.h"

#include "bot/shops.h"

#include "bot/objects.h"

#include "bot/loot.h"

#include "bot/explore.h"

#include "bot/doors.h"

#include "bot/combat.h"

#include "bot/settings.h"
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

bool StepInFlight(const Player &player)
{
	// A step stays in flight until the engine lands it. At the last frame the tile has not
	// moved yet: DoWalk() copies position.temp into position.tile on the following pass, so
	// anything that rewrites position.temp at that moment (a ranged aim) becomes the tile the
	// hero lands on. A walk queued but not begun holds the same tile in temp.
	return player.isWalking() || player.destAction == ACTION_WALK;
}

bool FinishStep(Player &player)
{
	static int waitSince = -1;
	if (!StepInFlight(player)) {
		waitSince = -1;
		return false;
	}
	if (waitSince < 0)
		waitSince = ticks;
	// A step the engine never starts (blocked, refused on every frame) would park the bot for
	// good: drop the order after two seconds and let the caller decide again next tick.
	if (ticks - waitSince > 40) {
		Trace("bot: step never landed, dropping the walk order");
		player.Stop();
		waitSince = -1;
		return false;
	}
	// Wait for the walk to play out. The old body snapped currentFrame to the last frame and
	// cleared walkpath, so the engine landed position.temp on its very next pass: the hero
	// jumped a whole tile with no walk frames drawn. That is the "the bot teleports by tiles"
	// report, once for every interrupted step. Parking the bot for the remaining frames costs a
	// few ticks and moves the sprite the way the game itself does.
	// A walk that works is not news: once the panel received every TraceFmt line, this
	// message fired every second of every walk and pushed the decisions out of the buffer.
	// Ten seconds is often enough to see a step that hangs; the watchdog names a real stall.
	static int lastLog = -1000;
	if (ticks - lastLog > 200) {
		lastLog = ticks;
		TraceFmt("bot: step in flight (pmode=%d frame=%d/%d), waiting for it to land",
		    static_cast<int>(player._pmode), static_cast<int>(player.AnimInfo.currentFrame),
		    static_cast<int>(player.AnimInfo.numberOfFrames));
	}
	return true;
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
		if (!portal.open)
			continue;
		// A portal cast inside a set level (the Chamber of Bone) carries setlvl, and the old
		// check skipped exactly those: the hero had just opened a town portal and then walked to
		// the stairs instead of stepping into it. A set-level portal of this level is still the way
		// home from here.
		if (portal.level == currlevel && (!portal.setlvl || setlevel))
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
	return normal || runtimeNormalMode;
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

namespace {
bool WalkStepAllowed(Point from, Point to);
bool ReachStepOpen(const Player &player, Point from, Point to);
} // namespace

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
			// never be walked onto: reaching it still means the hero can bite.
			if (next == target)
				return true;
			// The same walk a route takes: a shut door is opened, a barrel smashed, and a
			// living monster is a fight rather than a wall (ReachStepOpen). PosOkPlayer() here
			// made a pack in a passage seal the ground behind it, so every monster past the
			// pack read as "no chase" and the floor as empty.
			if (!ReachStepOpen(player, tile, next) || !devilution::CanStep(tile, next))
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
	// Mid-step the engine has already taken entry 0 out of the queue and the hero's own tile is
	// still the one behind, so a run written here starts one step early. When the new plan points
	// back the way he came - the trace read "the corner blocks the step: (74,83) to (73,84),
	// future (75,84)" while the hero was actually stepping east - he walks the same tile back and
	// forth, which is the pacing the player sees as teleporting. The queued run is already planned
	// from a real tile: let it play, and plan again from the tile he lands on.
	if (player.isWalking())
		return;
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
		// step in place while the bot keeps the run in the walkpath. Ask the same rule the
		// router plans with (WalkStepAllowed, the near-corner test PlrDirOK applies), not
		// engine/path.h's CanStep, which checks the far corners and waves the step through.
		if (!InDungeonBounds(next) || IsUnwantedStair(next) || !PosOkPlayer(player, next) || !WalkStepAllowed(tile, next))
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
	// The Chamber of Bone entrance is not in the game's trigger list: the engine enters the set
	// level when the hero *stands* on Quests[Q_SCHAMB].position. Without this the sweep walked
	// across it by accident, the bot entered the chamber, was told to leave again and re-entered
	// - the "walks in a little, comes back" loop. The quest errand steps onto it deliberately.
	if (!setlevel && Quests[Q_SCHAMB]._qactive != QUEST_NOTAVAIL && Quests[Q_SCHAMB]._qslvl != 0
	    && currlevel == Quests[Q_SCHAMB]._qlevel && position == Quests[Q_SCHAMB].position)
		return true;
	// The Skeleton King's lair and the poisoned-water cave are entered the same way (the hero
	// stands on the quest tile), and so is Lazarus's pentagram once the staff has been handed
	// over. The quest errands step on these tiles deliberately; nothing else may wander over.
	const auto standingTile = [&position](quest_id q) {
		return !setlevel && currlevel == Quests[q]._qlevel && Quests[q]._qslvl != 0
		    && position == Quests[q].position;
	};
	if (standingTile(Q_SKELKING) && Quests[Q_SKELKING]._qactive != QUEST_NOTAVAIL)
		return true;
	if (standingTile(Q_PWATER) && Quests[Q_PWATER]._qactive != QUEST_NOTAVAIL)
		return true;
	if (standingTile(Q_BETRAYER) && Quests[Q_BETRAYER]._qvar1 >= 3)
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
	// Standing-tile set levels (King's lair, poisoned cave, pentagram) must not be crossed by
	// routes: live ones would warp the hero mid-route, finished ones would walk him back in
	// for nothing. The quest errands step on these tiles deliberately (the goal tile is
	// exempt in RouteStepCost); everything else walks around.
	if (!setlevel) {
		const auto liveTile = [&position](quest_id q) {
			if (currlevel != Quests[q]._qlevel || Quests[q]._qslvl == 0 || position != Quests[q].position)
				return false;
			if (Quests[q]._qactive == QUEST_NOTAVAIL || Quests[q]._qactive == QUEST_DONE)
				return false;
			return q != Q_BETRAYER || Quests[q]._qvar1 >= 3;
		};
		const auto finishedTile = [&position](quest_id q) {
			return currlevel == Quests[q]._qlevel && Quests[q]._qslvl != 0
			    && Quests[q]._qactive == QUEST_DONE && position == Quests[q].position;
		};
		if (liveTile(Q_SKELKING) || liveTile(Q_PWATER) || liveTile(Q_BETRAYER)
		    || finishedTile(Q_SKELKING) || finishedTile(Q_PWATER) || finishedTile(Q_BETRAYER))
			return true;
	}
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

/**
 * @brief Trace a picture of the tiles around the stairs, marking what refuses the router.
 *
 * A line saying "no route to the stairs: exhausted after 3285 tiles" cannot tell a wall from a
 * crowd, and the two need opposite answers: a wall wants the quest gate opened or a door broken,
 * a crowd wants a fight. The picture settles it in one run.
 */
void TraceStairsProbe(Point stairs)
{
	const Player *player = MyPlayer;
	if (player == nullptr)
		return;
	const Point self = player->position.tile;
	TraceFmt("bot: stairs probe around (%d,%d) with the hero at (%d,%d)", stairs.x, stairs.y, self.x, self.y);
	constexpr int Radius = 9;
	for (int y = stairs.y - Radius; y <= stairs.y + Radius; y++) {
		char row[2 * Radius + 2] = {};
		for (int x = stairs.x - Radius; x <= stairs.x + Radius; x++) {
			char mark = ' ';
			if (InDungeonBounds(Point { x, y })) {
				const Point tile { x, y };
				if (tile == stairs)
					mark = 'S';
				else if (tile == self)
					mark = '@';
				else if (!IsTileWalkable(tile))
					mark = '#';
				else if (FindMonsterAtPosition(tile) != nullptr)
					mark = 'M';
				else
					mark = ReachDistance(tile) >= 0 ? 'o' : '.';
			}
			row[x - (stairs.x - Radius)] = mark;
		}
		TraceFmt("bot: probe [%s]", row);
	}
}

namespace {

/** @brief Name what stands on a tile for the refusal report. @p buffer backs the monster case. */
const char *TileWord(Point tile, char *buffer, size_t size)
{
	if (!InDungeonBounds(tile))
		return "off the map";
	if (!IsTileWalkable(tile))
		return "wall";
	if (const Monster *monster = FindMonsterAtPosition(tile)) {
		std::snprintf(buffer, size, "monster %d", static_cast<int>(monster - Monsters));
		return buffer;
	}
	int objectIndex = -1;
	if (GetDoorIndex(tile, objectIndex))
		return "closed door";
	if (FindObjectAtPosition(tile) != nullptr)
		return "object";
	return ReachDistance(tile) >= 0 ? "free" : "free, no route";
}

/** @brief One character for the probe map: what stands there and whether the router can reach it. */
char TileMark(Point tile, Point self)
{
	if (!InDungeonBounds(tile))
		return ' ';
	if (tile == self)
		return '@';
	if (!IsTileWalkable(tile))
		return '#';
	if (FindMonsterAtPosition(tile) != nullptr)
		return 'M';
	int objectIndex = -1;
	if (GetDoorIndex(tile, objectIndex))
		return 'D';
	if (FindObjectAtPosition(tile) != nullptr)
		return 'O';
	return ReachDistance(tile) >= 0 ? '+' : '.';
}

} // namespace

/**
 * @brief Say what surrounds the hero when a step is refused: the four sides in words, then the map.
 *
 * The stair probe answers "why is the staircase unreachable"; this one answers the same for the
 * hero himself, at the moment a walk stopped working. Numbers cannot: "stood on (61,64) for
 * forty ticks" reads the same whether a wall, a barrel, a closed door or a monster body was in
 * the way, and the four need four different answers. The compass line goes to the panel log,
 * the 13x13 map only to the trace file (the panel filter drops "bot: probe" rows).
 */
void TraceAround(Point centre, const char *title)
{
	const Player *player = MyPlayer;
	if (player == nullptr)
		return;
	const Point self = player->position.tile;
	constexpr int Radius = 6;
	char north[32];
	char east[32];
	char south[32];
	char west[32];
	TraceFmt("bot: %s at (%d,%d), pmode=%d walk0=%d dir=%d: N (%d,%d) %s | E (%d,%d) %s | S (%d,%d) %s | W (%d,%d) %s",
	    title, self.x, self.y, static_cast<int>(player->_pmode), static_cast<int>(player->walkpath[0]), static_cast<int>(player->_pdir),
	    self.x, self.y - 1, TileWord(Point { self.x, self.y - 1 }, north, sizeof(north)),
	    self.x + 1, self.y, TileWord(Point { self.x + 1, self.y }, east, sizeof(east)),
	    self.x, self.y + 1, TileWord(Point { self.x, self.y + 1 }, south, sizeof(south)),
	    self.x - 1, self.y, TileWord(Point { self.x - 1, self.y }, west, sizeof(west)));
	int walls = 0;
	int monsters = 0;
	int doors = 0;
	int objects = 0;
	int free = 0;
	TraceFmt("bot: probe %s - legend @hero #wall Mmonster Ddoor Oobject +reachable .no-route", title);
	for (int y = centre.y - Radius; y <= centre.y + Radius; y++) {
		char row[2 * Radius + 1] = {};
		for (int x = centre.x - Radius; x <= centre.x + Radius; x++) {
			const char mark = TileMark(Point { x, y }, self);
			row[x - (centre.x - Radius)] = mark;
			if (mark == '#')
				walls++;
			else if (mark == 'M')
				monsters++;
			else if (mark == 'D')
				doors++;
			else if (mark == 'O')
				objects++;
			else if (mark == '+' || mark == '@')
				free++;
		}
		TraceFmt("bot: probe y=%2d [%s]", y, row);
	}
	TraceFmt("bot: %s: in the %dx%d tiles around the hero walls=%d monsters=%d doors=%d objects=%d free=%d",
	    title, 2 * Radius + 1, 2 * Radius + 1, walls, monsters, doors, objects, free);
}

bool StairErrand(Player &player)
{
	static const int downMessages[] = { WM_DIABNEXTLVL };
	static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
	if (!wantTown && !wantDescend)
		return false;
	// A body at arm's length outranks the walk to the stairs. The errand used to own the tick
	// while the pack closed in: in trace-next6 the hero stood at 41 % health with six carvers
	// inside two tiles, ordered every tick to a staircase the pathfinder could not reach (the
	// monsters themselves stood on the walkable tiles), never lifted the bow for a hundred
	// ticks, and died. The errand stands down while something alive is within two tiles - but
	// not when the hero's own town portal is already up, because walking into it is the way out.
	const bool portalUp = wantTown && TownPortalOnThisFloor().x >= 0;
	if (!portalUp && ThreatWithin(player, 2) >= 0) {
		if (ticks % 120 == 0)
			TraceFmt("bot: stair errand stands down, a monster is within two tiles");
		return false;
	}
	const bool toTown = wantTown;
	// A quest set level (the Poisoned Water Supply, the Chamber of Bone, ...) has no stairs down:
	// the exit is the up stairs back to the floor it was entered from. Searching for a down stair
	// there pointed at nothing, and the hero circled the level until the floor was written off.
	const bool wantUp = toTown || setlevel != 0;
	Point stair {};
	// A remembered staircase comes first: the layout is stable for the level seed, so after
	// a town trip this walks straight to the way down instead of re-exploring the floor.
	// The hero's own town portal stands on this floor when the trip home was planned with a
	// scroll: stepping into it is the way home. It is a missile, not a trig, so the stair
	// search cannot find it and it comes first here.
	const Point portalHome = toTown ? TownPortalOnThisFloor() : Point { -1, -1 };
	const Point portalBack = (!toTown && leveltype == DTYPE_TOWN) ? TownPortalInTown() : Point { -1, -1 };
	const bool remembered = portalHome.x < 0 && portalBack.x < 0 && RememberedStair(wantUp, stair);
	bool found = portalHome.x >= 0 || portalBack.x >= 0 || remembered
	    || (wantUp ? FindStair(player, upMessages, 2, stair) : FindStair(player, downMessages, 1, stair));
	if (portalHome.x >= 0)
		stair = portalHome;
	if (portalBack.x >= 0) {
		stair = portalBack;
		if (ticks % 600 == 0)
			TraceFmt("bot: back to the dungeon through the town portal at (%d,%d)", portalBack.x, portalBack.y);
	}
	if (found && !remembered)
		RememberStair(wantUp, stair);
	if (!found) {
		// Arena halls have no upstairs: the way home is a portal, and the engine-call fallback
		// below is exactly the "the bot suddenly teleported to town" the player saw mid-run.
		// Retry the cast while a scroll is left (a fight interrupts it mid-animation), then
		// give the trip up instead of yanking the hero out of the hall.
		if (gbArenaMode && toTown) {
			if (CountPortalScrolls(player) > 0 && ticks - stairOrderTick <= StairGiveUpTicks * 4) {
				static int lastArenaCast = -100000;
				if (ticks - lastArenaCast > 90 && OpenTownPortal(player)) {
					lastArenaCast = ticks;
					Trace("bot: arena - the town portal is not up yet, casting it again");
				}
				return false;
			}
			Trace("bot: arena - no portal home this time, staying in the hall");
			wantTown = false;
			wantDescend = false;
			stairGoal = Point { -1, -1 };
			return false;
		}
		// A floor with no such staircase at all can never satisfy the order on foot. The old
		// code simply returned "nothing to walk to" for ever, so the bot that had reached
		// the bottom of the dungeon (level 16 has no stairs down) sat on it until the run
		// ended, and a town without its down trigger was just as final. After the grace the
		// engine call finishes the trip, exactly as it does for unreachable stairs.
		if (ticks - stairIssuedTick > StairGiveUpTicks) {
			if (toTown) {
				Trace("bot: this level has no way up, climbing out by the engine call");
				SettleForLevelChange(player);
				RequestTown(player);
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
			TraceFmt("bot: no %s stairs on level %d", wantUp ? "way up" : "way down", currlevel);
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
			RequestTown(player);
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
	// A floor that is already over the hard cap is pushed through: better to walk through the
	// crowd to the stairs than to stand in it and trade blows with monsters whose blows never land.
	const bool pushThrough = !toTown && (skipSweepAfterTown || levelTicks > LevelLimit);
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
	// Orthogonally OR diagonally next to it. A diagonal neighbour has a walking distance of 2,
	// so the old == 1 test left the hero standing beside her own town portal (a portal opens in
	// front of the hero, which is often a diagonal) with the errand waiting for a route that was
	// never planned from that tile.
	const int stairDx = std::abs(static_cast<int>(player.position.tile.x) - static_cast<int>(stair.x));
	const int stairDy = std::abs(static_cast<int>(player.position.tile.y) - static_cast<int>(stair.y));
	if (toTown) {
		// Once per tile change (or every 120 ticks): the per-tick copy turned one frozen
		// walk home into hundreds of identical lines that hid the rest of the log.
		static Point stairTraceTile { -1, -1 };
		static int stairTraceTick = -1000;
		if (player.position.tile != stairTraceTile || ticks - stairTraceTick >= 120) {
			stairTraceTile = player.position.tile;
			stairTraceTick = ticks;
			TraceFmt("bot: stair errand: portal=(%d,%d) hero=(%d,%d) walking=%d threat=%d busy=%d", stair.x, stair.y,
			    player.position.tile.x, player.position.tile.y, player.position.tile.WalkingDistance(stair), meleeThreat,
			    IsBusy(player) ? 1 : 0);
		}
	}
	if (stairDx <= 1 && stairDy <= 1 && !IsBusy(player)) {
		const Direction dir = GetDirection(player.position.tile, stair);
		const bool walkable = PosOkPlayer(player, stair);
		// A portal is a missile, not a piece of terrain, and the engine lets the hero walk into
		// it even when the tile reports itself as taken (an item pile, a corpse, the portal's own
		// presence). Only a real monster on the tile is a reason to stay: it has to be killed
		// first, which the combat code does anyway.
		const bool monsterOnStair = FindMonsterAtPosition(stair) != nullptr;
		// The engine's corner rule has the last word here too. A diagonal last step
		// between two solid corners is refused by PlrDirOK, so the hero stays in PM_STAND
		// while this branch rewrote the same refused step every tick - the trace read
		// "the corner blocks the step: (40,43) to (39,44)" over and over with the hero
		// standing beside her own portal. When the engine refuses the step, fall through
		// to the route planning below: the pathfinder walks around the corner and the
		// next tick takes the side step in.
		const bool stepOk = dir != Direction::NoDirection && PlrDirOK(player, dir);
		if (!stepOk && dir != Direction::NoDirection && ticks % 120 == 0)
			TraceFmt("bot: the last step onto the %s at (%d,%d) is refused, walking around", toTown ? "portal" : "stair", stair.x, stair.y);
		if (stepOk && (walkable || !monsterOnStair)) {
			if (!walkable && ticks % 120 == 0)
				TraceFmt("bot: the %s tile (%d,%d) is not walkable, stepping into it anyway", toTown ? "portal" : "stair", stair.x, stair.y);
			player.walkpath[0] = WalkCode[static_cast<size_t>(dir)];
			player.walkpath[1] = WALK_NONE;
			wantsMove = true;
			stepsTaken += 1;
			return true;
		}
		if (monsterOnStair && ticks % 120 == 0)
			TraceFmt("bot: a monster stands on the %s tile (%d,%d), clearing it first", toTown ? "portal" : "stair", stair.x, stair.y);
	}
	// A route that exists is not progress. The planner happily re-issues a walk through a
	// shut door or around a pocket, the hero paces the same tiles, experience stands still
	// and the floor is never left. No improvement in distance for a long window means the
	// walk is hopeless and the engine's level change is the way out.
	if (ticks - stairOrderTick > StairGiveUpTicks * 3) {
		Trace(toTown ? "bot: the walk home makes no progress, forcing the climb out" : "bot: the walk to the stairs makes no progress, forcing the level change");
		if (toTown) {
			SettleForLevelChange(player);
			RequestTown(player);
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
		RequestTown(player);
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
	// Arena floors are left through the portal that opens when the hall is cleared; a forced
	// level change would skip the fight and the difficulty ramp the mode is built on.
	if (gbArenaMode) {
		Trace("bot: arena floor, no engine descent - waiting for the portal");
		return;
	}
	// A set level (the Chamber of Bone and the other side areas) has no down stairs: a forced
	// level change from inside it walked the hero straight out of the chamber and three floors
	// down. Its own way back is handled by the tick, never by a descend call.
	if (setlevel) {
		Trace("bot: inside a set level, taking the way back instead of a descend call");
		return;
	}
	lastOrderWhy = "force descend";
	if (NormalMode() && currlevel >= BotTargetLevel()) {
		goalReached = true;
		Trace("bot: GOAL reached, no forced descent past the target");
		return;
	}
	// Endless mode: keep going down; past the last level the dungeon starts over.
	int maxLevel = BotMaxLevel();
	if (const char *maxEnv = std::getenv("DEVX_BOT_MAXLVL"); maxEnv != nullptr) {
		const int value = ParseBotEnvInt(maxEnv, -1);
		if (value >= 1 && value <= maxLevel)
			maxLevel = value;
	}
	int nextLevel = currlevel + 1;
	if (NormalMode()) {
		// Normal mode: town goes back to the deepest floor reached, and the goal depth ends
		// the line instead of starting the dungeon over.
		nextLevel = (currlevel == 0) ? savedLevel : currlevel + 1;
		if (nextLevel > BotTargetLevel())
			nextLevel = BotTargetLevel();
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
	if (gbArenaMode) {
		if (leveltype == DTYPE_TOWN) {
			// Arena: town is a supply stop, not the end of the run. ArenaReturnToHall put the
			// run's pad into Portals[] when the town level loaded; with the town errand cleared
			// and the descend order up, StairErrand walks into that pad (move.cpp:511) and the
			// engine carries the hero back to the hall. Refusing here - as this did - left the
			// hero standing in Tristram until the run's clock ran out.
			wantTown = false;
			if (!wantDescend) {
				wantDescend = true;
				stairIssuedTick = ticks;
				TraceFmt("bot: arena: town trip done, walking back to the portal pad");
			}
			return;
		}
		// Arena: a hall has no stairs down. It is left through the staircase that appears
		// with the last corpse; a forced engine descent here would skip the fight.
		wantDescend = false;
		return;
	}
	// A side area (the Chamber of Bone and the other set levels) has no way down: the engine keeps
	// the floor number it was entered from, so the descend order kept firing there and the log
	// filled with "no way down stairs on level 2" while the hero stood still.
	if (setlevel) {
		wantDescend = false;
		return;
	}
	// The run has a goal depth. Reaching it means the descent is over: go home and idle
	// never dive past the target (the old behaviour kept going to level 16 and died there).
	if (NormalMode() && (currlevel >= BotTargetLevel() || (currlevel == 0 && savedLevel >= BotTargetLevel()))) {
		if (!goalReached) {
			goalReached = true;
			TraceFmt("bot: GOAL: target level %d reached, staying home instead of going deeper", BotTargetLevel());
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

// ===== One pathfinder =====
//
// Every route the bot walks comes out of this function. It used to come out of four builders
// (a whole-level BFS, the engine's MakePlrPath, a "walk to a waypoint" leg generator and a
// greedy step) and a cache that trusted all of them. When one of them produced a step the
// engine refused - a corner cut, a step computed from the wrong origin tile - the hero
// animated on the spot for thousands of ticks while the bot rewrote the same path.
//
// The rules now live in one A*: the engine's own step geometry (devilution::CanStep), doors
// and barrels as priced detours, level triggers excluded, and a goal tile that may be
// occupied (the monster the hero wants to hit). The path is written from position.tile - the
// tile the engine walks from - and stops before the first door or barrel, which is issued as
// an action instead.

namespace {

/** @brief Maximum nodes one search may expand; the whole level is ~12k tiles. */
constexpr int RouteMaxNodes = 12000;

/**
 * @brief The engine's walk geometry evaluated from a hypothetical tile.
 *
 * This is the rule HandleWalkMode() applies through PlrDirOK(): an east/west step needs its
 * near corner free. engine/path.h's CanStep() is NOT the same rule - it checks the far
 * corners and is only the pathfinder's heuristic - so using it here refused most town streets
 * ("no route to the counter side" while the hero stood in the open).
 */
bool WalkStepAllowed(Point from, Point to)
{
	const Direction dir = GetDirection(from, to);
	if (dir == Direction::NoDirection || from + dir != to)
		return false;
	if (dir == Direction::East && IsTileSolid(from + Direction::SouthEast))
		return false;
	if (dir == Direction::West && IsTileSolid(from + Direction::SouthWest))
		return false;
	return true;
}

/** @brief Cost of one step, or -1 when the step cannot be walked at all. */
int RouteStepCost(const Player &player, Point from, Point to, Point goal, bool ignoreBlocked, bool fightThrough)
{
	const int dx = std::abs(to.x - from.x);
	const int dy = std::abs(to.y - from.y);
	const int baseCost = (dx != 0 && dy != 0) ? 14 : 10;
	if (!WalkStepAllowed(from, to))
		return -1;                  // the engine refuses a step through a solid corner
	if (to == goal) {
		// The goal may be the tile a monster or a chest stands on: the hero stops next to it
		// and swings/opens. Only a real wall disqualifies it.
		return IsTileWalkable(to) || IsBarrelBlocker(to) ? baseCost : -1;
	}
	if (IsUnwantedStair(to))
		return -1;                  // stepping on it would change the floor
	int doorIndex = -1;
	if (GetDoorIndex(to, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed)
		return baseCost + 12;       // a shut door costs one extra action, not the route
	if (IsBarrelBlocker(to))
		return baseCost + 8;        // a barrel is smashed on the way
	if (!ignoreBlocked && IsBlocked(to))
		return -1;                  // the bot wrote this tile off (a step the engine never started)
	if (!PosOkPlayer(player, to)) {
		// A live monster is not a wall: the hero walks up and swings at it. Left as a wall it
		// cuts the floor in two - one blocker in a one-tile corridor made every southern room
		// unreachable ("no route ... exhausted after 547 tiles") while the stairs sat there.
		if (fightThrough && IsTileWalkable(to) && FindMonsterAtPosition(to) != nullptr)
			return baseCost + 40;   // the toll keeps a crowd's tile a last resort
		return -1;                  // a wall or another player
	}
	return baseCost;
}

uint16_t RouteDistance(Point a, Point b)
{
	const int dx = std::abs(a.x - b.x);
	const int dy = std::abs(a.y - b.y);
	return static_cast<uint16_t>(10 * (dx + dy) - 6 * std::min(dx, dy));
}

struct RouteNode {
	uint16_t cost;
	uint16_t estimate;
	int32_t index;
};

/** @brief Binary min-heap over the A* frontier, with lazy duplicate removal. */
struct RouteQueue {
	std::array<RouteNode, RouteMaxNodes * 8> nodes {};
	int size = 0;

	void Clear() { size = 0; }
	bool Empty() const { return size == 0; }
	void Push(RouteNode node)
	{
		int at = size++;
		nodes[static_cast<size_t>(at)] = node;
		while (at > 0) {
			const int parent = (at - 1) / 2;
			if (nodes[static_cast<size_t>(parent)].estimate <= nodes[static_cast<size_t>(at)].estimate)
				break;
			std::swap(nodes[static_cast<size_t>(parent)], nodes[static_cast<size_t>(at)]);
			at = parent;
		}
	}
	RouteNode Pop()
	{
		const RouteNode top = nodes[0];
		nodes[0] = nodes[static_cast<size_t>(--size)];
		int at = 0;
		while (true) {
			const int left = at * 2 + 1;
			const int right = left + 1;
			int best = at;
			if (left < size && nodes[static_cast<size_t>(left)].estimate < nodes[static_cast<size_t>(best)].estimate)
				best = left;
			if (right < size && nodes[static_cast<size_t>(right)].estimate < nodes[static_cast<size_t>(best)].estimate)
				best = right;
			if (best == at)
				break;
			std::swap(nodes[static_cast<size_t>(best)], nodes[static_cast<size_t>(at)]);
			at = best;
		}
		return top;
	}
};

std::array<uint16_t, MAXDUNX * MAXDUNY> routeCost {};
std::array<int32_t, MAXDUNX * MAXDUNY> routeParent {};
std::array<uint32_t, MAXDUNX * MAXDUNY> routeSeen {};
uint32_t routeStamp = 0;
RouteQueue routeQueue;
/**
 * @brief The last route, goal first, as tiles.
 *
 * It has to hold a whole-level path: a 25-tile stack buffer cut long detours (Tristram's
 * river is one) and the reconstruction then failed with "chain" although A* had found the
 * way - the hero stood in town while its errand tried counter sides one after another.
 */
std::array<Point, MAXDUNX * MAXDUNY> routeChain {};
/** @brief Tiles the last search expanded: reported when a route fails. */
int routeExpanded = 0;
/** @brief Why the last search gave up (diagnostic only). */
const char *routeFail = "?";

} // namespace

/**
 * @brief A* from the hero's tile to @p goal (or next to it when @p endspace).
 *
 * Fills player.walkpath with the steps that can be walked right now and reports the tile the
 * route stops at: the goal, or the first door/barrel on the way (the caller issues the action).
 * @return false when there is no route at all.
 */
bool FindRoute(Player &player, Point goal, bool endspace, Point &stopAt, bool ignoreBlocked = false, bool fightThrough = false)
{
	const Point start = player.position.tile;
	stopAt = Point { -1, -1 };
	if (!InDungeonBounds(start) || !InDungeonBounds(goal))
		return false;
	const auto index = [](Point p) { return static_cast<int32_t>(p.x + p.y * MAXDUNX); };
	++routeStamp;
	routeQueue.Clear();
	routeCost[static_cast<size_t>(index(start))] = 0;
	routeParent[static_cast<size_t>(index(start))] = -1;
	routeSeen[static_cast<size_t>(index(start))] = routeStamp;
	routeQueue.Push(RouteNode { 0, RouteDistance(start, goal), index(start) });
	routeExpanded = 0;
	Point reached { -1, -1 };
	while (!routeQueue.Empty() && routeExpanded < RouteMaxNodes) {
		const RouteNode node = routeQueue.Pop();
		const auto at = static_cast<size_t>(node.index);
		if (routeSeen[at] != routeStamp || routeCost[at] != node.cost)
			continue;               // a better route to this tile was pushed since
		const Point tile { static_cast<WorldTileCoord>(node.index % MAXDUNX), static_cast<WorldTileCoord>(node.index / MAXDUNX) };
		++routeExpanded;
		// endspace means "get next to it" - but the start tile must not count: the
		// route came back with no steps, PathTo said "no route", and the sweep never
		// entered the next patch while frontiers and rooms were written off as
		// unreachable. Exact arrival still wins.
		if (tile == goal || (endspace && tile != start && tile.WalkingDistance(goal) <= 1)) {
			reached = tile;
			break;
		}
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next))
				continue;
			const int cost = RouteStepCost(player, tile, next, goal, ignoreBlocked, fightThrough);
			if (cost < 0)
				continue;
			const auto nextIndex = static_cast<size_t>(index(next));
			const uint16_t candidate = static_cast<uint16_t>(node.cost + cost);
			if (routeSeen[nextIndex] == routeStamp && candidate >= routeCost[nextIndex])
				continue;
			routeSeen[nextIndex] = routeStamp;
			routeCost[nextIndex] = candidate;
			routeParent[nextIndex] = node.index;
			routeQueue.Push(RouteNode { candidate, static_cast<uint16_t>(candidate + RouteDistance(next, goal)), index(next) });
		}
	}
	if (reached.x < 0) {
		routeFail = routeExpanded >= RouteMaxNodes ? "node cap" : "exhausted";
		return false;
	}
	int length = 0;
	for (int32_t at = index(reached); at >= 0 && length < static_cast<int>(routeChain.size()); at = routeParent[static_cast<size_t>(at)]) {
		routeChain[static_cast<size_t>(length++)] = Point { static_cast<WorldTileCoord>(at % MAXDUNX), static_cast<WorldTileCoord>(at / MAXDUNX) };
		if (at == index(start))
			break;
	}
	if (length < 1 || routeChain[static_cast<size_t>(length - 1)] != start) {
		routeFail = "chain";
		return false;
	}
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	Point from = start;
	int count = 0;
	for (int i = length - 2; i >= 0 && count < static_cast<int>(MaxPathLength) - 1; i--) {
		const Point step = routeChain[static_cast<size_t>(i)];
		const Direction dir = GetDirection(from, step);
		if (dir == Direction::NoDirection)
			break;
		int doorIndex = -1;
		const bool shutDoor = GetDoorIndex(step, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed;
		const bool barrel = IsBarrelBlocker(step);
		if (shutDoor || barrel) {
			// The engine cannot walk onto it: stop the walkable part of the route here and
			// report the tile so the caller can open/smash it.
			stopAt = step;
			break;
		}
		player.walkpath[count++] = WalkCode[static_cast<size_t>(dir)];
		from = step;
	}
	player.walkpath[count] = WALK_NONE;
	if (count == 0 && stopAt.x < 0)
		return false;
	if (stopAt.x < 0)
		stopAt = count > 0 ? routeChain[static_cast<size_t>(length - 1 - count)] : start;
	return true;
}

bool PathTo(Player &player, Point target, bool endspace)
{
	// Never lay a route while a step is in progress. The hero's tile only changes at the end
	// of the step, so a route planned now starts from the tile she is already leaving; the
	// engine then evaluates its first step from the new tile, refuses it, and the hero stands
	// with a route that can never run. The trace of the level-2 pocket read exactly like that:
	// "newpath at (25,27) pmode 1 step 3 ... future (25,27)", then "walk refused dir 6 at
	// (25,27)" and a hero frozen for twelve hundred ticks. Planning resumes on the next tick,
	// from the tile the step actually landed on.
	if (player._pmode != PM_STAND)
		return true;
	if (target == player.position.tile)
		return true;             // nothing to walk: the caller is already there
	// A route that still starts with a legal step is kept: the search costs a few
	// milliseconds and every caller asks again on the next tick. The first step is re-checked
	// against the engine's own PlrDirOK() (inside CanStep) every tick, so a monster that
	// walked into the way drops the cache instead of pinning the hero in place.
	static Point routeTarget { -1, -1 };
	static bool routeEndspace = false;
	static int routeTick = 0;
	if (target == routeTarget && routeEndspace == endspace && ticks - routeTick < 120 && player.walkpath[0] != WALK_NONE) {
		const Direction first = DirectionForWalkCode(player.walkpath[0]);
		const Point next = player.position.tile + first;
		int doorIndex = -1;
		const bool shutDoor = GetDoorIndex(next, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed;
		if (first != Direction::NoDirection && !IsBlocked(next) && (shutDoor || IsBarrelBlocker(next) || CanStep(player, first))) {
			wantsMove = true;
			return true;
		}
	}
	routeTarget = Point { -1, -1 };
	Point stopAt { -1, -1 };
	// The blocked map is advice, not a wall: the bot can mark the very pocket it stands in
	// ("no progress three times, leaving this area"), and then the search expands two tiles and
	// gives up. A second pass that ignores the blocked map guarantees the hero can always move.
	bool routed = FindRoute(player, target, endspace, stopAt);
	if (!routed) {
		routed = FindRoute(player, target, endspace, stopAt, true);
		if (routed && ticks % 60 == 0)
			TraceFmt("bot: no route to (%d,%d) from (%d,%d) through the blocked map; routing without it",
			    target.x, target.y, player.position.tile.x, player.position.tile.y);
	}
	if (!routed) {
		// A monster standing in the only passage used to read as a wall and cut the floor in two.
		// The hero may walk into it and swing: the route leads to the blocker, the fight clears
		// it, and the same route runs on behind it.
		routed = FindRoute(player, target, endspace, stopAt, true, true);
		if (routed && ticks % 60 == 0)
			TraceFmt("bot: route to (%d,%d) is held by a monster; fighting through to (%d,%d)",
			    target.x, target.y, stopAt.x, stopAt.y);
	}
	if (!routed) {
		// No way to the destination: the usual reason is a shut door into the room it sits in.
		// Whatever the destination is - a monster, a pile, a chest, the stairs - the door that
		// stands between the hero and it is opened first, and the caller simply walks there.
		static bool inDoorDetour = false;
		Point door {};
		Point doorStand {};
		// A door is the way through an empty room, never through a fight. With awake monsters
		// on her the failed route is their doing - the pack is the wall - and turning her back
		// on it to stroll to a door in the wall is what read in play as "in a crowd she
		// suddenly goes to open a door". The fight is what clears the route.
		bool packOnHer = false;
		for (size_t k = 0; k < ActiveMonsterCount; k++) {
			const Monster &monster = Monsters[ActiveMonsters[k]];
			if (!IsMonsterDead(monster) && monster.position.tile.WalkingDistance(player.position.tile) <= 5) {
				packOnHer = true;
				break;
			}
		}
		if (!packOnHer && !inDoorDetour && FindClosedDoor(player, door, doorStand)
		    && door.WalkingDistance(target) < player.position.tile.WalkingDistance(target)) {
			inDoorDetour = true;
			const bool detour = PathTo(player, doorStand, false);
			inDoorDetour = false;
			if (detour) {
				if (ticks % 60 == 0)
					TraceFmt("bot: the door at (%d,%d) is on the way to (%d,%d), opening it first", door.x, door.y, target.x, target.y);
				return true;
			}
		}
		noRoutes++;
		if (ticks % 60 == 0) {
			TraceFmt("bot: no route to (%d,%d) from (%d,%d): %s after %d tiles (goal walkable %d, start walkable %d)",
			    target.x, target.y, player.position.tile.x, player.position.tile.y, routeFail, routeExpanded,
			    IsTileWalkable(target) ? 1 : 0, IsTileWalkable(player.position.tile) ? 1 : 0);
			// What holds the cut: monsters standing on walkable tiles. A single one in a
			// one-tile passage is enough to make half the floor read as unreachable.
			int held = 0;
			Point worst { -1, -1 };
			int worstDist = 1 << 20;
			for (size_t k = 0; k < ActiveMonsterCount; k++) {
				const Monster &monster = Monsters[ActiveMonsters[k]];
				if (IsMonsterDead(monster) || !IsTileWalkable(monster.position.tile))
					continue;
				++held;
				const int dist = static_cast<int>(monster.position.tile.WalkingDistance(target));
				if (dist < worstDist) {
					worstDist = dist;
					worst = monster.position.tile;
				}
			}
			TraceFmt("bot: %d live monsters stand on walkable tiles, the nearest to the goal at (%d,%d) d=%d",
			    held, worst.x, worst.y, worstDist);
		}
		return false;
	}
	if (player.walkpath[0] == WALK_NONE) {
		// The first move of the route is an action, not a step: open the door or smash the
		// barrel, then let the next tick route again through the opening.
		int doorIndex = -1;
		if (GetDoorIndex(stopAt, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed) {
			OperateDoor(player, stopAt, doorIndex);
			routeTarget = target;
			routeEndspace = endspace;
			routeTick = ticks;
			return true;
		}
		int barrelIndex = -1;
		if (GetBarrelIndex(stopAt, barrelIndex)) {
			SmashBarrel(player, stopAt, barrelIndex);
			routeTarget = target;
			routeEndspace = endspace;
			routeTick = ticks;
			return true;
		}
		return false;
	}
	int steps = 0;
	while (steps < static_cast<int>(MaxPathLength) && player.walkpath[steps] != WALK_NONE)
		steps++;
	stepsTaken += steps;
	wantsMove = true;
	routeTarget = target;
	routeEndspace = endspace;
	routeTick = ticks;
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

// ===== Reach field =====
//
// One honest distance field per plan. Every "what is closest" decision in the bot used
// WalkingDistance() - a straight line through walls - so a room behind a wall won the pick,
// the route failed, and the room was written off for the rest of the floor. The field below
// uses the same geometry as the router (the engine's step rule, shut doors and barrels as
// priced detours) and answers the only question that matters: can the hero get there, and
// which target is really nearest.

namespace {

constexpr int ReachCount = MAXDUNX * MAXDUNY;

struct ReachEntry {
	int32_t cost;
	int32_t index;
};

std::array<int32_t, ReachCount> reachDist {};
std::array<ReachEntry, ReachCount * 8> reachHeap {};
int reachHeapSize = 0;

void ReachPush(int32_t cost, int32_t index)
{
	if (reachHeapSize >= static_cast<int>(reachHeap.size()))
		return;
	int at = reachHeapSize++;
	reachHeap[static_cast<size_t>(at)] = { cost, index };
	while (at > 0) {
		const int parent = (at - 1) / 2;
		if (reachHeap[static_cast<size_t>(parent)].cost <= reachHeap[static_cast<size_t>(at)].cost)
			break;
		std::swap(reachHeap[static_cast<size_t>(parent)], reachHeap[static_cast<size_t>(at)]);
		at = parent;
	}
}

ReachEntry ReachPop()
{
	const ReachEntry top = reachHeap[0];
	reachHeap[0] = reachHeap[static_cast<size_t>(--reachHeapSize)];
	int at = 0;
	while (true) {
		const int left = at * 2 + 1;
		const int right = left + 1;
		if (left >= reachHeapSize)
			break;
		int child = left;
		if (right < reachHeapSize && reachHeap[static_cast<size_t>(right)].cost < reachHeap[static_cast<size_t>(left)].cost)
			child = right;
		if (reachHeap[static_cast<size_t>(at)].cost <= reachHeap[static_cast<size_t>(child)].cost)
			break;
		std::swap(reachHeap[static_cast<size_t>(at)], reachHeap[static_cast<size_t>(child)]);
		at = child;
	}
	return top;
}

int32_t ReachIndex(Point tile)
{
	return static_cast<int32_t>(tile.x) + static_cast<int32_t>(tile.y) * MAXDUNX;
}

/** @brief The router's tile test, without the bot's temporary write-offs. */
bool ReachStepOpen(const Player &player, Point from, Point to)
{
	if (!WalkStepAllowed(from, to))
		return false;
	int doorIndex = -1;
	if (GetDoorIndex(to, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed)
		return true;                // one action away, not a wall
	if (IsBarrelBlocker(to))
		return true;                // smashed on the way
	if (IsUnwantedStair(to))
		return false;               // stepping on it would change the floor
	// A living monster is a fight, not a wall. PosOkPlayer() refuses every tile a monster
	// stands on, and a pack in a passage turned that into a cut floor: thirteen monsters
	// alive behind the pack read as "none of them reachable", the Clear pass dropped to the
	// loot pass, and the hero went off to explore the rest of the floor while the way down
	// stayed shut. The hero can walk at a monster and swing - PathTo() has the same
	// fighting-through rule (RouteStepCost, fightThrough) since the "no route ... exhausted
	// after 547 tiles" trace.
	(void)player;
	return IsTileWalkable(to);
}

Point reachFrom { -1, -1 };
int reachBuiltTick = -1;
bool reachDirty = true;
bool reachWantTown = false;
bool reachWantDescend = false;

void BuildReach(const Player &player)
{
	reachDirty = false;
	reachFrom = player.position.tile;
	reachBuiltTick = ticks;
	reachWantTown = wantTown;
	reachWantDescend = wantDescend;
	reachDist.fill(-1);
	reachHeapSize = 0;
	if (!InDungeonBounds(reachFrom))
		return;
	reachDist[static_cast<size_t>(ReachIndex(reachFrom))] = 0;
	ReachPush(0, ReachIndex(reachFrom));
	while (reachHeapSize > 0) {
		const ReachEntry entry = ReachPop();
		if (entry.cost > reachDist[static_cast<size_t>(entry.index)])
			continue;
		const Point tile { static_cast<WorldTileCoord>(entry.index % MAXDUNX),
			static_cast<WorldTileCoord>(entry.index / MAXDUNX) };
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || !ReachStepOpen(player, tile, next))
				continue;
			const int32_t step = (next.x != tile.x && next.y != tile.y) ? 14 : 10;
			const int32_t nextCost = entry.cost + step;
			const size_t index = static_cast<size_t>(ReachIndex(next));
			if (reachDist[index] >= 0 && reachDist[index] <= nextCost)
				continue;
			reachDist[index] = nextCost;
			ReachPush(nextCost, static_cast<int32_t>(index));
		}
	}
}

} // namespace

void InvalidateReachField()
{
	reachDirty = true;
	reachFrom = Point { -1, -1 };
}

int ReachDistance(Point tile)
{
	const Player *player = MyPlayer;
	if (player == nullptr || !InDungeonBounds(tile))
		return -1;
	// The field ranks targets; FindRoute always searches fresh for the walk itself. Rebuilding
	// the whole-floor Dijkstra on every tile the hero steps onto (and at least every second
	// besides) was the hot path under every scan on the floor. From an anchor a few tiles
	// away the distances rank the same, and reachability is exact: the reach grid is
	// undirected (doors and barrels are passable both ways), so a tile reachable from the
	// anchor is reachable from any hero tile the anchor could reach. Rebuild when the anchor
	// outgrew a few steps, when the stair flags changed what counts as blocked, on
	// invalidation, or after two seconds.
	if (reachDirty || reachWantTown != wantTown || reachWantDescend != wantDescend
	    || ticks - reachBuiltTick >= 100
	    || reachFrom.WalkingDistance(player->position.tile) > 3)
		BuildReach(*player);
	return reachDist[static_cast<size_t>(ReachIndex(tile))];
}

int ReachDistanceNear(Point tile)
{
	int best = ReachDistance(tile);
	for (const Direction dir : AllDirections) {
		const int distance = ReachDistance(tile + dir);
		if (distance >= 0 && (best < 0 || distance < best))
			best = distance;
	}
	return best;
}

std::array<Point, MaxDungeonLevel + 1> downStairMemory {};
std::array<Point, MaxDungeonLevel + 1> upStairMemory {};
std::array<bool, MaxDungeonLevel + 1> downStairKnown {};
std::array<bool, MaxDungeonLevel + 1> upStairKnown {};

} // namespace devilution::bot
