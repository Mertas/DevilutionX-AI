/**
 * @file bot/objects.cpp
 *
 * Implementation of the object handling.
 */
#include "bot/objects.h"

#include "bot/doors.h"
#include "bot/explore.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "objects.h"

namespace devilution::bot {

/**
 * @brief The index of an unbroken barrel/pod/urn on @p position, -1 when there is none.
 *
 * Barrels are solid, so PosOkPlayer() and every route search treat their tile as a wall.
 * A barrel dropped in a one-tile corridor therefore seals everything behind it: the bot
 * never finds a frontier there and leaves the room (or the stairs) unexplored. Unlike a
 * chest, a barrel can be destroyed, so it may be planned through and smashed on the way.
 */
bool GetBarrelIndex(Point position, int &objectIndex)
{
	// "Barrel" here means any solid breakable object: barrels, urns and pods all block a
	// tile until they are smashed. Matching only barrels left urns and pods as walkable
	// "frontiers" that the hero could never step on - the small-room circle where it kept
	// trying to walk into a pot it could not enter.
	const Object *object = FindObjectAtPosition(position);
	if (object == nullptr || !object->IsBreakable() || !object->_oSolidFlag)
		return false;
	objectIndex = static_cast<int>(object - Objects);
	return objectIndex >= 0 && objectIndex < MAXOBJECTS;
}

/** @brief Order the hero to smash the barrel on @p position (the engine attacks it). */
bool SmashBarrel(Player &player, Point position, int objectIndex)
{
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	player.destAction = ACTION_OPERATE;
	player.destParam1 = objectIndex;
	player.destParam2 = 0;
	TraceFmt("bot: smashing a barrel at (%d,%d) that blocks the way", position.x, position.y);
	usefulActions++;
	return true;
}

/**
 * @brief True when the object is something the hero can search for loot.
 *
 * This is the "useful thing left on the floor" list: chests, sarcophagi, bookcases,
 * armour stands, weapon racks, bodies. Doors, barrels and shrines are handled elsewhere.
 */
bool IsLootableObject(const Object &object)
{
	if (object._oDelFlag || !object.canInteractWith())
		return false;
	switch (object._otype) {
	case OBJ_CHEST1:
	case OBJ_CHEST2:
	case OBJ_CHEST3:
	case OBJ_TCHEST1:
	case OBJ_TCHEST2:
	case OBJ_TCHEST3:
	case OBJ_SIGNCHEST:             // Ogden's sign: opens once Snotspill has been spoken to
	case OBJ_SARC:
	case OBJ_L5SARC:
	// The Chamber of Bone books: OBJ_BOOK2R shows the warning, OBJ_BOOK2L teaches the Guardian
	// spell and closes the quest. Each is read exactly once (IsBookObject writes it off after the
	// operate order), because the engine keeps them interactable for ever.
	case OBJ_BOOK2L:
	case OBJ_BOOK2R:
	case OBJ_BOOKCASEL:
	case OBJ_BOOKCASER:
	// The "Library Book" stand and the skeleton tome drop a spell book or a scroll when
	// operated (OperateBookStand). They were missing from this list, so the bot walked past
	// the book the player was pointing at.
	case OBJ_BOOKSTAND:
	case OBJ_SKELBOOK:
	// No corpse objects here. Operating a body looks exactly like swinging at a corpse and
	// the engine has several body-like objects whose handlers do nothing; the few coins in
	// them are not worth the "trying to kill a corpse" confusion.
	case OBJ_ARMORSTAND:
	case OBJ_WARARMOR:
	// OBJ_WEAPRACK has no OperateObject case in the engine: operating it does nothing, so
	// the bot swung at the same rack for ever. Only the racks the engine handles are listed.
	case OBJ_WEAPONRACK:
	case OBJ_WARWEAP:
	// Levers and the skeleton switch move walls and open secret doors. The engine handles them
	// through the same ACTION_OPERATE, and the bot used to walk past every one of them.
	case OBJ_LEVER:
	case OBJ_L5LEVER:
	case OBJ_SWITCHSKL:
	// Quest books on a pedestal: the Halls of the Blind (OBJ_BLINDBOOK), the Blood Stone
	// (OBJ_BLOODBOOK) and the Steel Tome. Operating them starts the quest (OperateBookLever); the
	// reward item it guards then completes it on pickup.
	case OBJ_BLINDBOOK:
	case OBJ_BLOODBOOK:
	case OBJ_STEELTOME:
		return true;
	default:
		return false;
	}
}

/** @brief Tiles of objects the bot has given up on for the rest of the run. */
std::vector<Point> &DeadObjects()
{
	static std::vector<Point> dead;
	return dead;
}

int DeadObjectCount();

int DeadObjectCount()
{
	return static_cast<int>(DeadObjects().size());
}

/** @brief Objects that are worth reading once and never again. */
bool IsBookObject(const Object &object)
{
	switch (object._otype) {
	case OBJ_BOOK2L:
	case OBJ_BOOK2R:
	case OBJ_BOOKSTAND:
	case OBJ_SKELBOOK:
	// A lever keeps its "interactable" flag whatever its state; pulling it twice just undoes the
	// work (and the old trace was a lever flipped for ever), so it counts as used.
	case OBJ_LEVER:
	case OBJ_L5LEVER:
	case OBJ_SWITCHSKL:
	case OBJ_BOOKCASEL:
	case OBJ_BOOKCASER:
	// Quest books on a pedestal (Halls of the Blind, the Blood Stone, the Steel Tome) behave the
	// same way: OperateBookLever starts the quest and keeps the book interactable afterwards.
	case OBJ_BLINDBOOK:
	case OBJ_BLOODBOOK:
	case OBJ_STEELTOME:
		return true;
	default:
		return false;
	}
}

/** @brief The nearest searchable object and a free tile to stand on while using it. */
bool FindLootableObject(const Player &player, int maxDistance, Point &objectPos, Point &standOn)
{
	bool found = false;
	int bestDistance = maxDistance;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (!IsLootableObject(object))
			continue;
		if (IsBlocked(object.position))
			continue;                   // already written off: no route to it
		if (object.position == containerIgnored && ticks < containerIgnoreUntil)
			continue;
		if (std::find(DeadObjects().begin(), DeadObjects().end(), object.position) != DeadObjects().end())
			continue;                   // used once, or no reaction: never again this run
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
			// The object is there but every neighbour is a wall, a stair or a monster: it can never be
			// used. It used to be skipped silently, which is how a room "finished" with an unread book
			// still in it. Say so once in a while so the reason is visible.
			if (ticks % 600 == 0)
				TraceFmt("bot: object at (%d,%d) (type %d) has no free tile to stand on", object.position.x, object.position.y, static_cast<int>(object._otype));
			continue;
		}
		objectPos = object.position;
		standOn = stand;
		bestDistance = distance;
		found = true;
	}
	return found;
}

