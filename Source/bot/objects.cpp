/**
 * @file bot/objects.cpp
 *
 * Implementation of the object handling.
 */
#include "bot/objects.h"

#include "bot/doors.h"
#include "bot/explore.h"
#include "bot/loot.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/pickup.h"
#include "bot/settings.h"
#include "bot/state.h"

#include <algorithm>
#include <limits>
#include "bot/trace.h"
#include "diablo.h"
#include "objects.h"
#include "quests.h"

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
	// Ogden's sign: the engine's OperateInnSignChest only opens this chest once Snotspill has
	// been spoken to (Quests[Q_LTBANNER]._qvar1 == 2). Listing it unconditionally made the sealed
	// chamber a permanent "chest still on the floor": the loot pass walked to it for ever, the
	// operate order did nothing, the container landed in the ignore list and the floor was then
	// declared looted with the box still shut and the hero standing next to it.
	case OBJ_SIGNCHEST:
		return Quests[Q_LTBANNER]._qvar1 >= 2;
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
	// The mushroom patch grows the black mushroom once the tome has been handed over; the
	// engine refuses the operate in every other state, so listing it unconditionally only
	// bought "cannot use this yet" attempts and a write-off.
	case OBJ_MUSHPATCH:
		return Quests[Q_MUSHROOM]._qactive == QUEST_ACTIVE && Quests[Q_MUSHROOM]._qvar1 >= QS_TOMEGIVEN
		    && Quests[Q_MUSHROOM]._qvar1 < QS_MUSHGIVEN;
	// Lazarus's staff stand: operating it is the only way the staff comes to exist, and the
	// storyteller takes the staff from the pack.
	case OBJ_LAZSTAND:
		return Quests[Q_BETRAYER]._qactive != QUEST_DONE && Quests[Q_BETRAYER]._qactive != QUEST_NOTAVAIL;
	// Story books are lore on the cathedral floors and quest text in the Crypt (the first
	// Crypt book starts the Na-Krul quest in the log). One read each: the engine clears the
	// selection region, so the object drops out of this list by itself.
	case OBJ_STORYBOOK:
		return true;
	// Crypt tomes, but not on floor 24: there the three tomes only wake Na-Krul in the order
	// 6, 7, 8 and the quest errand reads them in that order (see level.cpp).
	case OBJ_L5BOOKS:
		return currlevel != 24;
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

// A book or a lever whose operation was ordered but not yet confirmed by the engine. The engine
// clears the object's selection region when the operation really runs, so "still interactable"
// means the order was lost (a fight, an open text or a push took the tick). Declared before the
// audit below, which reports it, and defined with the rest of the operate state further down.
extern Point verifyObjectAt;
extern int verifyObjectAfter;
extern int verifyObjectTries;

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
	case OBJ_STORYBOOK:
	case OBJ_L5BOOKS:
		// Story books (and the Crypt tomes) clear their selection region when read, so the
		// operate-verification can treat one order as read and never come back.
		return true;
	// Quest books on a pedestal (Halls of the Blind, the Blood Stone, the Steel Tome) behave the
	// same way: OperateBookLever starts the quest and keeps the book interactable afterwards, so
	// the flag says nothing. InitializeBook() saves the open frame in _oVar6 and the first read
	// copies it into _oAnimFrame - the engine's own "already read" test, and the only one that
	// holds when the quest itself is not in this game.
	case OBJ_BLINDBOOK:
	case OBJ_BLOODBOOK:
	case OBJ_STEELTOME:
		return object._oAnimFrame != object._oVar6;
	default:
		return false;
	}
}

/**
 * @brief Objects mounted in a wall instead of standing on the floor.
 *
 * The Chamber of Bone hangs both books and its skull levers in the wall, and the lever of a
 * secret room does the same. blockedMap() is the list of tiles the hero gave up walking on, so
 * a wall-mounted object is "unreachable" there by definition and IsBlocked() hid every lever and
 * book of a room the hero had already crossed - which is how the chamber was declared empty with
 * an untouched switch and an unread tome still in it. The stand-on test below is the real filter:
 * these objects are used from a neighbour tile, never from their own.
 */
bool IsWallObject(const Object &object)
{
	switch (object._otype) {
	case OBJ_LEVER:
	case OBJ_L5LEVER:
	case OBJ_SWITCHSKL:
	case OBJ_BOOK2L:
	case OBJ_BOOK2R:
	case OBJ_BLINDBOOK:
	case OBJ_BLOODBOOK:
	case OBJ_STEELTOME:
	case OBJ_BOOKCASEL:
	case OBJ_BOOKCASER:
		return true;
	default:
		return false;
	}
}

