/**
 * @file bot/rooms.h
 *
 * The floor plan the engine does not keep: rooms and the passages between them, rebuilt from the
 * tile grid every time a level is loaded.
 */
#pragma once

#include <string>

#include "engine/world_tile.hpp"
#include "player.h"

namespace devilution::bot {

/** @brief One open area of the map (a room, a hall, a large cave). */
struct RoomInfo {
	Point center {};
	std::vector<Point> tiles;
	std::vector<int> neighbours;   ///< rooms reachable through a door or a corridor
};

/** @brief Rebuild the room graph for the current level (no-op when it is already current). */
void BuildRoomGraph();

/** @brief Forget the graph (a new game reuses level numbers with a different plan). */
void InvalidateRoomGraph();

/** @brief Room index at @p tile, -1 for corridors, doors and unwalkable tiles. */
int RoomAt(Point tile);

int RoomCount();
const RoomInfo &Room(int index);

/** @brief Tiles of the room the hero has already walked, in percent (0..100). */
int RoomVisitedPercent(int index);

/**
 * @brief Nearest room that is still worth walking into.
 * @return its index and a reachable tile inside it, -1 when every room is done.
 */
int NextRoomTarget(const Player &player, Point from, Point &target);

/** @brief Give the room up (no route, or its work is finished). */
void MarkRoomDone(int index);

/** @brief Forget the "done" marks (a new level, a new game). */
void ResetRoomDone();

/** @brief Multi-line description of the graph for the diagnostics copy. */
std::string RoomGraphSummary();

} // namespace devilution::bot
