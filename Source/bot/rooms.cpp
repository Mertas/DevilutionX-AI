/**
 * @file bot/rooms.cpp
 *
 * Implementation of the room graph.
 */
#include "bot/rooms.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

#include "bot/trace.h"

#include "levels/gendung.h"
#include "objects.h"

namespace devilution::bot {
namespace {

/** @brief Walkable neighbours a tile needs before it counts as room floor rather than a passage. */
constexpr int OpenThreshold = 3;
/** @brief Smaller blobs are corridors that happened to be wide, not rooms. */
constexpr size_t MinRoomTiles = 8;

struct Graph {
	std::vector<int16_t> roomOf;
	std::vector<RoomInfo> rooms;
	int level = -2;
};

Graph &State()
{
	static Graph graph;
	return graph;
}

int Index(Point tile)
{
	return tile.x + tile.y * MAXDUNX;
}

/** @brief Static walkability: terrain, not the bot's temporary "blocked" marks. */
bool TerrainWalkable(Point tile)
{
	if (!InDungeonBounds(tile))
		return false;
	const Player *player = MyPlayer;
	if (player == nullptr)
		return false;
	return PosOkPlayer(*player, tile);
}

} // namespace

void BuildRoomGraph()
{
	Graph &graph = State();
	if (graph.level == currlevel && !graph.rooms.empty())
		return;
	graph.rooms.clear();
	graph.level = currlevel;
	graph.roomOf.assign(static_cast<size_t>(MAXDUNX) * MAXDUNY, -1);

	// Doors are objects on their tile, so the terrain test refuses them; they are exactly the
	// tiles that connect two rooms and must count as floor for the walk.
	std::array<uint8_t, MAXDUNX * MAXDUNY> door {};
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag || !object._oDoorFlag)
			continue;
		door[Index(object.position)] = 1;
	}

	std::array<uint8_t, MAXDUNX * MAXDUNY> walk {};
	for (int y = 0; y < MAXDUNY; y++) {
		for (int x = 0; x < MAXDUNX; x++) {
			const Point tile { static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) };
			walk[Index(tile)] = (door[Index(tile)] != 0 || TerrainWalkable(tile)) ? 1 : 0;
		}
	}

	// Openness: room floor has neighbours on most sides, a corridor has two at most. The 4-way
	// count is what separates a hall from the tunnel that leads to it.
	std::array<uint8_t, MAXDUNX * MAXDUNY> open {};
	for (int y = 0; y < MAXDUNY; y++) {
		for (int x = 0; x < MAXDUNX; x++) {
			if (walk[Index({ static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) })] == 0)
				continue;
			int count = 0;
			const Point self { static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) };
			for (const Direction dir : { Direction::North, Direction::East, Direction::South, Direction::West }) {
				const Point next = self + dir;
				if (InDungeonBounds(next) && walk[Index(next)] != 0)
					count++;
			}
			open[Index(self)] = static_cast<uint8_t>(count);
		}
	}

	// Rooms: connected room floor.
	std::vector<Point> stack;
	for (int y = 0; y < MAXDUNY; y++) {
		for (int x = 0; x < MAXDUNX; x++) {
			const Point seed { static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) };
			const int index = Index(seed);
			if (walk[index] == 0 || door[index] != 0 || open[index] < OpenThreshold || graph.roomOf[index] != -1)
				continue;
			const int roomIndex = static_cast<int>(graph.rooms.size());
			graph.rooms.push_back({});
			stack.clear();
			stack.push_back(seed);
			graph.roomOf[index] = static_cast<int16_t>(roomIndex);
			while (!stack.empty()) {
				const Point tile = stack.back();
				stack.pop_back();
				graph.rooms[static_cast<size_t>(roomIndex)].tiles.push_back(tile);
				for (const Direction dir : { Direction::North, Direction::East, Direction::South, Direction::West }) {
					const Point next = tile + dir;
					if (!InDungeonBounds(next))
						continue;
					const int nextIndex = Index(next);
					if (walk[nextIndex] == 0 || door[nextIndex] != 0 || open[nextIndex] < OpenThreshold || graph.roomOf[nextIndex] != -1)
						continue;
					graph.roomOf[nextIndex] = static_cast<int16_t>(roomIndex);
					stack.push_back(next);
				}
			}
		}
	}

	// Drop the blobs that are really wide corridors: keep their tiles as passage, not as rooms.
	std::vector<RoomInfo> kept;
	std::vector<int16_t> remap(graph.rooms.size(), -1);
	for (size_t i = 0; i < graph.rooms.size(); i++) {
		if (graph.rooms[i].tiles.size() < MinRoomTiles)
			continue;
		remap[i] = static_cast<int16_t>(kept.size());
		kept.push_back(std::move(graph.rooms[i]));
	}
	graph.rooms = std::move(kept);
	for (int16_t &value : graph.roomOf) {
		if (value >= 0)
			value = remap[static_cast<size_t>(value)];
	}

	// Centres: the tile of the room closest to its own average position.
	for (RoomInfo &room : graph.rooms) {
		long sumX = 0;
		long sumY = 0;
		for (const Point tile : room.tiles) {
			sumX += tile.x;
			sumY += tile.y;
		}
		const Point middle { static_cast<WorldTileCoord>(sumX / static_cast<long>(room.tiles.size())),
			static_cast<WorldTileCoord>(sumY / static_cast<long>(room.tiles.size())) };
		int bestDistance = 1 << 20;
		for (const Point tile : room.tiles) {
			const int distance = tile.WalkingDistance(middle);
			if (distance < bestDistance) {
				bestDistance = distance;
				room.center = tile;
			}
		}
	}

	// Edges: walk the passages from every room; the next room reached is a neighbour. The search
	// is limited to passage tiles so it cannot cross a room and call the far side adjacent.
	for (size_t roomIndex = 0; roomIndex < graph.rooms.size(); roomIndex++) {
		std::vector<Point> frontier;
		std::vector<uint8_t> seen(static_cast<size_t>(MAXDUNX) * MAXDUNY, 0);
		for (const Point tile : graph.rooms[roomIndex].tiles) {
			for (const Direction dir : { Direction::North, Direction::East, Direction::South, Direction::West }) {
				const Point next = tile + dir;
				if (!InDungeonBounds(next))
					continue;
				const int index = Index(next);
				if (walk[index] == 0 || graph.roomOf[index] == static_cast<int16_t>(roomIndex))
					continue;
				if (graph.roomOf[index] >= 0) {
					graph.rooms[roomIndex].neighbours.push_back(graph.roomOf[index]);
					continue;
				}
				if (seen[index] == 0) {
					seen[index] = 1;
					frontier.push_back(next);
				}
			}
		}
		while (!frontier.empty()) {
			const Point tile = frontier.back();
			frontier.pop_back();
			for (const Direction dir : { Direction::North, Direction::East, Direction::South, Direction::West }) {
				const Point next = tile + dir;
				if (!InDungeonBounds(next))
					continue;
				const int index = Index(next);
				if (walk[index] == 0)
					continue;
				if (graph.roomOf[index] >= 0) {
					if (graph.roomOf[index] != static_cast<int16_t>(roomIndex))
						graph.rooms[roomIndex].neighbours.push_back(graph.roomOf[index]);
					continue;
				}
				if (seen[index] == 0) {
					seen[index] = 1;
					frontier.push_back(next);
				}
			}
		}
		std::sort(graph.rooms[roomIndex].neighbours.begin(), graph.rooms[roomIndex].neighbours.end());
		graph.rooms[roomIndex].neighbours.erase(
		    std::unique(graph.rooms[roomIndex].neighbours.begin(), graph.rooms[roomIndex].neighbours.end()),
		    graph.rooms[roomIndex].neighbours.end());
	}

	int edges = 0;
	for (const RoomInfo &room : graph.rooms)
		edges += static_cast<int>(room.neighbours.size());
	char line[160];
	std::snprintf(line, sizeof(line), "bot: room graph level %d: %d rooms, %d links, %d passage tiles",
	    currlevel, static_cast<int>(graph.rooms.size()), edges / 2, static_cast<int>(std::count(walk.begin(), walk.end(), 1)));
	Trace(line);
}