/** @brief The nearest searchable object and a free tile to stand on while using it. */
bool FindLootableObject(const Player &player, int maxDistance, Point &objectPos, Point &standOn)
{
	bool found = false;
	int bestReach = -1;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (!IsLootableObject(object))
			continue;
		// "Bot: open containers" off: chests and furniture stay shut. Wall objects (quest
		// levers, blind/blood books, switches) are progress, not loot, and stay handled.
		if (!BotOpenContainers() && !IsWallObject(object))
			continue;
		if (IsBlocked(object.position) && !IsWallObject(object))
			continue;                   // already written off: no route to it
		if (object.position == containerIgnored && ticks < containerIgnoreUntil)
			continue;
		if (std::find(DeadObjects().begin(), DeadObjects().end(), object.position) != DeadObjects().end())
			continue;                   // used once, or no reaction: never again this run
		// The walk, not the crow: a chest behind a portcullis or in a sealed pocket used to win
		// every comparison on WalkingDistance and the hero stood at the bars until the caps ran
		// out. Unreachable is not a candidate at all.
		const int reach = ReachDistanceNear(object.position);
		if (reach < 0 || reach > maxDistance)
			continue;
		if (found && reach >= bestReach)
			continue;
		Point stand {};
		int standDistance = std::numeric_limits<int>::max();
		for (const Direction dir : AllDirections) {
			const Point next = object.position + dir;
			if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
				continue;
			const int candidate = ReachDistance(next);
			if (candidate >= 0 && candidate < standDistance) {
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
		bestReach = reach;
		found = true;
	}
	return found;
}

/** @brief The nearest unbroken barrel/urn/pod worth smashing; false when none is left. */
bool FindBarrelToSmash(const Player &player, int maxDistance, Point &barrel)
{
	// "Bot: open containers" off: barrels stay standing in the sweep. (A barrel that seals
	// the only corridor is still smashed by the router itself, via GetBarrelIndex.)
	if (!BotOpenContainers())
		return false;
	bool found = false;
	int bestReach = -1;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag || !object.IsBreakable() || !object._oSolidFlag)
			continue;
		// Standing on the tile ends the story: a smashed barrel keeps its entry in the object
		// list for a while, so the queue kept picking the tile under the hero's own feet,
		// PathTo() answered "already there", no step was ever taken and the loot pass froze
		// on the spot (only a walk-out on the stall timer broke the loop).
		if (object.position == player.position.tile || object.position == player.position.future)
			continue;
		// A barrel the bot failed to reach once is still a passage: the blocked map must not
		// hide it (that is how a corridor behind a barrel became unreachable for good). The
		// temporary ignore window set by the caller is the only filter here.
		if (object.position == containerIgnored && ticks < containerIgnoreUntil)
			continue;
		const int reach = ReachDistanceNear(object.position);
		if (reach < 0 || reach > maxDistance)
			continue;
		if (found && reach >= bestReach)
			continue;
		bestReach = reach;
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
	if (FindLootableObject(player, LootReachAll, target, stand))
		return true;
	Point barrel {};
	return FindBarrelToSmash(player, LootReachAll, barrel);
}

/**
 * @brief Anything still to collect on this floor: a pile, a chest, a bookcase, a barrel.
 *
 * The floor is not over while loot is lying on it, and HasWorkLeft() does not answer that
 * question: it counts the frontier and shut doors too, so once the map was walked the hero
 * took the stairs with gold and chests left behind. The pack is the last word on a floor,
 * not the coverage map.
 */
/**
 * @brief Why the sweep thinks the floor is clean: one tally line per reason.
 *
 * Never guess at a filter: a chest can be skipped as blocked, written off as dead, in its
 * ignore window, without a route, too far for the radius, or with no free tile beside it.
 * The tally says which of those actually fires.
 */