/** @brief The nearest unbroken barrel/urn/pod worth smashing; false when none is left. */
bool FindBarrelToSmash(const Player &player, int maxDistance, Point &barrel)
{
	bool found = false;
	int bestDistance = maxDistance;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag || !object.IsBreakable() || !object._oSolidFlag)
			continue;
		// A barrel the bot failed to reach once is still a passage: the blocked map must not
		// hide it (that is how a corridor behind a barrel became unreachable for good). The
		// temporary ignore window set by the caller is the only filter here.
		if (object.position == containerIgnored && ticks < containerIgnoreUntil)
			continue;
		const int distance = player.position.tile.WalkingDistance(object.position);
		if (distance >= bestDistance)
			continue;
		bestDistance = distance;
		barrel = object.position;
		found = true;
	}
	return found;
}

/**
 * @brief True while the floor still holds anything useful.
 *
 * The work inventory is the whole point of the sweep: a frontier, a shut door, a chest or a
 * bookcase that has not been searched, and a barrel that is still standing. The bot used to
 * count only frontiers and doors, so once the monsters were dead it declared the floor done
 * with chests and bookcases untouched (or wandered in circles when it did not).
 */
bool HasWorkLeft(const Player &player)
{
	Point target {};
	if (FindExplorationTarget(player, player.position.tile, target))
		return true;
	Point door {};
	Point stand {};
	if (FindClosedDoor(player, door, stand))
		return true;
	if (FindLootableObject(player, 200, target, stand))
		return true;
	Point barrel {};
	return FindBarrelToSmash(player, 200, barrel);
}

Point containerIgnored {};
int containerIgnoreUntil = 0;
Point operateAttempted {};
int operateAttempts = 0;

/**
 * @brief Go use the nearest useful object on the floor: search furniture, then barrels.
 *
 * The floor is only finished when this returns false and no frontier is left, so a chest or
 * a bookcase in a room the hero has already been through still earns a walk back. Barrels
 * are smashed through the ordinary route code: PathTo() stops at the first barrel in the
 * way and smashes it.
 */
