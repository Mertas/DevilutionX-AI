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

} // namespace devilution::bot
