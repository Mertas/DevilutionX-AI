/**
 * @file bot/explore.cpp
 *
 * Implementation of the floor memory.
 */
#include "bot/explore.h"

#include "automap.h"

#include <array>
#include <cstdint>

#include <algorithm>

#include "engine/path.h"
#include "items.h"
#include "levels/gendung.h"
#include "monster.h"
#include "objects.h"
#include "bot/monsters.h"
#include "bot/objects.h"
#include "bot/rooms.h"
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
std::array<int, MAXDUNX * MAXDUNY> blockedUntil {};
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
	const size_t index = static_cast<size_t>(position.x + position.y * MAXDUNX);
	if (blockedMap[index] != 0)
		return true;
	return blockedUntil[index] > ticks;
}

void MarkBlocked(Point position)
{
	if (!InDungeonBounds(position))
		return;
	blockedMap[static_cast<size_t>(position.x + position.y * MAXDUNX)] = 1;
}

void MarkBlockedFor(Point position, int duration)
{
	if (!InDungeonBounds(position))
		return;
	blockedUntil[static_cast<size_t>(position.x + position.y * MAXDUNX)] = ticks + duration;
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
			// A shut door and an unbroken barrel are passable for the plan: the router
			// prices both as one extra action, and the ground behind them is real ground.
			// Refusing them here made every room behind a shut door "unexplored" for ever
			// and every barrel in a corridor look like the end of the floor - the hero then
			// paced along the wall in front of it (the "walks along the walls" report).
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			if (!door && !IsBarrelBlocker(next) && !PosOkPlayer(player, next))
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


// ===== Sector sweep =====
//
// The floor is cut into 10x10 patches. Once the patch the hero is in has nothing left to do,
// it walks to the nearest patch that still has something, instead of wandering the level and
// coming back to an old corner for one chest. Work inside a patch is already local: loot waits
// for a quiet room, furniture is taken within LocalWorkRadius first.

Point sweepSector { -1, -1 };
int sweepSectorSince = 0;
std::array<uint8_t, SweepSectorsPerAxis * SweepSectorsPerAxis> sweptSectors {};

namespace {
int SectorIndex(Point sector)
{
	return sector.x + sector.y * SweepSectorsPerAxis;
}
} // namespace

void ResetSweepSectors()
{
	sweptSectors.fill(0);
	sweepSector = Point { -1, -1 };
	sweepSectorSince = 0;
}

Point SectorOf(Point tile)
{
	if (!InDungeonBounds(tile) || tile.x < 0 || tile.y < 0)
		return { -1, -1 };
	return Point { static_cast<WorldTileCoord>(tile.x / SweepSectorSize), static_cast<WorldTileCoord>(tile.y / SweepSectorSize) };
}

bool SweepSectorDone(const Player &player, Point sector)
{
	(void)player;
	if (sector.x < 0 || sector.y < 0 || sector.x >= SweepSectorsPerAxis || sector.y >= SweepSectorsPerAxis)
		return true;
	if (sweptSectors[static_cast<size_t>(SectorIndex(sector))] != 0)
		return true;
	const int x0 = sector.x * SweepSectorSize;
	const int y0 = sector.y * SweepSectorSize;
	const int x1 = std::min(x0 + SweepSectorSize, MAXDUNX);
	const int y1 = std::min(y0 + SweepSectorSize, MAXDUNY);
	bool walkable = false;
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			const Point tile { static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) };
			if (!IsTileWalkable(tile))
				continue;
			walkable = true;
			if (!IsVisited(tile) && !IsBlocked(tile))
				return false;       // ground the crawl has not walked yet
		}
	}
	if (!walkable)
		return true;                // solid rock, nothing to sweep
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster) || CanTalkToMonst(monster))
			continue;
		if (monster.isPlayerMinion())
			continue;
		if (IsMonsterIgnored(i) || IsMonsterUnhittable(i))
			continue;               // written off already: it does not hold the patch
		if (SectorOf(monster.position.tile) != sector || IsBlocked(monster.position.tile))
			continue;
		return false;
	}
	for (const Item &item : Items) {
		if (item.isEmpty())
			continue;
		if (SectorOf(item.position) == sector && !IsBlocked(item.position))
			return false;
	}
	for (const Object &object : Objects) {
		if (object._oDelFlag)
			continue;
		if (SectorOf(object.position) != sector || IsBlocked(object.position))
			continue;
		if (IsLootableObject(object) || (object.IsBreakable() && object._oSolidFlag))
			return false;
	}
	return true;
}

void MarkSweepSectorDone(Point sector)
{
	if (sector.x < 0 || sector.y < 0 || sector.x >= SweepSectorsPerAxis || sector.y >= SweepSectorsPerAxis)
		return;
	sweptSectors[static_cast<size_t>(SectorIndex(sector))] = 1;
}

