/**
 * @file bot/doors.cpp
 *
 * Implementation of the door logic.
 */
#include "bot/doors.h"

#include "bot/explore.h"
#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "objects.h"
#include "player.h"

namespace devilution::bot {

int lastDoorIndex = -1;
int doorAttempts = 0;
Point doorIgnored {};
int doorIgnoreUntil = 0;
int lastOpenedDoorIndex = -1;
int lastOpenedDoorTick = 0;
Point lastOpenedDoorTile {};

/** @brief The Butcher and Leoric (Skeleton King) are off-limits until the hero is level 10. */
bool IsForbiddenUnique(const Monster &monster)
{
	return monster.uniqueType == UniqueMonsterType::Butcher || monster.uniqueType == UniqueMonsterType::SkeletonKing;
}

bool GetDoorIndex(Point position, int &objectIndex)
{
	const Object *object = FindObjectAtPosition(position);
	if (object == nullptr || !object->isDoor())
		return false;
	if (object->_oVar4 != DoorClosed)
		return false;
	objectIndex = static_cast<int>(object - Objects);
	return objectIndex >= 0 && objectIndex < MAXOBJECTS;
}

/**
 * @brief Nearest shut door together with a free tile to stand on while opening it.
 *
 * Exploration stops dead at a closed door: the tile is solid, so neither the bot's
 * breadth-first search nor the engine pathfinder can see the room behind it, and the
 * bot used to pace in the corridor for ever with an untouched room two tiles away.
 * Doors are the only way in, so the walk has to be planned to the door itself.
 */
bool FindClosedDoor(const Player &player, Point &door, Point &standOn)
{
	if (leveltype == DTYPE_TOWN)
		return false;               // town has no dungeon doors to open

	bool found = false;
	int bestDistance = 60;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		// _oSolidFlag is static for every door; only _oVar4 says whether this one is shut.
		if (object._oDelFlag || !object.isDoor() || object._oVar4 != DoorClosed)
			continue;
		// A door is a passage, not ground: the blocked map (written for tiles the bot could not
		// walk to once) must not hide it, or the room behind it becomes unreachable for ever.
		// The door has its own ignore window (doorIgnored) for doors that really do not open.
		// A door right next to the Butcher or Leoric is the door into their room: do not open
		// it before the hero is level 10, or the bot walks straight into a fight it was told
		// to avoid.
		if (MyPlayer != nullptr && MyPlayer->getCharacterLevel() < 10) {
			bool forbiddenNear = false;
			for (int m = 0; m < static_cast<int>(MaxMonsters); m++) {
				if (!activeMonsterFlag[m] || IsMonsterDead(Monsters[m]) || !IsForbiddenUnique(Monsters[m]))
					continue;
				if (object.position.WalkingDistance(Monsters[m].position.tile) <= 4) {
					forbiddenNear = true;
					break;
				}
			}
			if (forbiddenNear)
				continue;
		}
		if (object.position == doorIgnored && ticks < doorIgnoreUntil)
			continue;
		const int distance = player.position.tile.WalkingDistance(object.position);
		if (distance >= bestDistance)
			continue;
		Point stand {};
		int standDistance = std::numeric_limits<int>::max();
		for (const Direction dir : AllDirections) {
			const Point next = object.position + dir;
			if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
				continue;
			const int candidate = player.position.tile.WalkingDistance(next);
			if (candidate < standDistance) {
				standDistance = candidate;
				stand = next;
			}
		}
		if (standDistance == std::numeric_limits<int>::max()) {
			// No free tile next to this door: the hero could never stand there to open it.
			// Leave it alone for a while instead of offering the same door every tick.
			doorIgnored = object.position;
			doorIgnoreUntil = ticks + 6000;
			continue;
		}
		door = object.position;
		standOn = stand;
		bestDistance = distance;
		found = true;
	}
	return found;
}

bool OperateDoor(Player &player, Point position, int objectIndex)
{
	if (objectIndex == lastOpenedDoorIndex && ticks - lastOpenedDoorTick < 40)
		return false;               // it was just opened: walk through, do not toggle it shut
	if (objectIndex >= 0 && !Objects[objectIndex]._oDoorFlag)
		return false;               // already open: operating it would close it
	lastOpenedDoorIndex = objectIndex;
	lastOpenedDoorTick = ticks;
	lastOpenedDoorTile = position;
	// A door that refuses to open must not freeze the bot: after a few tries the tile is
	// treated as a wall for a while, so the route simply goes around it.
	if (objectIndex == lastDoorIndex) {
		++doorAttempts;
	} else {
		lastDoorIndex = objectIndex;
		doorAttempts = 1;
	}
	if (doorAttempts > 3) {
		doorIgnored = position;
		doorIgnoreUntil = ticks + 6000;
		doorAttempts = 0;
		lastDoorIndex = -1;
		Trace("bot: this door will not open, taking another route");
		return false;
	}
	player.walkpath[0] = WALK_NONE;
	player.destAction = ACTION_OPERATE;
	player.destParam1 = objectIndex;
	player.destParam2 = 0;
	usefulActions++;
	SetOrderDetail("a door");
	TraceFmt("bot: opening door at (%d,%d)", position.x, position.y);
	return true;
}

} // namespace devilution::bot
