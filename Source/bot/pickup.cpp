/**
 * @file bot/pickup.cpp
 *
 * Implementation of the loot pickup.
 */
#include "bot/pickup.h"

#include "bot/shops.h"

#include <algorithm>
#include <cstdio>

#include "bot/combat.h"
#include "bot/explore.h"
#include "bot/items.h"
#include "bot/loot.h"
#include "bot/rooms.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "inv.h"
#include "items.h"

namespace devilution::bot {

int pickupTarget = -1;
int pickupSince = 0;
Point pickupFrom {};
int pickupIgnored = -1;
Point pickupIgnoredAt { -1, -1 };
int pickupIgnoreUntil = 0;
int pickupNoRoomUntil = 0;

/** @brief Drop the cheapest non-quest item carried, to make room for a quest piece. */
bool DropCheapestItem(Player &player)
{
	int cheapest = -1;
	int cheapestValue = 1 << 20;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || item.isGold() || item._iClass == ICLASS_QUEST)
			continue;
		if (item._iMagical == ITEM_QUALITY_UNIQUE)
			continue;               // a unique keeps its pack slot: the stash errand collects it
		if (item._iIvalue >= cheapestValue)
			continue;
		cheapest = i;
		cheapestValue = item._iIvalue;
	}
	if (cheapest < 0)
		return false;
	const std::string name { player.InvList[cheapest].getName() };
	if (!InvDropItem(player, cheapest + INVITEM_INV_FIRST))
		return false;
	TraceFmt("bot: dropped %s (value %d) to make room", name.c_str(), cheapestValue);
	usefulActions++;
	return true;
}

/**
 * @brief Nearest pile worth walking to, without side effects.
 *
 * The sweep compares this distance with the nearest chest, bookcase or barrel and does
 * whichever is closer, so the hero no longer finishes every coin on the floor before walking
 * to the chest standing next to it.
 */
/**
 * @brief True when a unique item is lying within @p reach of the hero.
 *
 * A room full of monsters in front of a unique is a job in order: kill them, then take it. The sweep
 * kept trading that pickup for chests and barrels, so the amulet stayed on the floor while the hero
 * circled the room.
 */
bool UniqueLootNear(const Player &player, int reach)
{
	const Point self = player.position.tile;
	for (int i = 0; i < ActiveItemCount; i++) {
		const int ii = ActiveItems[i];
		const Item &item = Items[ii];
		if (item.isEmpty() || item._iMagical != ITEM_QUALITY_UNIQUE)
			continue;
		if (dItem[item.position.x][item.position.y] == 0)
			continue;
		if (IsLevelTrigger(item.position))
			continue;               // on the stairs: walking there changes the floor
		if (self.WalkingDistance(item.position) <= reach)
			return true;
	}
	return false;
}

// The pile the loot queue is walking to right now. The walk metric is rebuilt from the hero's
// own tile (BuildReach), so "nearest" flips to a neighbouring pile on nearly every step: PathTo
// then rewrites the walkpath the other way and the hero turns around before it reaches anything -
// the stutter along the wall in the loot pass, taking only what the walk happened to cross.
// The anchor holds the queue on one pile until it is taken, clearly loses, or goes stale.
static Point lootAnchor { -1, -1 };
static int lootAnchorUntil = 0;
/** Tiles a rival pile must win by before the anchored one is dropped. */
constexpr int LootStickySlack = 6;
/** Ticks the anchor survives without being refreshed by a search that still finds it. */
constexpr int LootAnchorTicks = 400;