bool OperateNearbyObject(Player &player)
{
	Point objectPos {};
	Point standOn {};
	// Stick to the container already being walked to. Two containers a few tiles apart made the
	// "nearest" flip on every step, and the hero paced between them for minutes - the sarcophagus
	// report. The target is kept while it still exists and has a free tile to stand on.
	static Point objectTarget { -1, -1 };
	static int objectTargetUntil = 0;
	// Local work first. The 200-tile reach sent the hero across the floor for one bookcase
	// while a chest stood in the room it was in, and that walk is what the "runs back and
	// forth" report was about as much as the loot/chest flip.
	bool keepTarget = false;
	if (objectTarget.x >= 0 && ticks < objectTargetUntil) {
		const Object *kept = FindObjectAtPosition(objectTarget);
		// The remembered target must respect the same write-offs as the search: the book at (58,28)
		// opened its text, was written off as "does not react" and was still operated for ever because
		// the sticky target never consulted DeadObjects() or the ignore window.
		const bool writtenOff = std::find(DeadObjects().begin(), DeadObjects().end(), objectTarget) != DeadObjects().end();
		const bool ignoredNow = objectTarget == containerIgnored && ticks < containerIgnoreUntil;
		if (kept != nullptr && !kept->_oDelFlag && !IsBlocked(objectTarget) && !writtenOff && !ignoredNow) {
			Point stand {};
			int standDistance = std::numeric_limits<int>::max();
			for (const Direction dir : AllDirections) {
				const Point next = objectTarget + dir;
				if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
					continue;
				const int candidate = player.position.tile.WalkingDistance(next);
				if (candidate < standDistance) {
					standDistance = candidate;
					stand = next;
				}
			}
			if (standDistance != std::numeric_limits<int>::max()) {
				objectPos = objectTarget;
				standOn = stand;
				keepTarget = true;
			}
		}
	}
	const bool local = keepTarget || FindLootableObject(player, LocalWorkRadius, objectPos, standOn);
	if (keepTarget || local || FindLootableObject(player, 200, objectPos, standOn)) {
		objectTarget = objectPos;
		objectTargetUntil = ticks + SweepFocusTicks;
		// The panel names the furniture, not just "a container".
		const Object *named = FindObjectAtPosition(objectPos);
		SetOrderDetail(named != nullptr ? std::string_view(named->name()) : std::string_view("a container"));
		if (player.position.tile.WalkingDistance(objectPos) <= 1) {
			Object *object = FindObjectAtPosition(objectPos);
			if (object == nullptr || !object->canInteractWith()) {
				containerIgnored = objectPos;
				containerIgnoreUntil = ticks + 900;
				return false;
			}
			// An object that keeps its "interactable" flag no matter how often it is operated
			// (or one the engine has no handler for) used to eat the same order every tick:
			// the hero stood at it swinging for ever. Three tries, then leave it alone.
			if (operateAttempted == objectPos) {
				if (++operateAttempts > OperateAttemptLimit) {
					TraceFmt("bot: object at (%d,%d) (type %d) does not react, leaving it", objectPos.x, objectPos.y, static_cast<int>(object->_otype));
					// Some objects keep their "interactable" flag however often they are used (the
					// Chamber of Bone warning book re-opens its text for ever). Write the tile off for
					// the whole run instead of walking back to it every few minutes.
					DeadObjects().push_back(objectPos);
					containerIgnored = objectPos;
					containerIgnoreUntil = ticks + 900;
					operateAttempted = { -1, -1 };
					operateAttempts = 0;
					return false;
				}
			} else {
				operateAttempted = objectPos;
				operateAttempts = 1;
			}
			player.walkpath[0] = WALK_NONE;
			player.destAction = ACTION_OPERATE;
			player.destParam1 = static_cast<int>(object - Objects);
			player.destParam2 = 0;
			TraceFmt("bot: searching object at (%d,%d) (type %d)", objectPos.x, objectPos.y, static_cast<int>(object->_otype));
			// Books and levers keep their "interactable" flag in the engine, so they need a pause
			// after each operation - but NOT a permanent write-off: a permanent one hid a book that
			// was never actually read (the order was swallowed while a text was open, or the hero
			// was pushed away) from both the sweep and the "chamber is empty" test, which is how the
			// chamber ended up left with an unread spell book and an untouched switch. Three attempts
			// (the limit above) still write it off for good if it really cannot be used.
			// Every container, not only books: the engine keeps an opened chest in the lootable list, so
			// the sweep went back to the same chest and "searched" it again and again. Write the tile off
			// for a while as soon as the order is given - one visit per container is enough.
			containerIgnored = objectPos;
			containerIgnoreUntil = ticks + (IsBookObject(*object) ? 900 : 300);
			if (IsBookObject(*object)) {
				// Read once, never again: a book or a lever has nothing more to give, and the attempted
				// counter is reset by every object handled in between, so the "three tries" write-off never
				// fired and the hero walked back to the same book every few minutes ("read the mythical
				// book again" for the third time).
				if (std::find(DeadObjects().begin(), DeadObjects().end(), objectPos) == DeadObjects().end())
					DeadObjects().push_back(objectPos);
			}
			usefulActions++;
			return true;
		}
		if (PathTo(player, standOn, false))
			return true;
		// Out of reach (a wall or a shut door in the way): leave it be for a while.
		TraceFmt("bot: object at (%d,%d) cannot be reached, leaving it", objectPos.x, objectPos.y);
		containerIgnored = objectPos;
		containerIgnoreUntil = ticks + 900;
		MarkBlocked(objectPos);
		return false;
	}
	Point barrel {};
	if (FindBarrelToSmash(player, LocalWorkRadius, barrel) || FindBarrelToSmash(player, 200, barrel)) {
		SetOrderDetail("a barrel");
		// The route ends ON the barrel (endspace=false) so PathTo() stops at it and smashes it,
		// the same way it opens a shut door in the way. Ending next to it left the hero standing
		// beside the barrel while this branch re-issued the walk every tick.
		if (PathTo(player, barrel, false))
			return true;
		// A barrel is a passage once smashed, not a wall: only skip it for a while.
		containerIgnored = barrel;
		containerIgnoreUntil = ticks + 900;
		return false;
	}
	return false;
}


} // namespace devilution::bot