void TraceLootAudit(const Player &player)
{
	int lootable = 0;
	int blocked = 0;
	int dead = 0;
	int ignored = 0;
	int unreachable = 0;
	int far = 0;
	int nostand = 0;
	Point sample { -1, -1 };
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (!IsLootableObject(object))
			continue;
		lootable++;
		sample = object.position;
		if (IsBlocked(object.position) && !IsWallObject(object)) {
			blocked++;
			continue;
		}
		if (object.position == containerIgnored && ticks < containerIgnoreUntil) {
			ignored++;
			continue;
		}
		if (std::find(DeadObjects().begin(), DeadObjects().end(), object.position) != DeadObjects().end()) {
			dead++;
			continue;
		}
		const int reach = ReachDistanceNear(object.position);
		if (reach < 0) {
			unreachable++;
			continue;
		}
		if (reach > 200) {
			far++;
			continue;
		}
		bool standFound = false;
		for (const Direction dir : AllDirections) {
			const Point next = object.position + dir;
			if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
				continue;
			if (ReachDistance(next) >= 0)
				standFound = true;
		}
		if (!standFound)
			nostand++;
	}
	TraceFmt("bot: loot audit: lootable=%d blocked=%d dead=%d ignored=%d unreachable=%d far=%d nostand=%d (sample %d,%d)",
	    lootable, blocked, dead, ignored, unreachable, far, nostand, sample.x, sample.y);
	// A tally says how many doors closed, not which one. Name every container that is left,
	// with the flag that killed it: the next report must not need another run to explain a
	// floor declared clean while chests still stand on it.
	int named = 0;
	for (int i = 0; i < MAXOBJECTS && named < 12; i++) {
		const Object &object = Objects[i];
		if (!IsLootableObject(object))
			continue;
		named++;
		const bool deadOne = std::find(DeadObjects().begin(), DeadObjects().end(), object.position) != DeadObjects().end();
		const bool ignoredNow = object.position == containerIgnored && ticks < containerIgnoreUntil;
		TraceFmt("bot: loot audit object type=%d at (%d,%d) wall=%d interact=%d blocked=%d dead=%d ignored=%d reach=%d",
		    static_cast<int>(object._otype), object.position.x, object.position.y,
		    IsWallObject(object) ? 1 : 0, object.canInteractWith() ? 1 : 0,
		    (IsBlocked(object.position) && !IsWallObject(object)) ? 1 : 0, deadOne ? 1 : 0, ignoredNow ? 1 : 0,
		    ReachDistanceNear(object.position));
	}
	if (verifyObjectAt.x >= 0)
		TraceFmt("bot: loot audit waiting for (%d,%d) to react, attempt %d", verifyObjectAt.x, verifyObjectAt.y, verifyObjectTries + 1);
	// The piles: it is not enough that "loose" is non-zero - most of them may be pieces the
	// pack policy refuses. Say how many the collection order wants and where the first ones lie.
	int floorItems = 0;
	int wantedItems = 0;
	int refusedItems = 0;
	int carriedItems = 0;
	int onStairs = 0;
	int listedItem = 0;
	for (int i = 0; i < MAXITEMS; i++) {
		const Item &item = Items[i];
		if (item.isEmpty())
			continue;
		// Only what the map grid points at lies on the floor. The rest of the array is the
		// hero's pack, her belt and her worn gear: counting those made a swept floor read
		// "floor=36 wanted=30 offmap=36" and sent two runs hunting a pile that was in her pack.
		if (dItem[item.position.x][item.position.y] != i + 1) {
			carriedItems++;
			continue;
		}
		floorItems++;
		if (IsLevelTrigger(item.position))
			onStairs++;
		if (!WantsLootItem(player, item)) {
			refusedItems++;
			continue;
		}
		wantedItems++;
		if (listedItem < 10) {
			listedItem++;
			TraceFmt("bot: loot audit item type=%d value=%d gold=%d at (%d,%d) map=%d stairs=%d reach=%d",
			    static_cast<int>(item._itype), item._iIvalue, item.isGold() ? 1 : 0,
			    item.position.x, item.position.y, 1, IsLevelTrigger(item.position) ? 1 : 0,
			    ReachDistanceNear(item.position));
		}
	}
	TraceFmt("bot: loot audit items: floor=%d wanted=%d refused=%d carried=%d onstairs=%d", floorItems, wantedItems, refusedItems, carriedItems, onStairs);
}

bool LootWorkLeft(const Player &player)
{
	// One answer per tick, however many callers ask: the phase machine, the descent gate and
	// the combat exemption below all consult it, and each uncached call re-scans every pile,
	// chest and barrel on the floor. A tick of staleness changes no decision (a pickup or an
	// operate ordered this tick resolves on the next one anyway).
	static int cachedTick = -1;
	static bool cached = false;
	if (cachedTick == ticks)
		return cached;
	cachedTick = ticks;
	bool work = false;
	if (FindLootItem(player, LootReachAll) >= 0) {
		work = true;
	} else {
		Point target {};
		Point stand {};
		if (FindLootableObject(player, LootReachAll, target, stand)) {
			work = true;
		} else {
			Point barrel {};
			work = FindBarrelToSmash(player, LootReachAll, barrel);
		}
	}
	if (!work && ticks % 300 == 0)
		TraceLootAudit(player);
	cached = work;
	return cached;
}

