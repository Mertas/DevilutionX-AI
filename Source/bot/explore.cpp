/**
 * @file bot/explore.cpp
 *
 * Implementation of the floor memory.
 */
#include "bot/explore.h"

#include "automap.h"

#include <array>
#include <cstdint>

#include "engine/path.h"
#include "levels/gendung.h"
#include "bot/state.h"
#include "player.h"
#include "levels/trigs.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/trace.h"
#include "bot/doors.h"

namespace devilution::bot {

std::array<uint8_t, MAXDUNX * MAXDUNY> visitedMap {};
std::array<uint8_t, MAXDUNX * MAXDUNY> blockedMap {};
std::array<uint16_t, MAXDUNX * MAXDUNY> tileVisits {};

bool IsVisited(Point position)
{
	if (!InDungeonBounds(position))
		return true;
	return visitedMap[static_cast<size_t>(position.x + position.y * MAXDUNX)] != 0;
}

void MarkVisited(Point position)
{
	if (!InDungeonBounds(position))
		return;
	visitedMap[static_cast<size_t>(position.x + position.y * MAXDUNX)] = 1;
}

bool IsBlocked(Point position)
{
	if (!InDungeonBounds(position))
		return true;
	return blockedMap[static_cast<size_t>(position.x + position.y * MAXDUNX)] != 0;
}

void MarkBlocked(Point position)
{
	if (!InDungeonBounds(position))
		return;
	blockedMap[static_cast<size_t>(position.x + position.y * MAXDUNX)] = 1;
}

/**
 * @brief Give up on every tile of the pocket a walled-off frontier belongs to.
 *
 * The frontier search hands out one tile at a time, so a room that cannot be entered
 * kept the crawl busy for thousands of ticks: the bot dropped one tile, the search
 * immediately offered the next tile of the same room. Flood-filling the pocket once
 * makes the floor read as swept instead of waiting for the hard level timer.
 */
void MarkBlockedRegion(Point seed)
{
	if (!InDungeonBounds(seed))
		return;
	std::array<Point, 4096> queue {};
	int head = 0;
	int tail = 0;
	queue[tail++] = seed;
	MarkBlocked(seed);
	while (head < tail) {
		const Point current = queue[head++];
		for (int dy = -1; dy <= 1; dy++) {
			for (int dx = -1; dx <= 1; dx++) {
				if (dx == 0 && dy == 0)
					continue;
				const Point next { current.x + dx, current.y + dy };
				if (!InDungeonBounds(next) || IsBlocked(next))
					continue;
				if (!IsTileWalkable(next))
					continue;
				MarkBlocked(next);
				if (tail < static_cast<int>(queue.size()))
					queue[tail++] = next;
			}
		}
	}
}

/** @brief How many tiles of this floor the hero has already walked: the "explored it all" score. */
int VisitedTiles()
{
	int count = 0;
	for (const uint8_t tile : visitedMap)
		count += tile != 0 ? 1 : 0;
	return count;
}

bool FindExplorationTarget(const Player &player, Point from, Point &target)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static int32_t searchId = 0;
	searchId++;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	seen[index(from)] = searchId;
	size_t head = 0;
	size_t tail = 0;
	queue[tail++] = from;

	while (head < tail) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || seen[index(next)] == searchId)
				continue;
			if (!PosOkPlayer(player, next))
				continue;
			if (IsLevelTrigger(next))
				continue;
			// Same corner rule as the route: a diagonal step between two wall corners is
			// one the engine will refuse, so it must not count as explored ground.
			if (!devilution::CanStep(tile, next))
				continue;
			seen[index(next)] = searchId;
			// A solid breakable (barrel/urn/pod) is not a frontier: the hero cannot stand on
			// it. It is still queued below so ground behind it is explored, and it is smashed
			// when it lands on the route to that ground.
			if (!IsVisited(next) && !IsBlocked(next) && !IsBarrelBlocker(next)) {
				target = next;
				return true;
			}
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	return false;
}

Direction lastMovedDir = Direction::NoDirection;
Direction wallHeading = Direction::NoDirection;
int wallFollowUntil = 0;
int wallTrailCount = 0;
std::array<uint8_t, MAXDUNX * MAXDUNY> wallTrail {};

/**
 * @brief One step of a hand-on-the-wall maze crawl (the classic left-hand rule).
 *
 * When the route search cannot produce anything useful - a doorway dance, a body in a
 * corridor, an errand that is unreachable on paper - the hero follows the wall instead of
 * pacing between two tiles: try the tile to the left, then straight, then to the right,
 * then back, and take the first one the hero may enter. The tiles of the current run are
 * remembered so the crawl cannot walk the same tile twice; when the trail is exhausted the
 * run is reset and the rule starts over from the current tile.
 * @return true when a step was ordered.
 */
bool WallFollowStep(Player &player)
{
	if (ticks > wallFollowUntil || wallTrailCount > WallFollowSteps) {
		wallTrail.fill(0);
		wallTrailCount = 0;
		wallHeading = Direction::NoDirection;
		wallFollowUntil = ticks + WallFollowRunTicks;
	}
	const Point from = player.position.tile;
	if (wallHeading == Direction::NoDirection)
		wallHeading = lastMovedDir != Direction::NoDirection ? lastMovedDir : player._pdir;
	const std::array<Direction, 8> candidates {
		Left(Left(wallHeading)),           // left
		Left(wallHeading),                 // half-left
		wallHeading,                       // straight on
		Right(wallHeading),                // half-right
		Right(Right(wallHeading)),         // right
		Right(Opposite(wallHeading)),      // back-right
		Left(Opposite(wallHeading)),       // back-left
		Opposite(wallHeading),             // back
	};
	for (const Direction dir : candidates) {
		if (!CanStep(player, dir))
			continue;
		const Point next = from + dir;
		const size_t spot = static_cast<size_t>(next.x + next.y * MAXDUNX);
		if (wallTrail[spot] != 0)
			continue;                   // this run has already been there
		wallTrail[spot] = 1;
		wallTrailCount++;
		wallHeading = dir;
		BeginStep(player, dir);
		return true;
	}
	// Every neighbour was walked in this run: the crawl is boxed in for now. Reset the trail
	// and take any step, so the hero keeps moving instead of freezing.
	wallTrail.fill(0);
	wallTrailCount = 0;
	for (const Direction dir : candidates) {
		if (!CanStep(player, dir))
			continue;
		wallHeading = dir;
		BeginStep(player, dir);
		return true;
	}
	return false;
}