bool FindBestLoot(const Player &player, Point &at, int reach)
{
	int bestReach = -1;
	bool found = false;
	int anchorReach = -1;
	bool anchorLive = false;
	for (int i = 0; i < ActiveItemCount; i++) {
		const int ii = ActiveItems[i];
		if ((ii == pickupIgnored || Items[ii].position == pickupIgnoredAt) && ticks < pickupIgnoreUntil)
			continue;
		const Item &item = Items[ii];
		if (item.isEmpty() || dItem[item.position.x][item.position.y] == 0)
			continue;
		// Loot lying ON a staircase cannot be picked up by walking to it: stepping there changes the
		// level first. The gold on the way up sent the hero a floor up, then down again, then up again.
		if (IsLevelTrigger(item.position))
			continue;
		// A pile the pack has no hole for is not a target: the walk ended in "no room" and
		// the same choice was made again on the next tick.
		if (!CanTakeLootItem(player, item))
			continue;
		// Same metric the furniture comparison uses, or the two "closest" answers are not
		// comparable and the sweep flips between a pile and a chest on every tick. And it must be
		// the walk: a pile behind a portcullis was "two tiles away" and the hero never got there.
		const int reachDistance = ReachDistanceNear(item.position);
		if (reachDistance < 0 || reachDistance > reach)
			continue;
		if (item.position == lootAnchor && ticks < lootAnchorUntil) {
			anchorLive = true;
			anchorReach = reachDistance;
			continue;
		}
		// A hero with no healing flask at all walks straight past a chest for one: the next
		// fight is already coming, and a potion on the floor outranks every other pile.
		int score = reachDistance;
		if (PackPotionCount(player) == 0 && IsAnyOf(item._iMiscId, IMISC_HEAL, IMISC_FULLHEAL))
			score -= 100000;
		if (found && score >= bestReach)
			continue;
		bestReach = score;
		at = item.position;
		found = true;
	}
	// The anchored pile keeps the queue unless another one is cheaper by a corridor's worth.
	if (anchorLive && (!found || anchorReach <= bestReach + LootStickySlack)) {
		bestReach = anchorReach;
		at = lootAnchor;
		found = true;
	}
	if (found) {
		lootAnchor = at;
		lootAnchorUntil = ticks + LootAnchorTicks;
	}
	return found;
}

int LootInterruptRadius()
{
	return pickupTarget >= 0 ? 1 : LootSafeRadius;
}

bool PickUpNearby(Player &player, int reach)
{
	// Nothing on this floor fits the pack right now: do not spend ticks walking to piles
	// that will only be left where they lie. The town trip the flag earns is the cure.
	if (ticks < pickupNoRoomUntil)
		return false;
	const Point self = player.position.tile;
	const int selfRoom = RoomAt(self);
	int best = -1;
	// A dungeon room is 8-12 tiles across, so a 7-tile reach left most loot behind: the
	// hero walked past gold and went to town instead of buying a scroll with it.
	int bestDistance = reach;
	for (int i = 0; i < ActiveItemCount; i++) {
		const int ii = ActiveItems[i];
		if ((ii == pickupIgnored || Items[ii].position == pickupIgnoredAt) && ticks < pickupIgnoreUntil)
			continue;
		const Item &item = Items[ii];
		if (item.isEmpty())
			continue;
		if (dItem[item.position.x][item.position.y] == 0)
			continue;
		// Gold lying ON a staircase: walking there changes the floor before the item is taken, which
		// is the up-down-up loop the player reported. The stairs belong to the stair errand alone.
		if (IsLevelTrigger(item.position))
			continue;
		if (!WantsLootItem(player, item)) {
			// Luggage nobody will wear or sell: block its tile so the floor sweep does not
			// wait for it either. It is still picked up if it ever becomes useful, because
			// this scan does not consult the blocked map.
			MarkBlocked(item.position);
			continue;
		}
		// Wanted, but the pack has no hole for it: the walk would only end in "no room in the
		// pack" twenty tiles later. The pack is the blocker, so say so and let the town trip
		// make room - that is what packFull is read for.
		if (item._iClass != ICLASS_QUEST && !item.isGold() && !CanFitItemInInventory(player, item)) {
			packFull = true;
			continue;
		}
		// The hero's own room first, for the same reason as the combat target: a coin in the next
		// room is not worth crossing a fight for, and chasing it produced the loot ping-pong.
		int distance = std::abs(item.position.x - self.x) + std::abs(item.position.y - self.y);
		if (selfRoom >= 0 && RoomAt(item.position) != selfRoom)
			distance += OtherRoomPenalty;
		if (distance < bestDistance) {
			bestDistance = distance;
			best = ii;
		}
	}
	if (best < 0)
		return false;

	// Stick to the pile already chosen. Re-picking the nearest pile every tick made the hero
	// pace between two piles on opposite sides of the room: each step made the other pile the
	// nearer one, so "nearest loot" flipped back and forth and neither pile was ever reached.
	if (pickupTarget >= 0 && pickupTarget != best) {
		bool keep = false;
		for (int i = 0; i < ActiveItemCount; i++) {
			if (ActiveItems[i] != pickupTarget)
				continue;
			const Item &held = Items[pickupTarget];
			const bool ignored = (pickupTarget == pickupIgnored || held.position == pickupIgnoredAt) && ticks < pickupIgnoreUntil;
			keep = !held.isEmpty() && !ignored && WantsLootItem(player, held);
			break;
		}
		if (keep)
			best = pickupTarget;
	}
	return PickUpItemIndex(player, best);
}