void InvalidateRoomGraph()
{
	Graph &graph = State();
	graph.level = -2;
	graph.rooms.clear();
	graph.roomOf.clear();
}

int RoomAt(Point tile)
{
	const Graph &graph = State();
	if (!InDungeonBounds(tile) || graph.roomOf.empty())
		return -1;
	return graph.roomOf[Index(tile)];
}

int RoomCount()
{
	return static_cast<int>(State().rooms.size());
}

const RoomInfo &Room(int index)
{
	static const RoomInfo empty;
	const Graph &graph = State();
	if (index < 0 || index >= static_cast<int>(graph.rooms.size()))
		return empty;
	return graph.rooms[static_cast<size_t>(index)];
}

std::string RoomGraphSummary()
{
	const Graph &graph = State();
	std::string out;
	char line[192];
	std::snprintf(line, sizeof(line), "rooms: level=%d count=%d here=%d", graph.level, static_cast<int>(graph.rooms.size()), RoomAt(MyPlayer->position.tile));
	out += line;
	out += '\n';
	int shown = 0;
	for (int i = 0; i < static_cast<int>(graph.rooms.size()) && shown < 40; i++) {
		const RoomInfo &room = graph.rooms[static_cast<size_t>(i)];
		std::string neighbours;
		for (size_t n = 0; n < room.neighbours.size() && n < 8; n++) {
			neighbours += std::to_string(room.neighbours[n]);
			neighbours += ' ';
		}
		std::snprintf(line, sizeof(line), "room %d: centre=(%d,%d) tiles=%d links=%s", i, room.center.x, room.center.y,
		    static_cast<int>(room.tiles.size()), neighbours.c_str());
		out += line;
		out += '\n';
		shown++;
	}
	return out;
}

} // namespace devilution::bot