Point ChooseSweepSector(const Player &player, Point current)
{
	Point best { -1, -1 };
	int bestDistance = 1 << 20;
	for (int y = 0; y < SweepSectorsPerAxis; y++) {
		for (int x = 0; x < SweepSectorsPerAxis; x++) {
			const Point sector { static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) };
			if (sweptSectors[static_cast<size_t>(SectorIndex(sector))] != 0)
				continue;
			if (sector == current)
				continue;
			if (SweepSectorDone(player, sector))
				continue;
			// The patch is only a candidate when the hero can actually walk into it. The
			// old pick used WalkingDistance() to the centre - a straight line through any
			// wall - so a patch across solid rock won the choice, the route failed, and the
			// whole patch was written off as unreachable for the rest of the floor.
			int distance = 1 << 20;
			for (int sy = y * SweepSectorSize; sy < std::min((y + 1) * SweepSectorSize, MAXDUNY); sy++) {
				for (int sx = x * SweepSectorSize; sx < std::min((x + 1) * SweepSectorSize, MAXDUNX); sx++) {
					const Point tile { static_cast<WorldTileCoord>(sx), static_cast<WorldTileCoord>(sy) };
					if (!IsTileWalkable(tile))
						continue;
					const int reach = ReachDistance(tile);
					if (reach >= 0 && reach < distance)
						distance = reach;
				}
			}
			if (distance >= bestDistance)
				continue;
			bestDistance = distance;
			best = sector;
		}
	}
	return best;
}

Point SectorWalkTarget(const Player &player, Point sector)
{
	if (sector.x < 0 || sector.y < 0)
		return { -1, -1 };
	const Point centre { static_cast<WorldTileCoord>(sector.x * SweepSectorSize + SweepSectorSize / 2),
		static_cast<WorldTileCoord>(sector.y * SweepSectorSize + SweepSectorSize / 2) };
	Point best { -1, -1 };
	int bestDistance = 1 << 20;
	for (int y = sector.y * SweepSectorSize; y < std::min((sector.y + 1) * SweepSectorSize, MAXDUNY); y++) {
		for (int x = sector.x * SweepSectorSize; x < std::min((sector.x + 1) * SweepSectorSize, MAXDUNX); x++) {
			const Point tile { static_cast<WorldTileCoord>(x), static_cast<WorldTileCoord>(y) };
			if (IsBlocked(tile) || !PosOkPlayer(player, tile))
				continue;
			const int distance = ReachDistance(tile);
			if (distance < 0 || distance >= bestDistance)
				continue;
			bestDistance = distance;
			best = tile;
		}
	}
	return best;
}

Direction lastMovedDir = Direction::NoDirection;
Direction wallHeading = Direction::NoDirection;
int wallFollowUntil = 0;
int wallTrailCount = 0;
std::array<uint8_t, MAXDUNX * MAXDUNY> wallTrail {};
Point wanderTarget { -1, -1 };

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
		// A shut door on the crawl's path is opened, not walked around: the wall-following
		// fallback used to slide past the door and keep hugging the wall in the same room.
		int doorIndex = -1;
		if (GetDoorIndex(next, doorIndex) && doorIndex >= 0 && OperateDoor(player, next, doorIndex)) {
			wanderTarget = next;
			return true;
		}
		const size_t spot = static_cast<size_t>(next.x + next.y * MAXDUNX);
		if (wallTrail[spot] != 0)
			continue;                   // this run has already been there
		wallTrail[spot] = 1;
		wallTrailCount++;
		wallHeading = dir;
		wanderTarget = next;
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
		wanderTarget = from + dir;
		BeginStep(player, dir);
		return true;
	}
	return false;
}

Point exploreGoal {-1, -1};
Point sweepDest { -1, -1 };
int exploreGoalTries = 0;
int exploreGoalSince = 0;
Direction wanderDir = Direction::NoDirection;

/** @brief Pick the next exploration step: one frontier at a time, held until reached. */
/** @brief The door errand currently being carried out, if any. */
static Point pendingDoorErrand { -1, -1 };
static int pendingDoorUntil = 0;

/**
 * @brief True while a door errand owns the decision.
 *
 * A shut door is the way into the next room, so the sweep must not trade that walk for a chest next to
 * it: "act door at (90,53)" and "act object" alternated every few ticks while the hero stood between
 * them.
 */
bool DoorErrandPending()
{
	return pendingDoorErrand.x >= 0 && ticks < pendingDoorUntil;
}