int RemainingObjectWork()
{
	const std::vector<Point> &dead = DeadObjects();
	int count = 0;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag)
			continue;
		if (std::find(dead.begin(), dead.end(), object.position) != dead.end())
			continue;
		const bool container = IsLootableObject(object) && (!IsBlocked(object.position) || IsWallObject(object));
		const bool barrel = object.IsBreakable() && object._oSolidFlag;
		if (container || barrel)
			count++;
	}
	return count;
}

Point containerIgnored {};
int containerIgnoreUntil = 0;
Point operateAttempted {};
int operateAttempts = 0;
// A book or a lever whose operation was ordered but not yet confirmed by the engine. The engine
// clears the object's selection region when the operation really runs, so "still interactable"
// means the order was lost (a fight, an open text or a push took the tick).
Point verifyObjectAt { -1, -1 };
int verifyObjectAfter = 0;
int verifyObjectTries = 0;
// The object the loot queue chose. It outranks "nearest" for the next few ticks, so
// the search below cannot pull the hero to a chest the queue had already beaten.
Point objectForced {};
int objectForcedUntil = 0;
// The loot target the queue is walking to right now, the closest walk distance it ever got to
// it, and since when. LootStep() drops the target when the distance stops shrinking.
Point lootTargetAt { -1, -1 };
int lootTargetBest = 1 << 30;
int lootTargetSince = 0;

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
	// Did the last book/lever order land? The engine clears the object's selection region only
	// when the operation really ran, so an object that is still interactable this long after the
	// order was issued never got it. Retry it, and give up on it for good after a few of those -
	// with a line in the trace, so a room that ends up "clean" says why.
	if (verifyObjectAt.x >= 0 && ticks >= verifyObjectAfter) {
		const Point waiting = verifyObjectAt;
		const Object *checked = FindObjectAtPosition(waiting);
		if (checked == nullptr || checked->_oDelFlag || !checked->canInteractWith()) {
			verifyObjectAt = { -1, -1 };
			verifyObjectTries = 0;
		} else if (++verifyObjectTries > OperateAttemptLimit) {
			TraceFmt("bot: object at (%d,%d) (type %d) never reacted to %d orders, leaving it", waiting.x, waiting.y, static_cast<int>(checked->_otype), verifyObjectTries);
			if (std::find(DeadObjects().begin(), DeadObjects().end(), waiting) == DeadObjects().end())
				DeadObjects().push_back(waiting);
			verifyObjectAt = { -1, -1 };
			verifyObjectTries = 0;
		} else {
			TraceFmt("bot: object at (%d,%d) (type %d) did not react yet (attempt %d of %d), ordering again", waiting.x, waiting.y, static_cast<int>(checked->_otype), verifyObjectTries + 1, OperateAttemptLimit + 1);
			if (containerIgnored == waiting) {
				containerIgnored = { -1, -1 };
				containerIgnoreUntil = 0;
			}
			verifyObjectAfter = ticks + 60;
		}
	}
	// Stick to the container already being walked to. Two containers a few tiles apart made the
	// "nearest" flip on every step, and the hero paced between them for minutes - the sarcophagus
	// report. The target is kept while it still exists and has a free tile to stand on.
	static Point objectTarget { -1, -1 };
	static int objectTargetUntil = 0;
	// The loot queue compares every candidate on the floor and may pick this object while a
	// nearer-looking one exists. Honour the choice: it becomes the kept target, with the
	// same write-off and free-tile checks as any other.
	if (objectForced.x >= 0 && ticks < objectForcedUntil)
		objectTarget = objectForced;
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
		const bool blockedNow = IsBlocked(objectTarget) && (kept == nullptr || !IsWallObject(*kept));
		if (kept != nullptr && !kept->_oDelFlag && !blockedNow && !writtenOff && !ignoredNow) {
			Point stand {};
			int standDistance = std::numeric_limits<int>::max();
			for (const Direction dir : AllDirections) {
				const Point next = objectTarget + dir;
				if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
					continue;
				// The real walk, not the crow: WalkingDistance picked the tile behind the wall when
				// a usable one was two steps around it, PathTo failed and the container was left
				// alone for the rest of the run.
				const int candidate = ReachDistance(next);
				if (candidate >= 0 && candidate < standDistance) {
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
	if (keepTarget || local || FindLootableObject(player, LootReachAll, objectPos, standOn)) {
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
			// Books and levers: the engine clears the object's selection region at the moment the
			// operation really runs, so the object itself can be asked whether the order landed.
			// The order used to be written off the instant it was issued, which is how the chamber
			// lost its skull lever and its tome: one order swallowed by a fight or an open text and
			// the object was invisible for the rest of the run, the loot pass found nothing left to
			// do and the floor was "clean". Ask again a moment later instead.
			// Every container, not only books: the engine keeps an opened chest in the lootable list,
			// so the sweep went back to the same chest again and again. Write the tile off for a
			// while as soon as the order is given - one visit per container is enough.
			containerIgnored = objectPos;
			if (IsBookObject(*object)) {
				if (verifyObjectAt != objectPos) {
					verifyObjectAt = objectPos;
					verifyObjectTries = 0;
				}
				verifyObjectAfter = ticks + 100;
				containerIgnoreUntil = ticks + 120;
			} else {
				containerIgnoreUntil = ticks + 300;
			}
			usefulActions++;
			return true;
		}
		if (PathTo(player, standOn, false))
			return true;
		// Out of reach for the moment: a shut door, a monster in the way, a body on the step.
		// Leave it alone for a while but do NOT write the tile off for good - MarkBlocked() is
		// the permanent list and FindLootableObject() skips everything on it. One failed walk
		// used to hide the container from every later search: 71 objects on the floor and the
		// loot pass opened none of them.
		TraceFmt("bot: object at (%d,%d) cannot be reached for now (stand (%d,%d))", objectPos.x, objectPos.y, standOn.x, standOn.y);
		containerIgnored = objectPos;
		containerIgnoreUntil = ticks + 300;
		return false;
	}
	Point barrel {};
	if (FindBarrelToSmash(player, LocalWorkRadius, barrel) || FindBarrelToSmash(player, LootReachAll, barrel)) {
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

/**
 * @brief The next job on the floor, of whatever kind is cheapest to walk to.
 *
 * One queue, not a pass per kind. Everything the hero can do here - a pile of gold, a weapon,
 * a chest, a bookcase, a lever, a barrel - is a candidate, each measured with the walk it
 * costs, and the cheapest candidate wins. A chest standing next to the hero therefore comes
 * before a coin across the room, which is what "efficient" means here.
 *
 * @return 0 nothing to do, 1 picking a pile up, 2 operating an object, 3 going for a barrel.
 */
int LootStep(Player &player)
{
	// A candidate that refuses the tick - the pile cannot be reached after all, the chest has
	// no free tile to stand on - is dropped and the queue is asked again, so the rest of the
	// floor still gets the tick. Before this the whole queue stood still on the first refusal
	// and the sweep walked the hero off to the stairs with a chest standing next to it.
	bool itemOk = true;
	bool objectOk = true;
	bool barrelOk = true;

	for (int round = 0; round < 3; round++) {
		LootTarget pick;
		int bestDistance = std::numeric_limits<int>::max();

		// Piles: gold, weapons, potions, quest pieces - FindLootItem() already skips the ones the
		// pack will not take and the ones written off.
		const int item = itemOk ? FindLootItem(player, LootReachAll) : -1;
		if (item >= 0) {
			const int distance = ReachDistanceNear(Items[item].position);
			if (distance >= 0 && distance < bestDistance) {
				bestDistance = distance;
				pick.kind = LootKind::Item;
				pick.index = item;
				pick.at = Items[item].position;
			}
		}

		// Containers, books and levers. FindLootableObject() answers "nearest", which is exactly
		// the one candidate this queue needs from that kind.
		Point objectPos {};
		Point standOn {};
		int objectReach = -1;
		if (objectOk && FindLootableObject(player, LootReachAll, objectPos, standOn))
			// The same walk metric the piles and the barrels are measured with. ReachDistance()
			// read the one stand tile FindLootableObject happened to hand back, so a chest that
			// could be worked from a neighbour read "unreachable" and lost against every pile.
			objectReach = ReachDistanceNear(objectPos);
		if (objectReach >= 0 && objectReach < bestDistance) {
			bestDistance = objectReach;
			pick.kind = LootKind::Object;
			pick.at = objectPos;
			pick.stand = standOn;
		}

		// Barrels are smashed through the route code, so the nearest one is a candidate like any
		// other: a barrel in the way is cheaper than a chest across the room.
		Point barrel {};
		if (barrelOk && FindBarrelToSmash(player, LootReachAll, barrel)) {
			const int distance = ReachDistanceNear(barrel);
			if (distance >= 0 && distance < bestDistance) {
				bestDistance = distance;
				pick.kind = LootKind::Barrel;
				pick.at = barrel;
			}
		}

		pick.distance = bestDistance == std::numeric_limits<int>::max() ? -1 : bestDistance;

		// A target the path code accepts but the walk never delivers must not own the queue for
		// ever. One floor spent 2400 ticks pacing between (79,31) and (83,32) - "no step for 46
		// ticks", "the corner blocks the step" - while the same chest stayed loot=1(78,30) and
		// 54 items lay about. Count the ticks on one target and drop it once the walk distance
		// stops shrinking, so the rest of the floor still gets collected; it comes back after
		// LootIgnoreTicks if the hero is somewhere else by then.
		if (pick.kind != LootKind::None) {
			const bool improved = pick.at == lootTargetAt && bestDistance < lootTargetBest;
			if (pick.at != lootTargetAt || improved) {
				lootTargetAt = pick.at;
				lootTargetBest = bestDistance;
				lootTargetSince = ticks;
			} else if (ticks - lootTargetSince > LootStuckTicks) {
				TraceFmt("bot: dropping the loot target (%d,%d) after %d ticks without getting closer (reach %d)", pick.at.x, pick.at.y, ticks - lootTargetSince, bestDistance);
				if (pick.kind == LootKind::Item) {
					pickupIgnored = pick.index;
					pickupIgnoredAt = pick.at;
					pickupIgnoreUntil = ticks + LootIgnoreTicks;
					itemOk = false;
				} else {
					containerIgnored = pick.at;
					containerIgnoreUntil = ticks + LootIgnoreTicks;
					objectForcedUntil = 0;
					if (pick.kind == LootKind::Object)
						objectOk = false;
					else
						barrelOk = false;
				}
				lootTargetAt = { -1, -1 };
				lootTargetBest = std::numeric_limits<int>::max();
				continue;
			}
		}

		switch (pick.kind) {
		case LootKind::Item:
			if (PickUpItemIndex(player, pick.index))
				return 1;
			itemOk = false;         // this pile will not come: let the rest of the queue try
			break;
		case LootKind::Object:
			objectForced = pick.at;
			objectForcedUntil = ticks + SweepFocusTicks;
			if (OperateNearbyObject(player))
				return 2;
			// It would not do (no free tile, out of reach): let the rest of the queue have the tick.
			objectForcedUntil = 0;
			objectOk = false;
			break;
		case LootKind::Barrel: {
			SetOrderDetail("a barrel");
			// A barrel stands on a tile nobody walks on, so a route onto it can only fail - and
			// it did: "no route to (32,78) from (33,79): exhausted after 2427 tiles (goal
			// walkable 0)" eight times in sixty ticks while the hero stood right beside it.
			// The engine smashes a breakable from a neighbouring tile, so swing from there.
			int barrelIndex = -1;
			const bool barrelKnown = GetBarrelIndex(pick.at, barrelIndex);
			if (barrelKnown && pick.at.WalkingDistance(player.position.future) <= 1)
				return SmashBarrel(player, pick.at, barrelIndex) ? 3 : 0;
			if (PathTo(player, pick.at, false))
				return 3;
			// Too far to hit yet: walk to the reachable tile beside it rather than to the barrel.
			if (barrelKnown) {
				Point beside {};
				int besideDistance = -1;
				for (const Direction direction : AllDirections) {
					const Point next = pick.at + direction;
					const int distance = ReachDistance(next);
					if (distance < 0 || (besideDistance >= 0 && distance >= besideDistance))
						continue;
					beside = next;
					besideDistance = distance;
				}
				if (besideDistance >= 0 && PathTo(player, beside, false))
					return 3;
			}
			containerIgnored = pick.at;
			containerIgnoreUntil = ticks + 900;
			barrelOk = false;
			break;
		}
		case LootKind::None:
			return 0;               // the queue is empty, nothing here to report
		}
	}
	if (ticks % 300 == 0)
		TraceFmt("bot: loot queue idle with candidates left (item=%d object=%d barrel=%d)", itemOk ? 1 : 0, objectOk ? 1 : 0, barrelOk ? 1 : 0);
	return 0;
}

} // namespace devilution::bot
