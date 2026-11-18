/**
 * @file bot/explore.cpp
 *
 * Implementation of the floor memory.
 */
#include "bot/explore.h"

#include <array>
#include <cstdint>

#include "engine/path.h"
#include "levels/gendung.h"
#include "bot/state.h"
#include "player.h"
#include "levels/trigs.h"
#include "bot/move.h"

namespace devilution::bot {

std::array<uint8_t, MAXDUNX * MAXDUNY> visitedMap {};
std::array<uint8_t, MAXDUNX * MAXDUNY> blockedMap {};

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

} // namespace devilution::bot