bool WanderStep(Player &player)
{
	const Point from = player.position.tile;
	// The tile this step walks to, so the order can name it: a panel line has to say where the
	// hero is going, not "exploring the rest of the floor".
	wanderTarget = { -1, -1 };
	if (leveltype == DTYPE_TOWN) {
		// Dungeon exploration has no meaning in town: no monster, no door, and the "frontier"
		// can be a tile inside the cow pen the hero walks into for ever. Town movement belongs
		// to the errand code, so this crawl reports no order at all: a step that moves nobody
		// is not something the panel should be able to call "walking to ...".
		return false;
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
	// Keep the door chosen last time: two doors a few tiles apart swapped places as the hero moved,
	// so every order was cancelled by the next one and neither door was ever opened.
	static Point doorTarget { -1, -1 };
	static Point doorTargetStand { -1, -1 };
	static int doorTargetUntil = 0;
	Point offered {};
	Point offeredStand {};
	const bool hasOffered = FindClosedDoor(player, offered, offeredStand);
	int committedDoor = -1;
	// The commitment ends only when that door is no longer shut (opened or deleted) or the walk
	// has taken too long. A merely *nearer* door used to cancel it, and the stand tile was then
	// taken from that other door: the errand named one door while the route led to the second,
	// and the two swapped every few ticks.
	if (doorTarget.x >= 0 && (!GetDoorIndex(doorTarget, committedDoor) || ticks >= doorTargetUntil))
		doorTarget = { -1, -1 };
	if (doorTarget.x < 0 && hasOffered) {
		doorTarget = offered;
		doorTargetStand = offeredStand;
		doorTargetUntil = ticks + 400;
	}
	// Only a real closed door may be walked to. The old copy of this block used "door.x >= 0" as
	// the guard, which (0,0) satisfies - and with no door offered the hero set off for the top-left
	// corner of the map for ever ("door errand at (0,0), dist 55", "no route to (0,0)").
	const bool haveDoor = doorTarget.x >= 0;
	if (haveDoor) {
		door = doorTarget;
		standOn = doorTargetStand;
		doorTargetUntil = ticks + 400;   // still walking to it: keep the commitment alive
	}
	if (haveDoor && from.WalkingDistance(door) <= 1) {
		int doorIndex = -1;
		if (GetDoorIndex(door, doorIndex) && OperateDoor(player, door, doorIndex)) {
			wanderTarget = door;
			return true;
		}
	} else if (haveDoor && (PathTo(player, standOn, false) || PathTo(player, standOn, true))) {
		// The second try ignores the blocked map: the tiles around a door are the ones the watchdogs
		// write off most often (a refused step, a corner), and once they are marked the route to the
		// door fails while the way is open. A* still rejects real walls.
		pendingDoorErrand = door;
		pendingDoorUntil = ticks + 300;
		wanderTarget = standOn;
		// The same errand is re-issued every few ticks while the hero walks; tracing each retry
		// buried the real orders under hundreds of identical lines.
		static Point tracedDoorErrand { -1, -1 };
		if (door.x != tracedDoorErrand.x || door.y != tracedDoorErrand.y) {
			tracedDoorErrand = door;
			TraceFmt("bot: door errand at (%d,%d), dist %d", door.x, door.y, from.WalkingDistance(door));
		}
		wanderDir = Direction::NoDirection;
		return true;
	} else if (haveDoor) {
		TraceFmt("bot: door at (%d,%d) cannot be reached, leaving it", door.x, door.y);
		doorTarget = { -1, -1 };
		// Only the ignore window: marking the door tile blocked hid the passage from the route search
		// and from FindClosedDoor(), so the room behind it was lost for good.
		doorIgnored = door;
		doorIgnoreUntil = ticks + 1800;
	}

	// Keep walking the committed frontier. MarkVisited() is deliberately not called
	// here: PathTo() only hands out a waypoint a few steps ahead, so calling the
	// target explored on dispatch erased regions the hero never entered and left the
	// crawl jumping between rooms.
	if (exploreGoal.x >= 0) {
		if (PathTo(player, exploreGoal, true)) {
			wanderDir = Direction::NoDirection;
			wanderTarget = exploreGoal;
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
	// Rooms first: the graph knows which halls are still unwalked, so the hero crosses a floor
	// room by room instead of hunting single unvisited tiles through the same doorway for ever.
	const int room = NextRoomTarget(player, from, target);
	if (room < 0 && !FindExplorationTarget(player, from, target)) {
		// Nothing in any room and nothing unvisited: fall through to the wall follower.
	} else {
		exploreGoal = target;
		exploreGoalSince = ticks;
		exploreGoalTries = 0;
		if (PathTo(player, target, true)) {
			wanderDir = Direction::NoDirection;
			wanderTarget = target;
			return true;
		}
		if (room >= 0) {
			// No route into that room from here: give it up so the next pick moves on.
			TraceFmt("bot: room %d has no route, leaving it for later", room);
			MarkRoomDone(room);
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