/**
 * @brief The Clear pass's opportunistic pickup: a wanted pile on the hero's tile or one step
 * beside it, grabbed without a walk of its own.
 *
 * O(1) tile probes instead of PickUpNearby's floor scan: the hunting pass calls this whenever
 * no fight owns the tick, and the piles it takes here are piles the loot pass would otherwise
 * walk back across the floor for. Staircase piles are refused for the same reason as in
 * PickUpNearby (stepping there changes the floor), and a wanted-but-unfitting pile still
 * raises the pack-full flag the town trip reads.
 */
bool PickUpUnderfoot(Player &player)
{
	if (ticks < pickupNoRoomUntil)
		return false;
	const Point self = player.position.tile;
	static const Displacement steps[] = { {}, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	for (const Displacement step : steps) {
		const Point at = self + step;
		if (!InDungeonBounds(at))
			continue;
		const int di = dItem[at.x][at.y];
		if (di == 0)
			continue;
		const int ii = di - 1;
		const Item &item = Items[ii];
		if (item.isEmpty())
			continue;
		if ((ii == pickupIgnored || at == pickupIgnoredAt) && ticks < pickupIgnoreUntil)
			continue;
		if (IsLevelTrigger(at))
			continue;
		if (!WantsLootItem(player, item))
			continue;
		if (item._iClass != ICLASS_QUEST && !item.isGold() && !CanFitItemInInventory(player, item)) {
			packFull = true;
			continue;
		}
		return PickUpItemIndex(player, ii);
	}
	return false;
}

/** @brief The nearest pile worth carrying within @p reach, or -1 when there is none.
 *
 * FindBestLoot() already answers "nearest" with the walk metric the furniture comparison uses;
 * the queue needs the index so it can hand exactly that pile to PickUpItemIndex().
 */
int FindLootItem(const Player &player, int reach)
{
	Point at {};
	if (!FindBestLoot(player, at, reach))
		return -1;
	for (int i = 0; i < ActiveItemCount; i++) {
		if (Items[ActiveItems[i]].position == at)
			return ActiveItems[i];
	}
	return -1;
}

/**
 * @brief Take the pile with index @p best: walk to it, ask the engine for it, keep the pack honest.
 *
 * Split out of PickUpNearby() so the loot queue can hand the hero the pile it picked instead of
 * letting the pickup scan re-pick one of its own.
 */
bool PickUpItemIndex(Player &player, int best)
{
	const Point self = player.position.tile;
	if (best != pickupTarget) {
		pickupTarget = best;
		pickupSince = ticks;
		pickupFrom = self;
	}
	// The panel says what is being picked up, not just "looting".
	SetOrderDetail(Items[best]._itype == ItemType::Gold ? std::string_view("gold") : std::string_view(Items[best].getName()));
	// The sticky choice may be farther than the fresh nearest; the arrival test below must
	// measure the pile actually being walked to.
	const int bestDistance = std::abs(Items[best].position.x - self.x) + std::abs(Items[best].position.y - self.y);
	// A pile behind a wall or under a shop counter would otherwise keep the bot
	// standing in place forever: it reports "work in progress" on every tick.
	if (ticks - pickupSince > PickupStuckTicks && self.WalkingDistance(pickupFrom) < 2) {
		char line[160];
		std::snprintf(line, sizeof(line), "bot: loot at (%d, %d) unreachable, leaving it for now", Items[best].position.x, Items[best].position.y);
		Trace(line);
		// Only the pickup gives up, not the map: MarkBlocked() here poisoned the navigation for the
		// rest of the floor, and the bot then "walked in different directions and picked nothing up"
		// because every such tile - and the route through it - had become a wall.
		IgnorePickup(best, Items[best].position);
		return false;
	}

	if (bestDistance <= 1) {
		const Point at = Items[best].position;
		// Why a pile underfoot is not taken is not visible from the outside: the panel says "picking
		// up", the hero stands on the gold and nothing happens. One line per attempt names the item,
		// the tile, the pack test and whether the engine refused it.
		TraceFmt("bot: pickup attempt item=%d type=%d gold=%d at=(%d,%d) self=(%d,%d) cells=%d fits=%d",
		    best, static_cast<int>(Items[best]._itype), Items[best]._itype == ItemType::Gold ? 1 : 0,
		    at.x, at.y, self.x, self.y, FreeInventoryCells(player), CanFitItemInInventory(player, Items[best]) ? 1 : 0);
		const int type = static_cast<int>(Items[best]._itype);
		const bool gold = Items[best]._itype == ItemType::Gold;
		const bool pickedUnique = Items[best]._iMagical == ITEM_QUALITY_UNIQUE;
		const bool pickedQuest = Items[best]._iClass == ICLASS_QUEST;
		const StringOrView pickedNameHolder = Items[best].getName(); // owns the name while it is copied below
		const std::string pickedName(pickedNameHolder.str().data(), pickedNameHolder.str().size());
		// Everything but a potion or a scroll has to fit the pack grid as one block. With a
		// fragmented pack AutoGetItem() cannot place a bow or a suit of armour, the hero says
		// "I can't carry anymore" and the pile lands back on the same tile; asking first keeps
		// the speech and the pointless call out of the loop.
		if (!gold && !CanFitItemInInventory(player, Items[best])) {
			// A quest piece never gets left behind: the Tavern Sign is a multi-cell item and a
			// fragmented pack has no hole for it, so the hero stood over it and "could not pick it
			// up". Drop the cheapest thing carried instead, then walk over it again.
			if (Items[best]._iClass == ICLASS_QUEST && DropCheapestItem(player)) {
				const std::string_view questName = Items[best].getName().str();
				TraceFmt("bot: made room in the pack for the quest piece %.*s", static_cast<int>(questName.size()), questName.data());
				return true;            // retry on the next tick, the pack just changed
			}
			TraceFmt("bot: no room in the pack for item %d (type %d) at (%d, %d), leaving it", best, type, at.x, at.y);
			pickupNoRoomUntil = ticks + PickupForgetTicks;
			packFull = true;
			IgnorePickup(best, at);
			return false;
		}
		AutoGetItem(player, &Items[best], best);
		pickupTarget = -1;
		// AutoGetItem() silently puts an item the hero cannot take back on the floor (a full
		// pack, gold at the cap). Trusting the call made the bot stand on that tile and order
		// the same pickup for hundreds of ticks (253 identical "picked up" lines in two
		// minutes) and, because this branch returns early, the full-pack trip home never ran.
		if (dItem[at.x][at.y] != 0) {
			TraceFmt("bot: cannot take item %d (type %d) at (%d, %d), leaving it", best, type, at.x, at.y);
			pickupNoRoomUntil = ticks + PickupForgetTicks;
			packFull = true;
			IgnorePickup(best, at);
			return false;
		}
		townSoldOut = false;                // new loot, so the smith is worth another visit
		packFull = false;                   // something fitted, so the pack is not the blocker
		TraceFmt("bot: picked up item %d (type %d) at (%d, %d)", best, type, at.x, at.y);
		if (pickedUnique) {
			NoteMoment(std::string("Claimed the unique ") + pickedName, UiFlags::ColorWhitegold);
		} else if (pickedQuest) {
			NoteMoment(std::string("Found the quest piece ") + pickedName, UiFlags::ColorUiGold);
		}
		// An elixir of strength is a point of strength the moment it is opened, and a point
		// wasted the moment it is not: the pack carried it to the stash for a hundred runs
		// while the hero's attribute sat below the cap. Drink it while standing on the spot.
		DrinkStatElixir(player);
		usefulActions++;
		return true;
	}

	if (!IsBusy(player)) {
		wantsMove = true;
		const Point at = Items[best].position;
		bool walked = PathTo(player, at, false);
		if (!walked && Items[best]._iClass == ICLASS_QUEST) {
			for (const Direction dir : AllDirections) {
				const Point next = at + dir;
				if (InDungeonBounds(next) && PosOkPlayer(player, next) && PathTo(player, next, false)) {
					walked = true;
					break;
				}
			}
		}
		if (!walked) {
			// Do not blacken the tile: a pile that is only temporarily blocked (a monster standing
			// on it, a barrel to smash first) becomes reachable again in a moment.
			TraceFmt("bot: no route onto the loot at (%d,%d) yet, leaving it for now", at.x, at.y);
			IgnorePickup(best, at);
			return false;
		}
	}
	return true;
}


/** @brief True while loot the hero can still walk to is lying on this floor.
 *
 * dItem marks every item placed anywhere on the level, so this sees the pile in a room the
 * hero has not entered yet either. The walk from the hero uses the same rules as the
 * frontier search, so a sword dropped inside a sealed pocket does not keep the hero
 * sweeping for ever, and tiles the pickup logic already gave up on are skipped.
 */
bool LootLeft(const Player &player)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static int32_t searchId = 0;
	searchId++;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	seen[index(player.position.tile)] = searchId;
	size_t head = 0;
	size_t tail = 0;
	queue[tail++] = player.position.tile;

	while (head < tail) {
		const Point tile = queue[head++];
		// A pile lying on the town portal pad or on the arena staircase landing can never be
		// picked up: the first step onto the tile warps the hero off the floor. It still kept
		// this search true - one portal scroll on the pad at (29,46) held the descent for ever
		// while the bot paced an empty hall with the way down already open above it.
		if (IsTownPortalTile(tile) || ArenaStairsTile(tile))
			continue;
		if (!IsBlocked(tile) && dItem[tile.x][tile.y] != 0) {
			const int itemIndex = dItem[tile.x][tile.y] - 1;
			// Not every pile is loot. Junk the bot refuses, and gear the pack has no hole for,
			// kept this search true while the hero stood on a cleared hall with the way down
			// already open: twenty thousand ticks of "descent held, loot still on the floor".
			// Ask the pickup's own question - wanted, and able to fit - instead of "any item".
			if (itemIndex >= 0 && itemIndex < MAXITEMS && CanTakeLootItem(player, Items[itemIndex]))
				return true;
		}
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || seen[index(next)] == searchId)
				continue;
			// Loot behind a barrel is reachable: the route smashes the barrel on the way.
			if (!PosOkPlayer(player, next) && !IsBarrelBlocker(next))
				continue;
			if (!devilution::CanStep(tile, next))
				continue;
			seen[index(next)] = searchId;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	return false;
}

/** @brief Leave one pile alone for a while; the slot index it used is worthless on its own. */
void IgnorePickup(int index, Point at)
{
	pickupIgnored = index;
	pickupIgnoredAt = at;
	pickupIgnoreUntil = ticks + PickupForgetTicks;
	pickupTarget = -1;
}

} // namespace devilution::bot