Point exploreGoal {-1, -1};
int exploreGoalTries = 0;
int exploreGoalSince = 0;
Direction wanderDir = Direction::NoDirection;

/** @brief Pick the next exploration step: one frontier at a time, held until reached. */
bool WanderStep(Player &player)
{
	const Point from = player.position.tile;
	if (leveltype == DTYPE_TOWN) {
		// Dungeon exploration has no meaning in town: no monster, no door, and the "frontier"
		// can be a tile inside the cow pen the hero walks into for ever. Town movement belongs
		// to the errand code; this crawl just declines to move.
		return true;
	}

	// Drop a goal that is already behind us or has held the crawl too long.
	if (exploreGoal.x >= 0 && (IsVisited(exploreGoal) || from.WalkingDistance(exploreGoal) <= 1 || ticks - exploreGoalSince > ExploreGoalTicks))
		exploreGoal = { -1, -1 };
	if (exploreGoal.x < 0)
		exploreGoalTries = 0;

	// A shut door is a bottleneck into ground the frontier search cannot see: opening it is
	// worth more than nibbling the next local frontier, and the minimap door the player sees
	// is exactly this one. Try the door before the frontier crawl.
	Point door {};
	Point standOn {};
	if (FindClosedDoor(player, door, standOn)) {
		if (from.WalkingDistance(door) <= 1) {
			int doorIndex = -1;
			if (GetDoorIndex(door, doorIndex) && OperateDoor(player, door, doorIndex))
				return true;
		} else if (PathTo(player, standOn, false)) {
			TraceFmt("bot: door errand at (%d,%d), dist %d", door.x, door.y, from.WalkingDistance(door));
			wanderDir = Direction::NoDirection;
			return true;
		} else {
			TraceFmt("bot: door at (%d,%d) cannot be reached, leaving it", door.x, door.y);
			MarkBlocked(door);
			doorIgnored = door;
			doorIgnoreUntil = ticks + 1800;
		}
	}

	// Keep walking the committed frontier. MarkVisited() is deliberately not called
	// here: PathTo() only hands out a waypoint a few steps ahead, so calling the
	// target explored on dispatch erased regions the hero never entered and left the
	// crawl jumping between rooms.
	if (exploreGoal.x >= 0) {
		if (PathTo(player, exploreGoal, true)) {
			wanderDir = Direction::NoDirection;
			return true;
		}
		if (++exploreGoalTries >= ExploreGoalTriesLimit) {
			TraceFmt("bot: frontier (%d,%d) has no route, dropping it", exploreGoal.x, exploreGoal.y);
			MarkBlockedRegion(exploreGoal);
			exploreGoal = { -1, -1 };
			exploreGoalTries = 0;
		}
	}

	Point target { -1, -1 };
	if (FindExplorationTarget(player, from, target)) {
		exploreGoal = target;
		exploreGoalSince = ticks;
		exploreGoalTries = 0;
		if (PathTo(player, target, true)) {
			wanderDir = Direction::NoDirection;
			return true;
		}
	}

	// Nothing new in reach and no shut door worth opening: crawl along the wall. The
	// left-hand rule is the classic maze solver and replaces the old greedy "any unvisited
	// neighbour" step, which paced in front of doorways and corners and endlessly retried
	// the same two tiles.
	if (WallFollowStep(player)) {
		wanderDir = Direction::NoDirection;
		return true;
	}
	return false;
}

/**
 * @brief Mark every tile the player has already *seen* as explored, not only the ones walked.
 *
 * The automap grid (AutomapView) is the game's own "what the player has seen" data: a room
 * revealed through a doorway is known even though the hero never stepped in it. The bot used
 * only its walked map, so every revealed-but-unwalked tile stayed a "frontier" and it walked
 * point by point over floor it could already see was empty. Marking seen tiles as explored
 * leaves only the genuinely unseen (black) areas as targets - the room, not every tile.
 * The automap cell covers a 2x2 block of world tiles starting at (mx*2+16, my*2+16).
 */
void MarkSeenTiles()
{
	for (int my = 0; my < DMAXY; my++) {
		for (int mx = 0; mx < DMAXX; mx++) {
			if (AutomapView[mx][my] == MAP_EXP_NONE)
				continue;
			const Point base { mx * 2 + 16, my * 2 + 16 };
			MarkVisited(base);
			MarkVisited({ base.x + 1, base.y });
			MarkVisited({ base.x, base.y + 1 });
			MarkVisited({ base.x + 1, base.y + 1 });
		}
	}
}

/** @brief Start a fresh wall-follow run: forget the old heading and trail. */
void BeginWallFollow()
{
	wallTrail.fill(0);
	wallTrailCount = 0;
	wallHeading = Direction::NoDirection;
	wallFollowUntil = ticks + WallFollowRunTicks;
}

} // namespace devilution::bot
