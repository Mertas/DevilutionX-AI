#include "bot.h"
#include "bot/trace.h"
#include "bot/loot.h"
#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/state.h"
#include "bot/gear.h"
#include "bot/nav.h"
#include "bot/shops.h"
#include "bot/stash.h"
#include "bot/town.h"
#include "bot/strategy.h"

#include <SDL.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include "automap.h"
#include "diablo.h"
#include "engine/direction.hpp"
#include "engine/path.h"
#include "engine/point.hpp"
#include "engine/random.hpp"
#include "gamemenu.h"
#include "menu.h"
#include "inv.h"
#include "itemdat.h"
#include "items.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "loadsave.h"
#include "missiles.h"
#include "monster.h"
#include "objects.h"
#include "pfile.h"
#include "player.h"
#include "portal.h"
#include "qol/stash.h"
#include "quests.h"
#include "spelldat.h"
#include "stores.h"
#include "towners.h"
#include "utils/log.hpp"

// =============================================================================
// Contents (search for the "=====" banners)
//
//   signals and tracing ..... IsEnabled, Trace, TraceFmt, NoteOrder
//   exploration ............. seen/visited/blocked maps and the frontier search
//   movement ................ steps, doors, barrels, wall following, path finding
//   objects and loot ........ what is worth opening, smashing or picking up
//   auto-play aids .......... potions, scrolls, books, gear, stats, stash
//   strategy learning ....... the per-level strategy weights the bot keeps between runs
//   town .................... the spending order, the shop state machine
//   level transitions ....... stairs, descents, town trips, the checkpoint saves
//   diagnostics ............. trace lines and the automap dump
//   tick .................... the per-tick pipeline and its phases
// =============================================================================

namespace devilution {

// The shops wrap StoreAutoPlace/PlayerCanAfford in an anonymous namespace (stores.cpp:54-2089),
// so they have no external linkage and cannot be called from the bot. Trade straight against
// the vendors' tables and ask the inventory layer itself instead: CanFitItemInInventory before
// a purchase, AutoPlaceItemInInventory to land the item, gold compared by hand.

namespace {
using bot::IsEnabled;
using bot::Trace;
using bot::TraceFmt;
using bot::SellPrice;
using bot::IsBusy;
using bot::IsTownPortalTile;
using bot::TownPortalOnThisFloor;
using bot::ticks;
using bot::MaxDungeonLevel;
using bot::ArmCount;
using bot::EpochTicks;
using bot::deaths;
using bot::armStats;
using bot::memoryLoaded;
using bot::currentArm;
using bot::epochsScored;
using bot::epochExperience;
using bot::epochGold;
using bot::epochStartHp;
using bot::epochDeaths;
using bot::epochStartTick;
using bot::ArmStat;
using bot::MemoryPath;
using bot::LoadMemory;
using bot::SaveMemory;
using bot::ChooseArm;
using bot::ResetEpoch;
using bot::ScoreEpoch;
using bot::HasStashableItem;
using bot::MakeStashRoom;
using bot::DepositToStash;
using bot::WithdrawGoldFromStash;
using bot::StashGoldReserve;
using bot::StashWithdrawTarget;
using bot::gearSaleWanted;
using bot::ShopTask;
using bot::ShopVisit;
using bot::shop;
using bot::BeginShopTask;
using bot::FinishShopVisit;
using bot::ChooseShopGoal;
using bot::WalkToCounter;
using bot::ShopStep;
using bot::TownStop;
using bot::townStop;
using bot::PickTownTask;
using bot::wantTown;
using bot::wantDescend;
using bot::townStartTick;
using bot::savedLevel;
using bot::StepTowards;
using bot::StairErrand;
using bot::ForceDescend;
using bot::Descend;


using bot::ShopVendorMenuStep;
using bot::ShopHealerMenuStep;
using bot::BodySlotForListIndex;
using bot::ShopConfirmStep;
using bot::ShopIdentifyListStep;
using bot::ShopRepairListStep;
using bot::ShopSellListStep;
using bot::ShopPotionsRackStep;
using bot::ShopHealerRackStep;
using bot::ShopUpgradeRackStep;
using bot::TownerTile;
using bot::ShopVisitLimit;
using bot::ShopRetryDelay;
using bot::ShopKeyDelay;
using bot::IdentifyCost;
using bot::GoldReserve;
using bot::AllDirections;
using bot::wantsMove;
using bot::PathTo;
using bot::ReachableTo;
using bot::StockBelt;
using bot::WearBestGear;
using bot::packFull;
using bot::townSoldOut;
using bot::townPotionsDone;
using bot::townUpgradeDone;
using bot::townHealDone;
using bot::townIdentifyDone;
using bot::townSellMiscDone;
using bot::townRepairDone;
using bot::townStashDone;
using bot::shopRetryTick;
using bot::healFailedTick;
using bot::restockFailedTick;
using bot::PortalScrollsWanted;
using bot::CountPortalScrolls;
using bot::IsJunk;
using bot::IsMiscJunk;
using bot::HasMiscJunk;
using bot::WantsLootItem;
using bot::FindJunk;
using bot::JunkValue;
using bot::HasUpgrade;
using bot::HasRepairNeeded;
using bot::FindSupply;
using bot::IsUnarmed;
using bot::GearScore;
using bot::WornScoreFor;
using bot::WornValueFor;
using bot::TargetSlotFor;
using bot::monsterIgnoreUntil;
using bot::monsterUnhittableUntil;
using bot::activeMonsterFlag;
using bot::IsMonsterUnhittable;
using bot::MarkUnhittable;
using bot::IsMonsterIgnored;
using bot::IgnoreMonster;
using bot::FreeInventoryCells;
using bot::PackPotionCount;
using bot::CountHealingPotions;
using bot::CountIdentifyScrolls;
using bot::FindUnidentifiedToIdentify;
using bot::HasUnidentifiedWorn;
using bot::SmithWouldBuy;

/** @brief Defined below; declared early so the exploration search can skip stairs. */
bool IsLevelTrigger(Point position);

/** @brief How far the bot is willing to walk to reach a monster. */
constexpr int AttackRadius = 40;

/** @brief A monster this close breaks whatever route the hero is walking. */
constexpr int ThreatInterruptRadius = 8;

/** @brief Ticks without movement before the current target is considered blocked. */
constexpr int StallLimit = 40;

/**
 * @brief Fallback: leave a level the bot has been unable to finish for this long.
 *
 * Only a last resort now that the stairs wait for a swept floor. At the K=1 pace (~100
 * ticks/s) this is about five minutes, enough for a full sweep plus the fights on the way;
 * the old seventy-two seconds cut most floors in half.
 */
constexpr int LevelLimit = 12000;

/** @brief Deepest Diablo level; below it the bot keeps going down, at it the dungeon wraps. */
/** @brief Depth this run is aiming for: normal mode stops here, goes home and idles. */
constexpr int TargetDungeonLevel = 10;
/** @brief Set once the target depth has been reached, so the bot does not dive past it. */
bool goalReached = false;

/** @brief Ticks in one learning epoch: the strategy picked for the epoch is scored at its end. */

/** @brief Strategies the bot learns between: hunt, explore, rush the stairs. */

/** @brief Percent of epochs spent on a random strategy instead of the best known one. */
constexpr int ExplorePercent = 20;

/**
 * @brief Direction -> walkpath code.
 *
 * Player::walkpath stores the WALK_* codes from player.h, which are ordered
 * differently from Direction, so the two cannot be cast into each other.
 */
constexpr std::array<int8_t, 8> WalkCode { WALK_S, WALK_SW, WALK_W, WALK_NW, WALK_N, WALK_NE, WALK_E, WALK_SE };


int quietTicks = 0;
int levelTicks = 0;
int stallTicks = 0;
int lastLevel = -1;
/** @brief Hero level last seen, so a level-up is noticed and reported. */

/// Floor whose cleared sweep already earned a walk to town.
int sweptTripLevel = -1;
int lastPlayerLevel = -1;
/** @brief Hero level last seen, so a level-up is noticed and reported. */

/**
 * @brief True when the engine itself considers the monster dead.
 *
 * Monster hit points are fixed point with 6 fractional bits: the engine's own attack code
 * stops when `hitPoints >> 6 <= 0`, so a monster with 1..63 points is already dead for it.
 * The bot used `hitPoints <= 0` and kept targeting those corpses - the "swings at empty
 * floor with no monsters nearby" (the game no longer draws them, the bot still counts them).
 */
bool IsMonsterDead(const Monster &monster)
{
	if (monster.isInvalid)
		return true;
	if ((monster.hitPoints >> 6) <= 0)
		return true;
	return monster.mode == MonsterMode::Death;
}

/** @brief The Butcher and Leoric (Skeleton King) are off-limits until the hero is level 10. */
bool IsForbiddenUnique(const Monster &monster)
{
	return monster.uniqueType == UniqueMonsterType::Butcher || monster.uniqueType == UniqueMonsterType::SkeletonKing;
}
/** @brief Tick the descent was first blocked by nearby monsters (-1 = not blocked). */
int descentHeldSince = -1;
bool holdReported = false;
/** @brief Tick the floor first counted as swept (no frontier, no loot left), -1 if not. */
int sweptSince = -1;
int attackedMonster = -1;
/** @brief Chase-progress bookkeeping: the chased monster, its best distance, and when that improved. */
int chaseProgressMonster = -1;
int chaseBestDistance = 1 << 20;
int chaseProgressTick = 0;
/** @brief How long a chase may fail to close before the monster is left alone for a while. */
constexpr int ChaseProgressTicks = 600;
/**
 * @brief "Not getting anywhere" watchdog.
 *
 * Coverage, blows landed and useful actions are the three ways progress shows on a floor.
 * When none of them moves for a while and the hero has not left a small area, the spot is a
 * trap - a monster that cannot be closed with, a corner the planner cannot leave, a doorway
 * dance - and waiting for the floor timer just circles for twenty minutes. The trap is broken
 * by ignoring every nearby monster and crawling out along a wall.
 */
constexpr int ConfineTicks = 1000;
Point progressAnchor { -1, -1 };
int progressAnchorTick = 0;
int progressCover = -1;
int progressAttacks = 0;
int progressUseful = 0;
int usefulActions = 0;
/** @brief Air-swing watchdog window: the miss counter and when the window opened. */
int airWatchBase = 0;
int airWatchTick = 0;
/**
 * @brief Direction the hero actually moved last tick, and the monster that walk served.
 *
 * Two routes of equal length round a wall flip their first step every time the hero
 * changes tile: the plan is rebuilt from the new tile, the tie breaks the other way, and
 * the hero paces between two tiles in front of a door while every progress counter says
 * she is walking. Re-issuing the step she already took breaks that loop.
 */
Direction lastMovedDir = Direction::NoDirection;
int chaseTarget = -1;
/**
 * @brief Last few tiles the hero entered, and how often that was a two-tile ping-pong.
 *
 * The bot used to pace A -> B -> A -> B in a doorway while every progress counter looked
 * healthy: the route was re-planned from the new tile, the tie broke the other way, and the
 * hero stepped back. Spotting that pattern early is cheaper than the 40-visit circling
 * counter, which only fires after the floor has been circled for a long time.
 */
std::array<Point, 5> bounceTrail {};
int bounceTrailCount = 0;
int bounceHits = 0;

/** @brief How long one wall-follow run lasts before the trail is forgotten. */
constexpr int WallFollowRunTicks = 900;
/** @brief Tiles one wall-follow run remembers before it starts over. */
constexpr int WallFollowSteps = 400;
/** @brief Heading of the current wall-follow crawl, the tiles it walked, and when to reset. */
Direction wallHeading = Direction::NoDirection;
int wallFollowUntil = 0;
int wallTrailCount = 0;
std::array<uint8_t, MAXDUNX * MAXDUNY> wallTrail {};
/** @brief What the bot last ordered, so a trace slice shows the goal, not just the walk. */
const char *orderKind = "idle";
Point orderAt = { -1, -1 };
/** @brief Human-readable reason for the current order (stairs, goal reached, errand...). */
const char *lastOrderWhy = "start";
int stepsTaken = 0;
Point stillPosition = { -1, -1 };
int stillSinceTick = 0;
/**
 * @brief Tile the hero keeps trying to leave while the walk animation runs, and for how long.
 *
 * A step refused by something that moved onto the next tile leaves the hero repeating the
 * walk animation without ever changing tiles. The bot's own stall counter only advances
 * when it orders a move this tick, and the chase branch returns before that while a monster
 * is in sight, so this counter is the one that notices the frozen walk.
 */
Point walkStuckPosition = { -1, -1 };
int walkStuckTicks = 0;
constexpr int WalkStuckLimit = 40;
int animFrozenFrame = -1;
int animFrozenCounter = -1;
int animFrozenSinceTick = 0;
/** @brief Heartbeat at which a level change was first seen pending (0 = none). */
int stallNewLvlHeartbeat = 0;
int stepsRefused = 0;
int attacksMade = 0;
/**
 * @brief Swings that actually drained the monster they were aimed at.
 *
 * "The hero hits into nowhere" is measurable: remember the target's hit points when
 * the swing is ordered and look again a few ticks later. If the number never moved, the
 * blow went into empty floor: the monster had already stepped off the facing tile.
 */
int swingTarget = -1;
int swingHitsBefore = 0;
int swingAtTick = 0;
int swingsLanded = 0;
int swingsIntoAir = 0;
int descents = 0;
/** @brief How often each tile was entered on the current floor, to notice circling. */
std::array<uint16_t, MAXDUNX * MAXDUNY> tileVisits {};
Point lastLoopPosition {-1, -1};
Point circlingPosition {-1, -1};
int circlingUntilTick = 0;
constexpr uint16_t VisitLimit = 40;
constexpr int CircleBreakTicks = 300;
/**
 * @brief Pending floor change, carried out on foot.
 *
 * The bot does not call StartNewLvl() to travel any more: an order marks the goal,
 * Tick() walks the hero to the staircase and the engine fires its own trigger.
 */
int stairOrderTick = 0;     // last tick the hero got closer to the stairs
int stairIssuedTick = 0;    // tick the walk order was given: hard safety cap
int stairBestDist = 1 << 20; // closest the hero has been to the stairs since the order
Point stairGoal {};         // the tile the current stair route leads to
const char *townReason = "";
Direction wanderDir = Direction::NoDirection;
/**
 * @brief The frontier tile the crawl is currently heading for.
 *
 * Picking the nearest unvisited tile on every single tick looked like random
 * walking: the nearest tile changes with each step, so the hero turned back
 * halfway through a room and crossed ground it had already covered. One goal is
 * held until it is reached, and only then is the next nearest frontier taken.
 */
Point exploreGoal {-1, -1};
int exploreGoalTries = 0;
int exploreGoalSince = 0;
constexpr int ExploreGoalTicks = 600;   // ticks one frontier may hold the crawl
constexpr int ExploreGoalTriesLimit = 3;
Point lastPosition {};
/** Loot that cannot be reached (behind a wall, under a counter) must not freeze the bot. */
int pickupTarget = -1;
int pickupSince = 0;
Point pickupFrom {};
int pickupIgnored = -1;
/**
 * @brief Tile of the pile the bot gave up on.
 *
 * Item slots are recycled the moment a pile is taken, so an index alone can point at a
 * different item a tick later. The position keeps the "leave this pile alone" decision
 * attached to the pile itself.
 */
Point pickupIgnoredAt { -1, -1 };
int pickupIgnoreUntil = 0;
constexpr int PickupStuckTicks = 80;
constexpr int PickupForgetTicks = 900;
/**
 * @brief Ticks during which no pickup is attempted because the pack cannot take one.
 *
 * A pile the pack has no room for stays on the floor, and a per-pile ignore was not enough:
 * with two such piles on one floor the bot forgot the first when it gave up on the second
 * and re-tried them in a loop ("no room in the pack" twice a second). The condition is the
 * pack, not the pile, so the whole pickup step waits.
 */
int pickupNoRoomUntil = 0;
/** @brief True while loot is being left behind for lack of pack space: earns a town trip. */
/** Door that keeps being operated without opening, and the tile to avoid for a while. */
/** Container the bot could not reach, and how long to leave it alone. */
Point containerIgnored {};
int containerIgnoreUntil = 0;
/** @brief Same object operated repeatedly without it reacting (a rack/body with no handler). */
Point operateAttempted {};
int operateAttempts = 0;
constexpr int OperateAttemptLimit = 3;
/** @brief Deaths survived in this run (the endless bot gets back up and keeps going). */
/** @brief Full descents from level 16 back to level 1. */
int laps = 0;
/** @brief Set once the demo summary is written; the bot stops touching the player. */
bool demoFinished = false;
int heartbeat = 0;
int levelStartTick = 0;
int lastCombatTick = 0;
int stairsGuard = 0;
/** Number of ticks a pending action has stayed unresolved without moving the player. */
int actionGuardTicks = 0;
Point actionGuardPosition;
/** @brief Animation the engine never finishes (stalled chop, walk into a corner), and for how long. */
int pmodeGuardTicks = 0;
Point pmodeGuardPosition {};
/** @brief Adjacent monster whose attacks never land, and the hit points the fight started with. */
int loopMonster = -1;
int loopMonsterHits = 0;
int loopSince = 0;
/** Ticks of standing still inside one animation before the bot breaks it off. */
constexpr int PModeGuardTicks = 480;
constexpr int StillLimit = 400;         // ticks standing on one tile with a walk order pending
constexpr int NewLvlGrace = 600;        // heartbeats a level change may stay unanswered
/** Ticks of hammering one adjacent monster without a single hit point lost. */
constexpr int AttackLoopTicks = 240;
/**
 * @brief Ticks without any experience before the floor is written off.
 *
 * Experience only comes from kills: a couple of minutes of a flat counter is the loop the
 * player sees (circling, fighting nothing that dies, a stuck shop errand). At the bot's pace
 * this is roughly two minutes.
 */
constexpr int XpStallTicks = 6000;

// ===== Strategy learning =====
/** @brief Tiles the bot has already walked over on the current level. */
std::array<uint8_t, MAXDUNX * MAXDUNY> visitedMap {};

// ===== Exploration =====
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

/**
 * @brief Frontier the bot has already failed to route to on this floor.
 *
 * Without this the nearest unvisited tile keeps being the same unreachable pocket
 * (a sealed room, a door with no key): every tick the search hands it out again,
 * the route fails again and the hero wanders off in a new direction. Marking the
 * failure keeps the floor crawl moving forward.
 */
std::array<uint8_t, MAXDUNX * MAXDUNY> blockedMap {};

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

/**
 * @brief Nearest tile the bot has never walked on, found by breadth-first search.
 *
 * "Prefer an unvisited neighbour" alone got stuck pacing between two tiles once
 * every neighbour had been marked. A breadth-first search over walkable tiles
 * always heads for the closest frontier, so exploration cannot loop in place.
 * The frontier tile itself is returned so the engine pathfinder can take the
 * whole route in one go instead of one hand-checked step per tick.
 */
/** @brief True when the tile may be entered only after a barrel/urn/pod is smashed. */
bool IsBarrelBlocker(Point position);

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

// ===== Signals and tracing =====
/**
 * @brief Stamp the order the bot just gave, and trace a change of it.
 *
 * A slice of the trace then shows which goal the hero was walking for, which is what a
 * ping-pong hides. A change of *kind* is always worth a line; the same kind moving from tile
 * to tile (a chase, an attack) is logged at most twice a second, because one "act chase" line
 * per step buried everything else.
 */
void NoteOrder(const char *kind, Point at = { -1, -1 })
{
	static char lastKind[32] = "";
	static Point lastAt { -1, -1 };
	static int lastActLogTick = -1000;
	if (std::strcmp(lastKind, kind) != 0 || lastAt != at) {
		if (std::strcmp(lastKind, kind) != 0 || ticks - lastActLogTick > 120) {
			TraceFmt("bot: act %s at (%d,%d) why=%s", kind, at.x, at.y, lastOrderWhy);
			lastActLogTick = ticks;
		}
		std::snprintf(lastKind, sizeof(lastKind), "%s", kind);
		lastAt = at;
	}
	orderKind = kind;
	orderAt = at;
}

// ===== Movement =====
/**
 * @brief True for tiles that change the dungeon level (stairs, portals).
 *
 * The engine fires these triggers the moment a standing player is on the tile,
 * so a bot that wanders over them bounces between two floors. Descending is
 * done explicitly with StartNewLvl(), never by walking onto a trigger.
 */
bool IsLevelTrigger(Point position)
{
	if (IsTownPortalTile(position))
		return true;
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position != position)
			continue;
		if (trigs[i]._tmsg == WM_DIABNEXTLVL || trigs[i]._tmsg == WM_DIABPREVLVL || trigs[i]._tmsg == WM_DIABRTNLVL)
			return true;
	}
	return false;
}

/**
 * @brief A staircase the current order did not ask for.
 *
 * The engine fires a level trigger the instant the hero stands on it, so a route that
 * merely crosses a staircase drops the hero on another floor in the middle of an errand.
 * That is how the hero climbed 2 -> 1 while it was still looking for the way down, and
 * then walked straight back: a loop that never fights a thing.
 */
bool IsUnwantedStair(Point position)
{
	if (IsTownPortalTile(position))
		return !wantTown;       // the fast way home when the trip home is wanted
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position != position)
			continue;
		const int message = trigs[i]._tmsg;
		if (message != WM_DIABNEXTLVL && message != WM_DIABPREVLVL && message != WM_DIABRTNLVL)
			continue;
		if (message == WM_DIABNEXTLVL && wantDescend)
			return false;
		if (message != WM_DIABNEXTLVL && wantTown)
			return false;
		return true;
	}
	return false;
}

/**
 * @brief Mirrors PlrDirOK() from player.cpp, which gates every walk step.
 *
 * PosOkPlayer() rejects walls, other players and live monsters, so the bot never
 * steps into a monster - it stops next to it and attacks instead.
 */
bool CanStep(const Player &player, Direction dir)
{
	const Point from = player.position.tile;
	const Point next = from + dir;
	if (!InDungeonBounds(next))
		return false;
	if (IsLevelTrigger(next) && !(wantTown && IsTownPortalTile(next)))
		return false;
	if (!PosOkPlayer(player, next))
		return false;
	// An east/west step is diagonal in the isometric projection: its corner must be free too.
	if (dir == Direction::East && IsTileSolid(from + Direction::SouthEast))
		return false;
	if (dir == Direction::West && IsTileSolid(from + Direction::SouthWest))
		return false;
	return true;
}

/**
 * @brief True when a melee blow from the hero can actually land on @p target.
 *
 * Adjacent by coordinates is not the same as hittable: a monster in the room behind a wall
 * can be one tile away diagonally, and the hero then swings into the wall while the player
 * sees no monster at all ("swinging at air with no monsters nearby"). This applies the
 * engine's corner rule for the attack direction (the destination tile is occupied by the
 * monster itself, so only the corner geometry matters).
 */
bool CanMeleeAttack(const Player &player, Point target)
{
	const Point from = player.position.tile;
	const Direction dir = GetDirection(from, target);
	if (dir == Direction::NoDirection || from + dir != target)
		return false;
	if (dir == Direction::East && IsTileSolid(from + Direction::SouthEast))
		return false;
	if (dir == Direction::West && IsTileSolid(from + Direction::SouthWest))
		return false;
	return true;
}

/**
 * @brief Door state value used by the engine (objects.cpp DOOR_CLOSED).
 *
 * A door's _oSolidFlag never changes: every door is "solid" in the object table even
 * while it stands open. The state lives in _oVar4, and only a closed door is worth an
 * operate order. Pressing "operate" on an open door closes it again, which is how the
 * bot ended up toggling a doorway shut against a monster and then reporting that the
 * door would not open.
 */
constexpr int8_t DoorClosed = 0;

/** @brief The index of the shut door on @p position, -1 when there is none. */
// ===== Objects and doors =====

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

/** @brief True when the tile may be entered only after its barrel is smashed. */
bool IsBarrelBlocker(Point position)
{
	int index = -1;
	return GetBarrelIndex(position, index);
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

/** @brief Start one step in @p dir: the engine animates it from player.walkpath. */
void BeginStep(Player &player, Direction dir, Point goal = Point { -1, -1 })
{
	// One tile per order makes the hero stand for a frame between tiles: the walk
	// animation starts over from its first frame and the sprite visibly jerks on every
	// step. Hand the engine a short run of straight steps instead
	// continuous walk, exactly like a click down a corridor.
	size_t length = 0;
	player.walkpath[length++] = WalkCode[static_cast<size_t>(dir)];
	Point tile = player.position.tile + dir;
	int distance = (goal.x < 0) ? 0 : tile.WalkingDistance(goal);
	while (goal.x >= 0 && length < 4) {
		const Point next = tile + dir;
		if (!InDungeonBounds(next) || IsUnwantedStair(next) || !PosOkPlayer(player, next))
			break;
		const int nextDistance = next.WalkingDistance(goal);
		if (nextDistance >= distance)
			break;              // a straight run must keep closing on the goal
		player.walkpath[length++] = WalkCode[static_cast<size_t>(dir)];
		tile = next;
		distance = nextDistance;
	}
	player.walkpath[length] = WALK_NONE;
	player.destAction = ACTION_NONE;
	wantsMove = true;
	stepsTaken += static_cast<int>(length);
}

/** @brief Start a fresh wall-follow run: forget the old heading and trail. */
void BeginWallFollow()
{
	wallTrail.fill(0);
	wallTrailCount = 0;
	wallHeading = Direction::NoDirection;
	wallFollowUntil = ticks + WallFollowRunTicks;
}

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

/** @brief Door operated a moment ago: operating it again would close it. */
/** @brief Tile of that door: the hero walks into it instead of re-planning around it. */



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
	case OBJ_SIGNCHEST:
	case OBJ_SARC:
	case OBJ_L5SARC:
	case OBJ_BOOKCASEL:
	case OBJ_BOOKCASER:
	// No corpse objects here. Operating a body looks exactly like swinging at a corpse and
	// the engine has several body-like objects whose handlers do nothing; the few coins in
	// them are not worth the "trying to kill a corpse" confusion.
	case OBJ_ARMORSTAND:
	case OBJ_WARARMOR:
	// OBJ_WEAPRACK has no OperateObject case in the engine: operating it does nothing, so
	// the bot swung at the same rack for ever. Only the racks the engine handles are listed.
	case OBJ_WEAPONRACK:
	case OBJ_WARWEAP:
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
		if (standDistance == std::numeric_limits<int>::max())
			continue;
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
		if (IsBlocked(object.position))
			continue;                   // already written off: no route to it
		const int distance = player.position.tile.WalkingDistance(object.position);
		if (distance >= bestDistance)
			continue;
		bestDistance = distance;
		barrel = object.position;
		found = true;
	}
	return found;
}

int lastDoorIndex = -1;
int doorAttempts = 0;
Point doorIgnored {};
int doorIgnoreUntil = 0;
int lastOpenedDoorIndex = -1;
int lastOpenedDoorTick = 0;
Point lastOpenedDoorTile {};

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
		if (IsBlocked(object.position))
			continue;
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
	TraceFmt("bot: opening door at (%d,%d)", position.x, position.y);
	return true;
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

/** @brief Inverse of WalkCode: which direction a walkpath entry steps in. */
Direction DirectionForWalkCode(int8_t code)
{
	for (size_t i = 0; i < WalkCode.size(); i++) {
		if (WalkCode[i] == code)
			return AllDirections[i];
	}
	return Direction::NoDirection;
}

/**
 * @brief Reject a route that steps on a staircase the bot has not ordered.
 *
 * Clearing the walkpath here lets PathTo fall through to its breadth-first fallback,
 * which knows to route around staircases.
 * @return true when the route was dropped.
 */
bool PathBlockedByStair(Player &player)
{
	Point tile = player.position.future;
	for (const int8_t code : player.walkpath) {
		if (code == WALK_NONE)
			break;
		tile += DirectionForWalkCode(code);
		if (IsUnwantedStair(tile)) {
			std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
			return true;
		}
	}
	return false;
}

/**
 * @brief Shortest route over walkable tiles, handed out as a waypoint a few steps ahead.
 *
 * The engine pathfinder gives up once the goal lies beyond its node budget, and the
 * greedy step below is blind: it only walks to strictly nearer tiles, so a staircase
 * behind a wall (enter the room from the other side) looked unreachable and the bot
 * counted hundreds of refused steps. A breadth-first search over the whole map always
 * knows the way, and the engine then only has to cover a short leg to the waypoint.
 */
Point FloodWaypoint(Player &player, Point target, int steps)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static std::array<Point, MAXDUNX * MAXDUNY> prev {};
	static int32_t searchId = 0;
	searchId++;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	const Point start = player.position.future;
	if (!InDungeonBounds(start) || !InDungeonBounds(target))
		return { -1, -1 };

	seen[index(start)] = searchId;
	prev[index(start)] = start;
	queue[0] = start;
	size_t head = 0;
	size_t tail = 1;
	Point reached { -1, -1 };
	while (head < tail) {
		const Point tile = queue[head++];
		if (tile == target || tile.WalkingDistance(target) <= 1) {
			reached = tile;
			break;
		}
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || seen[index(next)] == searchId)
				continue;
			// A shut door is passable for the search: the walkpath is cut at the first
			// closed door below, so the hero opens it before walking through. Refusing
			// doors here made every room behind a shut door look unreachable.
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			// An unbroken barrel can be smashed, so the ground behind it is not sealed.
			const bool barrel = IsBarrelBlocker(next);
			// The goal itself may be a staircase tile an object sits on, so let the
			// search enter it even when the engine refuses to stand there.
			if (!door && !barrel && !PosOkPlayer(player, next) && next != target)
				continue;
			if (IsUnwantedStair(next))
				continue;
			seen[index(next)] = searchId;
			prev[index(next)] = tile;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	if (reached.x < 0)
		return { -1, -1 };

	Point chain[128];
	int length = 0;
	for (Point tile = reached; tile != start && length < 128; tile = prev[index(tile)])
		chain[length++] = tile;
	if (length == 0)
		return { -1, -1 };
	const int pick = std::min(length, steps) - 1;
	const Point waypoint = chain[length - 1 - pick];
	return waypoint == start ? Point { -1, -1 } : waypoint;
}


/**
 * @brief Breadth-first route over the whole level, written straight into the walkpath.
 *
 * The engine pathfinder gives up beyond its node budget and happily cuts wall corners, so
 * the bot searches the level itself: every reachable tile is considered, a diagonal step
 * needs both of its corner tiles free, and a staircase the bot did not order is skipped.
 */
bool RouteTo(Player &player, Point goal)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> prev;
	static std::array<uint32_t, MAXDUNX * MAXDUNY> visited;
	static std::array<Point, MAXDUNX * MAXDUNY> queue;
	static uint32_t stamp = 0;

	const Point start = player.position.tile;
	if (!InDungeonBounds(start) || !InDungeonBounds(goal) || start == goal)
		return false;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	++stamp;
	size_t head = 0;
	size_t tail = 0;
	queue[tail++] = start;
	visited[index(start)] = stamp;
	prev[index(start)] = -1;

	bool found = false;
	while (head < tail && !found) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || visited[index(next)] == stamp)
				continue;
			if (IsUnwantedStair(next))
				continue;
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			// A shut door counts as floor for the search. Cutting it out here meant every
			// room in the dungeon sat behind a closed door the router refused to cross, so
			// far staircases and vendors came back "no route" while they were plainly
			// walkable. The walkpath build below stops at the first shut door, and the door
			// handler opens it, so the route is still walked panel by panel.
			(void)doorIndex;
			if (!door && !IsBarrelBlocker(next) && next != goal && !PosOkPlayer(player, next))
				continue;
			// A diagonal step cuts its corner when either side tile is solid; the engine
			// refuses such a step, and the hero only bumps the wall trying to take it.
			if (!devilution::CanStep(tile, next))
				continue;
			visited[index(next)] = stamp;
			prev[index(next)] = static_cast<int32_t>(index(tile));
			queue[tail++] = next;
			if (next == goal) {
				found = true;
				break;
			}
		}
	}
	if (!found)
		return false;

	// The whole route, goal first. It used to be cut at MaxPathLength entries, which meant
	// the chain stopped near the goal and never reached the hero: the code below then
	// joined the hero straight to a tile twenty-odd steps away and walked a fabricated
	// first leg followed by the last few steps of the real route. Any errand further than
	// 25 tiles (most stairs, most vendors) was routed that way.
	static std::array<Point, MAXDUNX * MAXDUNY> chain {};
	int length = 0;
	for (int32_t at = static_cast<int32_t>(index(goal)); at >= 0; at = prev[static_cast<size_t>(at)]) {
		chain[length++] = Point { at % MAXDUNX, at / MAXDUNX };
		if (at == static_cast<int32_t>(index(start)) || length >= static_cast<int>(chain.size()))
			break;
	}
	if (length < 2 || chain[length - 1] != start)
		return false;

	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	Point from = start;
	int count = 0;
	// Keep the steps nearest the hero: the walkpath is walked from this end, so a long
	// route is walked in legs of MaxPathLength-1 steps instead of losing its beginning.
	const int lastStep = std::max(0, (length - 1) - (static_cast<int>(MaxPathLength) - 1));
	for (int i = length - 2; i >= lastStep && count < static_cast<int>(MaxPathLength) - 1; i--) {
		const Direction dir = GetDirection(from, chain[i]);
		if (dir == Direction::NoDirection)
			break;
		player.walkpath[count++] = WalkCode[static_cast<size_t>(dir)];
		from = chain[i];
	}
	player.walkpath[count] = WALK_NONE;
	return count > 0;
}

/**
 * @brief Build the whole route and hand it to the walk code.
 *
 * The engine pathfinder treats a closed door as open floor (PosOkPlayer knows walls,
 * monsters and players, but not objects), so the route is cut at the first door and
 * the bot operates that door instead of bumping into it.
 */
// ===== Routing and path finding =====


/** @brief Take one step away from @p threat (used when badly hurt). */
bool StepAway(Player &player, Point threat)
{
	const Point from = player.position.tile;
	Direction best = Direction::NoDirection;
	int bestDistance = from.WalkingDistance(threat);

	for (const Direction dir : AllDirections) {
		if (!CanStep(player, dir))
			continue;
		const int distance = (from + dir).WalkingDistance(threat);
		if (distance > bestDistance) {
			best = dir;
			bestDistance = distance;
		}
	}
	if (best == Direction::NoDirection)
		return false;
	BeginStep(player, best);
	return true;
}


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

/** @brief Run for it: walk to the reachable tile that is furthest from the nearest monster.
 *  Used when the hero is badly hurt with nothing left in the belt
 *  health keeps trading blows and dies, and a death costs the whole floor. */
bool FleeStep(Player &player)
{
	const Point from = player.position.tile;
	int threat = -1;
	int threatDistance = 21;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		const int distance = from.WalkingDistance(monster.position.tile);
		if (distance < threatDistance) {
			threatDistance = distance;
			threat = i;
		}
	}
	if (threat < 0)
		return false;
	const Point danger = Monsters[threat].position.tile;
	const int stepX = from.x > danger.x ? 9 : (from.x < danger.x ? -9 : 0);
	const int stepY = from.y > danger.y ? 9 : (from.y < danger.y ? -9 : 0);
	const Point corner {
		std::clamp(from.x + stepX, 1, MAXDUNX - 2),
		std::clamp(from.y + stepY, 1, MAXDUNY - 2),
	};
	// The far corner itself is usually a wall: widen the search until a tile is both
	// walkable and clearly further from the monster than where the hero stands now.
	for (int ring = 0; ring <= 10; ring++) {
		for (int dy = -ring; dy <= ring; dy++) {
			for (int dx = -ring; dx <= ring; dx++) {
				if (std::max(std::abs(dx), std::abs(dy)) != ring)
					continue;
				const Point tile { corner.x + dx, corner.y + dy };
				if (tile.x <= 0 || tile.y <= 0 || tile.x >= MAXDUNX - 1 || tile.y >= MAXDUNY - 1)
					continue;
				if (tile.WalkingDistance(danger) <= threatDistance + 3)
					continue;
				if (PathTo(player, tile, false))
					return true;
			}
		}
	}
	return false;
}

/** @brief Walk up to a chest or a sarcophagus and open it, like a player clicking on it. */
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
	if (FindLootableObject(player, 200, objectPos, standOn)) {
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
	if (FindBarrelToSmash(player, 200, barrel)) {
		if (PathTo(player, barrel, true))
			return true;
		MarkBlocked(barrel);
		return false;
	}
	return false;
}

/** @brief Monsters that are a threat right now: awake and hunting, or close enough to bite. */
/** @brief True when the hero can walk from where she stands to @p target.
 *
 * Reads like the frontier search: the same walk rules, the same blocked book, so a sleeper
 * shut inside a pocket is not counted as a chase any more than it is counted as unexplored.
 */
bool WalkReachable(const Player &player, Point target)
{
	static std::array<int32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static int32_t stamp = 0;
	stamp++;
	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	const Point start = player.position.tile;
	if (start == target)
		return true;
	seen[index(start)] = stamp;
	size_t head = 0;
	size_t tail = 0;
	queue[tail++] = start;
	while (head < tail) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next) || seen[index(next)] == stamp)
				continue;
			// The goal tile itself is usually occupied (the monster stands on it), so it can
			// never pass PosOkPlayer: reaching it still means the hero can bite.
			if (next == target)
				return true;
			// A shut door can be opened and a barrel can be smashed, so neither seals the
			// ground behind it.
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			if (!door && !IsBarrelBlocker(next) && !PosOkPlayer(player, next))
				continue;
			if (!devilution::CanStep(tile, next))
				continue;
			// Standing next to the goal is enough: a monster is attacked from an adjacent
			// tile, a chest is opened from one.
			if (next.WalkingDistance(target) <= 1)
				return true;
			seen[index(next)] = stamp;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	return false;
}

// ===== Combat helpers =====
int NearbyMonsters(const Player &player, int radius)
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		const int distance = player.position.tile.WalkingDistance(monster.position.tile);
		// A monster the pathfinder cannot reach
		// reason to stay on the floor: the hero already stopped chasing it for a while.
		if (IsMonsterIgnored(i) && distance > 2)
			continue;
		// A neighbour dozing behind the next wall is not a chase: only a monster that has
		// the hero as its target counts, plus anything near enough to bite regardless.
		const bool hunting = monster.goal == MonsterGoal::Attack && monster.enemy == MyPlayerId;
		// Hunting or not, a monster the hero cannot walk to is not a chase. These used to sit
		// behind a wall inside the radius, hold the descent for the whole timer and then trip
		// the "never made contact" escape, which cut the sweep short on floor after floor.
		if (distance <= 2) {
			count++;
		} else if (hunting && distance <= radius && WalkReachable(player, monster.position.tile)) {
			count++;
		}
	}
	return count;
}

/**
 * @brief Closest living monster within @p radius tiles, or -1.
 *
 * Used to break a walk: a hero who keeps strolling while something is charging her ends
 * up with a knife in the back and a route she never finishes. "Do not walk past monsters"
 * is a rule of the crawl, not a preference of one strategy.
 */
int ThreatWithin(const Player &player, int radius)
{
	int best = -1;
	int bestDistance = radius + 1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		const int distance = player.position.tile.WalkingDistance(monster.position.tile);
		// Sleeping neighbours behind a wall are the exploration code's business, not a
		// reason to abort a route: only a monster that has the hero as its target, or one
		// near enough to bite regardless, is worth breaking step for.
		const bool hunting = monster.goal == MonsterGoal::Attack && monster.enemy == MyPlayerId;
		if (!hunting && distance > 4)
			continue;
		if (distance < bestDistance) {
			bestDistance = distance;
			best = i;
		}
	}
	return best;
}

/** @brief How many tiles of this floor the hero has already walked: the "explored it all" score. */
int VisitedTiles()
{
	int count = 0;
	for (const uint8_t tile : visitedMap)
		count += tile != 0 ? 1 : 0;
	return count;
}

/**
 * @brief Write the explored minimap as ASCII, for debugging navigation.
 *
 * Uses the engine's own automap exploration grid (AutomapView, which is what the player sees
 * on the minimap), so the dump shows exactly what the "opened" part of the level is. Markers:
 * @ player, M monster, C container, B breakable, D closed door, S stairs down, U stairs up,
 * $ item, # wall, '.' explored floor, ' ' never seen.
 *
 * Enabled with DEVX_BOT_MAP=<path>; rewritten every 600 ticks.
 */
// ===== Diagnostics =====
void DumpAutomap(const Player &player)
{
	const char *path = std::getenv("DEVX_BOT_MAP");
	if (path == nullptr || path[0] == '\0')
		return;

	std::array<std::array<char, DMAXX + 1>, DMAXY> grid {};
	for (int my = 0; my < DMAXY; my++) {
		for (int mx = 0; mx < DMAXX; mx++) {
			if (AutomapView[mx][my] == MAP_EXP_NONE) {
				grid[my][mx] = ' ';
				continue;
			}
			const Point world { mx * 2 + 16, my * 2 + 16 };
			grid[my][mx] = IsTileSolid(world) ? '#' : '.';
		}
		grid[my][DMAXX] = '\0';
	}
	const auto put = [&](Point world, char mark) {
		const Point map { (world.x - 16) / 2, (world.y - 16) / 2 };
		if (map.x >= 0 && map.x < DMAXX && map.y >= 0 && map.y < DMAXY)
			grid[map.y][map.x] = mark;
	};

	put(player.position.tile, '@');
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (!activeMonsterFlag[i] || IsMonsterDead(Monsters[i]))
			continue;
		put(Monsters[i].position.tile, 'M');
	}
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag)
			continue;
		if (object.isDoor()) {
			if (object._oVar4 == DoorClosed)
				put(object.position, 'D');
			continue;
		}
		if (IsLootableObject(object))
			put(object.position, 'C');
		else if (object.IsBreakable() && object._oSolidFlag)
			put(object.position, 'B');
	}
	for (int i = 0; i < MAXITEMS; i++) {
		if (!Items[i].isEmpty())
			put(Items[i].position, '$');
	}
	for (int i = 0; i < numtrigs; i++) {
		const Point at = trigs[i].position;
		if (trigs[i]._tmsg == WM_DIABNEXTLVL)
			put(at, 'S');
		else if (trigs[i]._tmsg == WM_DIABPREVLVL || trigs[i]._tmsg == WM_DIABRTNLVL)
			put(at, 'U');
	}

	if (FILE *file = std::fopen(path, "w")) {
		std::fprintf(file, "level %d player (%d,%d) cov %d\n", currlevel, player.position.tile.x, player.position.tile.y, VisitedTiles());
		for (int my = 0; my < DMAXY; my++)
			std::fprintf(file, "%s\n", grid[my].data());
		std::fprintf(file, "legend: @ player M monster C container B breakable D closed door S stairs down U stairs up $ item # wall . explored ' ' unseen\n");
		std::fclose(file);
	}
}

/** @brief Heartbeat: proves Tick() still runs and shows why the bot may look idle. */
void TraceHeartbeat(const Player &player)
{
	if (heartbeat % 200 != 0)
		return;
	char line[384];
	std::snprintf(line, sizeof(line),
	    "bot: hb=%d tick=%d self=(%d,%d) level=%d plrlevel=%d active=%d pmode=%d act=%d walk0=%d frame=%d/%d tc=%d hp=%d steps=%d refused=%d attacks=%d descents=%d lvlT=%d quiet=%d cov=%d why=%s",
	    heartbeat, ticks, player.position.tile.x, player.position.tile.y, currlevel, player.plrlevel,
	    player.isOnActiveLevel() ? 1 : 0, static_cast<int>(player._pmode), static_cast<int>(player.destAction),
	    static_cast<int>(player.walkpath[0]), player.AnimInfo.currentFrame, player.AnimInfo.numberOfFrames,
	    player.AnimInfo.tickCounterOfCurrentFrame, player._pHitPoints, stepsTaken, stepsRefused, attacksMade, descents,
	    levelTicks, quietTicks, VisitedTiles(), lastOrderWhy);
	Trace(line);
}

/** @brief Write the final demo summary and ask the game loop to quit. */
void FinishDemo(const char *reason)
{
	char line[256];
	std::snprintf(line, sizeof(line),
	    "bot: demo finished (%s): level=%d descents=%d steps=%d refused=%d attacks=%d ticks=%d",
	    reason, currlevel, descents, stepsTaken, stepsRefused, attacksMade, ticks);
	Trace(line);
	demoFinished = true;
	// This MinGW build segfaults in the CRT static destructors on the way out
	// (free inside _initterm_e, exit code 139), so leave the process directly:
	// the summary is on disk and nothing in the demo needs the teardown.
	std::fflush(nullptr);
	std::_Exit(0);
}

// ===== Normal mode: a real game with saves, town trips and shops =====

/** @brief Longest town visit; a shop with nothing to offer releases the bot even if it stayed quiet. */
constexpr int TownStayMax = 6000;
/** @brief Scrolls of town portal the bot keeps in stock for the trip home. */
/** @brief Gold the bot refuses to spend, so a bad run cannot leave it broke. */
/** @brief Purse level the bot tops back up from the stash before it starts shopping. */
/**
 * @brief Cain's fee for one identification.
 *
 * AddStoreHoldId() prices every entry of his list at 100 gold - worn pieces included - and
 * that price is what he charges. A purse one gold short can identify nothing at all, so the
 * bot has to know the number instead of walking to Cain and meeting "not enough gold".
 */
/** @brief Save slot the launcher copies the dying hero's file to before a new game. */
constexpr uint32_t RestoreSaveSlot = 9;
/** @brief The supervisor's rolling copy of the last good save, used when slot 9 is stripped. */
constexpr uint32_t BackupSaveSlot = 8;
/** @brief Clean save written while the hero still wears the gear, for the restore path. */
constexpr uint32_t ArmedSaveSlot = 7;
/** @brief Ticks between automatic saves (about a minute of play at 20 fps). */
constexpr int SaveInterval = 1200;
/** @brief Deaths in a row before the hero drops the save and starts over. */
constexpr int DeathsBeforeNewGame = 3;

/** @brief The floor the bot should return to after a town break. */

/**
 * @brief Staircase tiles remembered per dungeon level.
 *
 * Re-entering a floor from town rebuilds it (monsters come back, the bot's coverage map is
 * empty), but the layout comes from the same level seed: the stairs stay exactly where they
 * were. Remembering them lets the bot walk straight back down after a town trip instead of
 * poking at walls and re-sweeping a floor it had already finished.
 */
std::array<Point, MaxDungeonLevel + 1> downStairMemory {};
std::array<Point, MaxDungeonLevel + 1> upStairMemory {};
std::array<bool, MaxDungeonLevel + 1> downStairKnown {};
std::array<bool, MaxDungeonLevel + 1> upStairKnown {};
/** @brief True right after coming back from town: head for the stairs, not for a re-sweep. */
bool skipSweepAfterTown = false;
/** @brief Set when the hero actually leaves the dungeon for town (not on the first descent). */
bool wentToTown = false;
/** @brief Whether the floor was already finished when the town trip started. */
bool townLeaveSwept = false;
/** @brief Deaths in a row since the last descent. */
int deathStreak = 0;
/** @brief Level the last death happened on (-1 = none). */
int deathLevel = -1;
/**
 * @brief Floor the bot farms after two deaths on one level, and the hero level that ends it.
 *
 * The third death on the same checkpoint makes the launcher start a new game, which throws
 * the character away. Farming the floor above (a town round trip respawns it) until a
 * level-up is the cheap way to make the next dive survivable.
 */
int grindFloor = 0;
int grindHeroLevel = 0;
/** @brief Consecutive "no progress" breakouts without any gain. */
int noProgressCount = 0;
/** @brief Tick the current town visit started on. */
/** @brief Tick of the last autosave. */
int lastSaveTick = 0;
/** @brief True when DEVX_BOT asks for a real game (hero, saves, town trips) instead of the demo. */
bool NormalMode()
{
	static const bool normal = []() {
		const char *mode = std::getenv("DEVX_BOT");
		return mode != nullptr && std::strncmp(mode, "normal", 6) == 0;
	}();
	return normal;
}

/** @brief Drink the first healing potion from the belt; the engine does the rest.
 *
 * UseInvItem() is not usable here: it bails out unless `pcurs == CURSOR_HAND`, and an
 * unattended bot never has a cursor. Belt items live in SpdList, not in InvList.
 */
bool BeltHasRoom(const Player &player);

bool DrinkHealPotion(Player &player)
{
	// A full healing or rejuvenation potion restores far more than an ordinary one, so it
	// was wasted when the hero drank it first, at sixty percent health, and then had only
	// ordinary flasks left for the fight that actually went wrong. Prefer the cheap potion
	// while the wound is ordinary, keep the strong ones for a hero who is nearly dead, and
	// still drink whatever is left rather than standing there potionless.
	auto tryDrink = [&player]() {
		const bool desperate = player._pHitPoints * 3 < player._pMaxHP;
		auto drink = [&player](int slot) {
			Item &item = player.SpdList[slot];
			const int before = player._pHitPoints;
			const bool strong = item._iMiscId == IMISC_FULLHEAL || item._iMiscId == IMISC_REJUV;
			UseItem(player, item._iMiscId, item._iSpell, slot + INVITEM_BELT_FIRST);
			player.RemoveSpdBarItem(slot);
			TraceFmt("bot: drank a %s potion, hp %d -> %d of %d", strong ? "strong" : "healing", before, player._pHitPoints, player._pMaxHP);
		};
		int fallback = -1;
		for (int slot = 0; slot < INVITEM_BELT_LAST - INVITEM_BELT_FIRST + 1; slot++) {
			const Item &item = player.SpdList[slot];
			if (item.isEmpty())
				continue;
			const bool ordinary = item._iMiscId == IMISC_HEAL;
			const bool strong = item._iMiscId == IMISC_FULLHEAL || item._iMiscId == IMISC_REJUV;
			if (!ordinary && !strong)
				continue;
			if (!player.CanUseItem(item))
				continue;
			if (desperate ? strong : ordinary) {
				drink(slot);
				return true;
			}
			if (fallback < 0)
				fallback = slot;
		}
		if (fallback >= 0) {
			drink(fallback);
			return true;
		}
		return false;
	};
	if (tryDrink())
		return true;
	// The belt is empty but the pack may still hold flasks: a human drags one up before
	// drinking it. Without this the pack filled with potions nobody ever drank, and every
	// "pack nearly full" town trip sold nothing.
	if (BeltHasRoom(player)) {
		StockBelt(player);
		if (tryDrink())
			return true;
	}
	return false;
}
/** @brief Read the first spell book in the pack: UseItem is what teaches the spell. */
bool ReadBook(Player &player)
{
	for (int slot = 0; slot < player._pNumInv; slot++) {
		Item &item = player.InvList[slot];
		if (item.isEmpty() || item._iMiscId != IMISC_BOOK)
			continue;
		if (!player.CanUseItem(item))
			continue;
		const int spell = static_cast<int>(item._iSpell);
		UseItem(player, item._iMiscId, item._iSpell, slot + INVITEM_INV_FIRST);
		player.RemoveInvItem(slot);
		TraceFmt("bot: read a spell book (spell %d, now level %d)", spell, static_cast<int>(player._pSplLvl[spell]));
		return true;
	}
	return false;
}

/// Tick of the last belt potion drunk in the field, so the hero does not gulp the whole belt.
int lastPotionTick = -100000;

/** @brief Inventory/belt slot of the first scroll of @p spell the hero can use, 0 when none. */
int8_t FindScrollSlot(const Player &player, SpellID spell)
{
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && item.isScrollOf(spell) && player.CanUseItem(item))
			return static_cast<int8_t>(i + INVITEM_INV_FIRST);
	}
	for (int i = 0; i <= INVITEM_BELT_LAST - INVITEM_BELT_FIRST; i++) {
		const Item &item = player.SpdList[i];
		if (!item.isEmpty() && item.isScrollOf(spell) && player.CanUseItem(item))
			return static_cast<int8_t>(i + INVITEM_BELT_FIRST);
	}
	return 0;
}

/**
 * @brief Cast the scroll of @p spell from the pack at @p target.
 *
 * UseItem() puts a targeted scroll on the cursor and waits for a mouse click that an
 * unattended bot never makes, so the scroll was never read. This queues the spell exactly
 * the way the engine's own OnSpellTile() does: the game plays the cast animation, spends
 * the scroll and applies the effect. Returns false when the hero carries no such scroll.
 */
bool CastScrollAt(Player &player, SpellID spell, Point target)
{
	if (leveltype == DTYPE_TOWN && !GetSpellData(spell).isAllowedInTown())
		return false;
	const int8_t spellFrom = FindScrollSlot(player, spell);
	if (spellFrom == 0)
		return false;
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	player.queuedSpell.spellId = spell;
	player.queuedSpell.spellType = SpellType::Scroll;
	player.queuedSpell.spellFrom = spellFrom;
	player.queuedSpell.spellLevel = player.GetSpellLevel(spell);
	player.destAction = ACTION_SPELL;
	player.destParam1 = target.x;
	player.destParam2 = target.y;
	player.destParam3 = player.GetSpellLevel(spell);
	TraceFmt("bot: reading a scroll of spell %d from slot %d", static_cast<int>(spell), spellFrom);
	return true;
}

/** @brief Cast a town portal in front of the hero, if a scroll is at hand. */
bool OpenTownPortal(Player &player)
{
	Point target = player.position.future + Displacement(player._pdir);
	if (!InDungeonBounds(target))
		target = player.position.tile;
	return CastScrollAt(player, SpellID::TownPortal, target);
}

/** @brief Write the save file the bot reloads after a death. */
/**
 * @brief Is this position worth reloading after a death?
 *
 * The periodic save used to happen wherever the hero stood, including the last moment before
 * a death. After dying the bot reloaded that exact surrounded spot and died again within
 * seconds - three loads, three deaths, new game. A checkpoint is only taken in town, or on a
 * floor with no monster hunting within 8 tiles and enough health to fight.
 */
bool SafeToSave(const Player &player)
{
	if (currlevel == 0)
		return true;
	if (player._pHitPoints * 2 < player._pMaxHP)
		return false;
	return ThreatWithin(player, 4) < 0;
}

/** @brief True when neither hand holds anything; defined below. */

void Autosave(bool force = false)
{
	if (!force && MyPlayer != nullptr && !SafeToSave(*MyPlayer))
		return;                         // try again on a later interval, from a safer spot
	SaveGame();
	// The death save loses the worn gear (the engine strips the body while the hero dies), so a
	// second copy is written here, while the hero is dressed and safe.
	if (MyPlayer != nullptr && !IsUnarmed(*MyPlayer) && !MyPlayer->InvBody[INVLOC_CHEST].isEmpty() && gSaveNumber != ArmedSaveSlot) {
		const uint32_t previous = gSaveNumber;
		gSaveNumber = ArmedSaveSlot;
		SaveGame();
		gSaveNumber = previous;
	}
	gbValidSaveFile = true;
	char line[96];
	std::snprintf(line, sizeof(line), "bot: saved (level %d, tick %d, slot %u)", currlevel, ticks, static_cast<unsigned>(gSaveNumber));
	Trace(line);
}

/** @brief Order the walk back up to town. The hero climbs the stairs herself. */
void GoTown(Player &player, const char *why)
{
	if (currlevel == 0)
		return;
	if (wantTown) {
		// The walk home is already under way; re-issuing the order every tick would
		// restart the stair search and the hero would never get moving.
		return;
	}
	if (currlevel >= 1 && currlevel <= MaxDungeonLevel)
		savedLevel = std::max<int>(savedLevel, currlevel);
	wentToTown = true;                  // a real round trip: the next dungeon entry is a return
	lastOrderWhy = why;
	wantTown = true;
	wantDescend = false;
	stairOrderTick = ticks;
	stairIssuedTick = ticks;
	stairBestDist = 1 << 20;
	stairGoal = Point { -1, -1 };
	townReason = why;
	char line[128];
	std::snprintf(line, sizeof(line), "bot: heading up out of level %d to town (%s)", currlevel, why);
	Trace(line);
	// From the second floor down the walk home is a long climb; a scroll of town portal is
	// what it is for. The portal opens in front of the hero and the ordinary stair order
	// below walks her into it (the portal's trigger counts as a way up), so a failed cast
	// simply falls back to the climb.
	static int lastPortalTick = -100000;
	if (currlevel >= 2 && ticks - lastPortalTick > 600 && OpenTownPortal(player)) {
		lastPortalTick = ticks;
		Trace("bot: opening a town portal");
	}
}

/**
 * @brief Park the hero in a clean stand state before the engine swaps levels.
 *
 * StartNewLvl() only reports the intent: it sets _pmode = PM_NEWLVL and pushes an SDL
 * event. When the hero is still mid-walk or mid-swing at that moment the engine can leave
 * the request unanswered, and since the bot already runs on the old level it then stops
 * ticking ("not on the active level") while the screen sits on an empty black level.
 * Standing still first keeps the swap clean.
 */
void SettleForLevelChange(Player &player)
{
	player.Stop();
	player.destAction = ACTION_NONE;
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	if (player._pmode != PM_NEWLVL && player._pmode != PM_DEATH) {
		player._pmode = PM_STAND;
		NewPlrAnim(player, player_graphic::Stand, player._pdir);
	}
}

/** @brief Drop the save and start from town with a level-1 hero, like a new game. */
void StartFreshGame(Player &player)
{
	Trace("bot: too many deaths in a row, hard-resetting the hero in place");
	// Rebuilding the world from inside bot::Tick() is not safe: bot::Tick() is called from
	// the game loop, and both StartNewLvl(WM_DIABNEWGAME) and re-creating the live hero
	// end in SIGSEGV right after the call (bot-trace-fresh.log: "fresh[5]" then EXIT=139,
	// gdb: crash inside the frame, not in the bot). A full heal plus a walk to town is what
	// the player actually needs after a death streak, so do only that here.
	SetPlayerHitPoints(player, player._pMaxHP);
	player._pMana = player._pMaxMana;
	player._pManaBase = player._pMaxManaBase;
	player._pInvincible = false;
	player._pBlockFlag = true;
	player._pmode = PM_STAND;
	player.Stop();
	player.destAction = ACTION_NONE;
	MyPlayerIsDead = false;
	deathStreak = 0;
	deathLevel = -1;
	if (currlevel != 0) {
		Trace("bot: back to town for a restock after the death streak");
		StartNewLvl(player, WM_DIABRTNLVL, 0);
	}
	townStartTick = ticks;
	levelStartTick = ticks;
	lastCombatTick = ticks;
	quietTicks = 0;
	levelTicks = 0;
	stairsGuard = 90;
}


/**
 * @brief True when the bot should hand the item to the smith instead of carrying it.
 *
 * Quest pieces, potions and scrolls are never sold. Of the rest, the bot keeps what it can
 * use and what beats the piece worn in that slot, and sells everything else - including
 * usable spares. Note that `Item::_iLoc` is the item's kind of equip location (ILOC_ARMOR,
 * ILOC_ONEHAND, ...), not where the item is right now: an earlier version treated it as
 * "already worn" and therefore never offered a single weapon or suit of armour for sale,
 * which is why the pack filled up and the purse stayed empty.
 */
/** @brief Free inventory grid cells; defined below. */

/** @brief Value of the item worn in the slot @p candidate would fill; see below. */


/**
 * @brief True for pack items Adria buys that this hero has no use for.
 *
 * Mana potions are dead weight for a warrior; scrolls other than town portal are not used by
 * the bot (identify is done by Cain, attack scrolls are not its style). They are sold instead
 * of being carried or dropped.
 */
// Defined later in this file; the scroll rules below need them.


/** @brief Free inventory grid cells; defined below. */



int lastCoveredTiles = -1;   // highest cov seen on this floor
int lastCoverTick = 0;       // when cov last grew: the floor timer only cuts a floor that stopped growing

/** @brief Frames between two keystrokes: the counter has to appear and scroll like a real one. */




/** @brief Healing potions currently on the belt: anything that restores life. */
int CountBeltPotions(const Player &player)
{
	int count = 0;
	for (int i = 0; i < 8; i++) {
		const Item &item = player.SpdList[i];
		if (item.isEmpty())
			continue;
		// A belt of rejuvenation potions is a stocked belt. Counting only IMISC_HEAL made
		// the bot believe it had nothing to drink and walk home for a restock it did not need.
		if (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL || item._iMiscId == IMISC_REJUV)
			count++;
	}
	return count;
}

/** @brief Healing potions sitting in the pack; defined below. */

/**
 * @brief Drop healing flasks the pack does not need, so a stale hoard stops clogging it.
 *
 * Adria does not buy potions and the belt holds eight; everything beyond a small pack reserve
 * is dropped in town, where the hero stands.
 */
bool DropSurplusPotions(Player &player)
{
	if (PackPotionCount(player) <= 3)
		return false;
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || (item._iMiscId != IMISC_HEAL && item._iMiscId != IMISC_FULLHEAL))
			continue;
		if (InvDropItem(player, i + INVITEM_INV_FIRST)) {
			TraceFmt("bot: dropped a surplus healing potion (%d left in the pack)", PackPotionCount(player));
			return true;
		}
		// No free tile beside the hero (a crowded town corner): the flask is surplus either way.
		player.RemoveInvItem(i);
		TraceFmt("bot: discarded a surplus healing potion (%d left in the pack)", PackPotionCount(player));
		return true;
	}
	return false;
}


/**
 * @brief Drop empty entries a past bug left in the pack, freeing their grid cells again.
 *
 * Item::clear() leaves _itype = None in the slot; the old belt-mana move copied such husks
 * into the pack on every town tick, and the grid filled with entries no counter could sell.
 * Removing them is harmless for a healthy pack (holes never occur otherwise).
 */
void CompactInventory(Player &player)
{
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		if (player.InvList[i].isEmpty())
			player.RemoveInvItem(i);
	}
}



/** @brief True when the belt has a free slot for another flask. */
bool BeltHasRoom(const Player &player)
{
	for (int i = 0; i <= INVITEM_BELT_LAST - INVITEM_BELT_FIRST; i++) {
		if (player.SpdList[i].isEmpty())
			return true;
	}
	return false;
}






/**
 * @brief Value of the worn piece the candidate would replace.
 *
 * For rings and hands the *weaker* of the two spots is the one an upgrade replaces, so
 * that is the value to beat: a second ring only has to beat the worse ring, not the better.
 * @return -1 when the item has nowhere to go as things stand.
 */



/**
 * @brief Wear one pack item if it beats the piece it would replace.
 *
 * Mirrors the engine's shift-click: the replaced item is lifted first (only when the pack
 * has room for it), the new item is equipped, the pack copy is removed and the old piece
 * goes into the pack. Without this the pack filled with "better" gear that was never worn.
 */
bool WearIfBetter(Player &player, int slot)
{
	Item &candidate = player.InvList[slot];
	if (!candidate.isEquipment() || !candidate._iStatFlag)
		return false;
	if (candidate._itype == ItemType::Staff && player._pClass == HeroClass::Warrior)
		return false;               // a warrior sells staves, he does not fight with them
	if (candidate._itype == ItemType::Bow && player._pClass != HeroClass::Rogue)
		return false;               // a bow in a warrior's hands is a wasted slot
	const inv_body_loc loc = TargetSlotFor(player, candidate);
	if (loc == NUM_INVLOC)
		return false;
	const Item &worn = player.InvBody[loc];
	const int wornValue = (!worn.isEmpty() && worn._itype == ItemType::Bow && player._pClass != HeroClass::Rogue)
	    ? 0                             // any real weapon beats a bow in a warrior's hands
	    : (worn.isEmpty() ? 0 : worn._iIvalue);
	const int candidateScore = GearScore(player, candidate);
	const int wornScore = WornScoreFor(player, candidate);
	if (!worn.isEmpty() && wornScore >= candidateScore)
		return false;
	const int newType = static_cast<int>(candidate._itype);
	const int newValue = candidate._iIvalue;
	const int oldValue = worn.isEmpty() ? 0 : worn._iIvalue;
	Item replaced;
	if (!worn.isEmpty()) {
		if (CanFitItemInInventory(player, worn)) {
			replaced = player.InvBody[loc].pop();
		} else {
			// The pack has no room for the piece coming off. It is strictly worse than the one
			// going on (checked above), so it is dropped rather than keeping a better weapon in
			// the pack for ever: that was the full pack no counter could empty.
			player.InvBody[loc].clear();
			TraceFmt("bot: the pack is full, the worse worn piece (value %d) is dropped", oldValue);
		}
	}
	if (!AutoEquip(player, candidate, true, false)) {
		if (!replaced.isEmpty())
			player.InvBody[loc] = replaced;
		return false;
	}
	player.RemoveInvItem(slot);
	if (!replaced.isEmpty()) {
		AutoPlaceItemInInventory(player, replaced);
		// The piece that came off is ordinary loot now: the next town trip must sell it.
		gearSaleWanted = true;
		TraceFmt("bot: the replaced piece (value %d) goes to the pack for sale", oldValue);
	}
	TraceFmt("bot: wearing item (type %d, value %d) instead of the worn piece (value %d)", newType, newValue, oldValue);
	return true;
}


/** @brief Attributes a class raises on level-up, one entry per stat point. */
std::array<CharacterAttribute, 5> StatPlanFor(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Warrior:
		return { CharacterAttribute::Strength, CharacterAttribute::Strength, CharacterAttribute::Vitality, CharacterAttribute::Vitality, CharacterAttribute::Dexterity };
	case HeroClass::Rogue:
		return { CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Strength, CharacterAttribute::Vitality };
	case HeroClass::Sorcerer:
		return { CharacterAttribute::Magic, CharacterAttribute::Magic, CharacterAttribute::Magic, CharacterAttribute::Vitality, CharacterAttribute::Vitality };
	case HeroClass::Monk:
		return { CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Vitality, CharacterAttribute::Vitality };
	case HeroClass::Bard:
		return { CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Magic, CharacterAttribute::Vitality, CharacterAttribute::Strength };
	case HeroClass::Barbarian:
		return { CharacterAttribute::Strength, CharacterAttribute::Strength, CharacterAttribute::Strength, CharacterAttribute::Vitality, CharacterAttribute::Vitality };
	}
	return { CharacterAttribute::Strength, CharacterAttribute::Vitality, CharacterAttribute::Dexterity, CharacterAttribute::Vitality, CharacterAttribute::Magic };
}

/** @brief Raise one attribute by a point, unless the class limit is already reached. */
bool RaiseAttribute(Player &player, CharacterAttribute attribute)
{
	if (player.GetBaseAttributeValue(attribute) >= player.GetMaximumAttributeValue(attribute))
		return false;
	switch (attribute) {
	case CharacterAttribute::Strength:
		ModifyPlrStr(player, 1);
		break;
	case CharacterAttribute::Magic:
		ModifyPlrMag(player, 1);
		break;
	case CharacterAttribute::Dexterity:
		ModifyPlrDex(player, 1);
		break;
	case CharacterAttribute::Vitality:
		ModifyPlrVit(player, 1);
		break;
	}
	player._pStatPts--;
	return true;
}

/**
 * @brief Spend the stat points a level-up granted.
 *
 * A level-up only adds five points to `_pStatPts`; the character sheet is what spends them,
 * and the bot never opened it. The hero therefore stayed at starting strength for the whole
 * run while the monsters kept growing. Points go first into the requirement of the best
 * upgrade waiting in the pack (so the better weapon/armour becomes usable), and the rest
 * follows the class build. At most five points a tick, so a backlog is spread out.
 */
void SpendStatPoints(Player &player)
{
	if (player._pStatPts <= 0)
		return;
	// The most valuable pack item that only its requirements keep out of reach.
	int wantSlot = -1;
	int wantGain = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || !item.isEquipment() || player.CanUseItem(item))
			continue;
		const int worn = WornValueFor(player, item);
		if (worn < 0)
			continue;
		const int gain = item._iIvalue - worn;
		if (gain > wantGain) {
			wantGain = gain;
			wantSlot = i;
		}
	}
	const std::array<CharacterAttribute, 5> plan = StatPlanFor(player._pClass);
	int planIndex = 0;
	int spent = 0;
	while (player._pStatPts > 0 && spent < 5) {
		bool raised = false;
		if (wantSlot >= 0) {
			const Item &wanting = player.InvList[wantSlot];
			const std::array<CharacterAttribute, 3> attrs { CharacterAttribute::Strength, CharacterAttribute::Magic, CharacterAttribute::Dexterity };
			const std::array<int, 3> gaps {
				wanting._iMinStr - player._pStrength,
				wanting._iMinMag - player._pMagic,
				wanting._iMinDex - player._pDexterity,
			};
			int pick = -1;
			for (int k = 0; k < 3; k++) {
				if (gaps[k] <= 0)
					continue;
				if (pick < 0 || gaps[k] > gaps[pick])
					pick = k;
			}
			if (pick >= 0)
				raised = RaiseAttribute(player, attrs[pick]);
			if (raised && player.CanUseItem(player.InvList[wantSlot]))
				wantSlot = -1;              // unlocked: the rest follows the class plan
			else if (!raised)
				wantSlot = -1;              // capped: stop chasing this item
		}
		if (!raised) {
			while (planIndex < static_cast<int>(plan.size())) {
				if (RaiseAttribute(player, plan[planIndex++])) {
					raised = true;
					break;
				}
			}
		}
		if (!raised)
			break;                          // every attribute has reached its class limit
		spent++;
	}
	if (spent > 0) {
		TraceFmt("bot: spent %d stat point(s) - str=%d mag=%d dex=%d vit=%d, %d left",
		    spent, player._pStrength, player._pMagic, player._pDexterity, player._pVitality, player._pStatPts);
	}
}

/** @brief True when a vendor rack holds gear that beats what the hero wears and the purse covers it. */


/** @brief Gold kept in the purse; everything above goes to the shared stash. */


/**
 * @brief Move uniques, unreadable books and excess gold into the shared stash.
 *
 * Called while Gillian's storage window is open. Items go through the engine's own
 * AutoPlaceItemInStash() (it finds a free cell on any page); gold is taken out of the purse
 * cells above a working reserve, so the next town trip can still pay for potions and gear.
 */





/** @brief How long one shop visit may take before the bot gives up and walks away. */
/** @brief Pause after a counter was abandoned, so the same visit is not restarted at once. */
/** @brief Ticks before a failed heal trip may be repeated. */
constexpr int HealRetryTicks = 3000;
constexpr int RestockRetryTicks = 6000; // a failed restock trip is retried once the floor has had time to pay for it
constexpr int RestockGold = 250;        // below this the counters cannot help, so the trip is pointless
constexpr int ExploreStallTicks = 4000; // a floor that has found no new tile for this long is done















/** @brief Walk to the closest item lying on the floor and pick it up.
 *
 * Without this the hero never owns anything to sell, so the whole town economy
 * (potions, upgrades) has no gold behind it.
 */
/** @brief Reach, in tiles, the sweep is willing to walk for loot. */
constexpr int PickupReach = 200;


/** @brief Leave one pile alone for a while; the slot index it used is worthless on its own. */
void IgnorePickup(int index, Point at)
{
	pickupIgnored = index;
	pickupIgnoredAt = at;
	pickupIgnoreUntil = ticks + PickupForgetTicks;
	pickupTarget = -1;
}

bool PickUpNearby(Player &player, int reach = PickupReach)
{
	// Nothing on this floor fits the pack right now: do not spend ticks walking to piles
	// that will only be left where they lie. The town trip the flag earns is the cure.
	if (ticks < pickupNoRoomUntil)
		return false;
	const Point self = player.position.tile;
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
		if (!WantsLootItem(player, item)) {
			// Luggage nobody will wear or sell: block its tile so the floor sweep does not
			// wait for it either. It is still picked up if it ever becomes useful, because
			// this scan does not consult the blocked map.
			MarkBlocked(item.position);
			continue;
		}
		const int distance = std::abs(item.position.x - self.x) + std::abs(item.position.y - self.y);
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
	if (best != pickupTarget) {
		pickupTarget = best;
		pickupSince = ticks;
		pickupFrom = self;
	}
	// The sticky choice may be farther than the fresh nearest; the arrival test below must
	// measure the pile actually being walked to.
	bestDistance = std::abs(Items[best].position.x - self.x) + std::abs(Items[best].position.y - self.y);
	// A pile behind a wall or under a shop counter would otherwise keep the bot
	// standing in place forever: it reports "work in progress" on every tick.
	if (ticks - pickupSince > PickupStuckTicks && self.WalkingDistance(pickupFrom) < 2) {
		char line[160];
		std::snprintf(line, sizeof(line), "bot: loot at (%d, %d) unreachable, ignoring it", Items[best].position.x, Items[best].position.y);
		Trace(line);
		MarkBlocked(Items[best].position);   // the floor sweep must not wait on it either
		IgnorePickup(best, Items[best].position);
		return false;
	}

	if (bestDistance <= 1) {
		const Point at = Items[best].position;
		const int type = static_cast<int>(Items[best]._itype);
		const bool gold = Items[best]._itype == ItemType::Gold;
		// Everything but a potion or a scroll has to fit the pack grid as one block. With a
		// fragmented pack AutoGetItem() cannot place a bow or a suit of armour, the hero says
		// "I can't carry anymore" and the pile lands back on the same tile; asking first keeps
		// the speech and the pointless call out of the loop.
		if (!gold && Items[best]._itype != ItemType::Misc && !CanFitItemInInventory(player, Items[best])) {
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
		usefulActions++;
		return true;
	}

	if (!IsBusy(player)) {
		wantsMove = true;
		const Point at = Items[best].position;
		if (!PathTo(player, at, false)) {
			MarkBlocked(at);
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
		if (!IsBlocked(tile) && dItem[tile.x][tile.y] != 0)
			return true;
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

/** @brief Town errands: read books, sip potions, then do business at the real counters.
 *
 * Returns true while something worth doing is still left, so the caller keeps the hero
 * in town instead of walking back down with an empty belt or a pack full of junk.
 */
// ===== Town errands =====
/** @brief A quest item a towner asks for: what it is, who wants it, and the words of his line. */
struct QuestDelivery {
	_item_indexes item;
	int towner;
	TalkID store;
	const char *keyword;
	const char *name;
};

constexpr QuestDelivery QuestDeliveries[] = {
	{ IDI_ROCK, TOWN_SMITH, TalkID::Smith, "anvil", "the magic rock" },
	{ IDI_MUSHROOM, TOWN_WITCH, TalkID::Witch, "mushroom", "the black mushroom" },
	{ IDI_FUNGALTM, TOWN_WITCH, TalkID::Witch, "tome", "the fungal tome" },
	{ IDI_BRAIN, TOWN_WITCH, TalkID::Witch, "brain", "the demon brain" },
};

/** @brief Pack slot of a quest item, or -1 when the hero does not carry it. */
int FindQuestItem(const Player &player, _item_indexes id)
{
	for (int i = 0; i < player._pNumInv; i++) {
		if (!player.InvList[i].isEmpty() && player.InvList[i].IDidx == id)
			return i;
	}
	return -1;
}

/** @brief True when the line's words mention the keyword (case-insensitive). */
bool LineMentions(std::string_view text, std::string_view keyword)
{
	auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
	for (size_t i = 0; i + keyword.size() <= text.size(); i++) {
		bool hit = true;
		for (size_t j = 0; j < keyword.size(); j++) {
			if (lower(text[i + j]) != lower(keyword[j])) {
				hit = false;
				break;
			}
		}
		if (hit)
			return true;
	}
	return false;
}






/** @brief Monsters still alive and hittable on this floor (the farm test). */
int LiveMonsterCount()
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (activeMonsterFlag[i] && !IsMonsterDead(Monsters[i]) && !CanTalkToMonst(Monsters[i]))
			count++;
	}
	return count;
}


/**
 * @brief Nearest staircase that carries one of the given level-change messages.
 * @return false when this floor has no such stairs at all.
 */
bool FindStair(const Player &player, const int *messages, int count, Point &result)
{
	int bestDistance = 1 << 20;
	for (int i = 0; i < numtrigs; i++) {
		bool matches = false;
		for (int m = 0; m < count; m++) {
			if (trigs[i]._tmsg == messages[m]) {
				matches = true;
				break;
			}
		}
		if (!matches)
			continue;
		const int distance = player.position.tile.WalkingDistance(trigs[i].position);
		if (distance >= bestDistance)
			continue;
		bestDistance = distance;
		result = trigs[i].position;
	}
	return bestDistance < (1 << 20);
}

/** @brief Remember this floor's staircase, so a re-entry can walk straight to it. */
void RememberStair(bool toTown, Point stair)
{
	if (currlevel > MaxDungeonLevel)
		return;
	if (toTown) {
		upStairMemory[currlevel] = stair;
		upStairKnown[currlevel] = true;
	} else {
		downStairMemory[currlevel] = stair;
		downStairKnown[currlevel] = true;
	}
}

/**
 * @brief The remembered staircase, accepted only while a matching trigger still stands there.
 *
 * A regenerated level can move the stairs; validating against the live trigger list keeps a
 * stale memory from sending the hero at a wall.
 */
bool RememberedStair(bool toTown, Point &stair)
{
	if (currlevel > MaxDungeonLevel)
		return false;
	if (!(toTown ? upStairKnown[currlevel] : downStairKnown[currlevel]))
		return false;
	const Point remembered = toTown ? upStairMemory[currlevel] : downStairMemory[currlevel];
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position != remembered)
			continue;
		const bool up = trigs[i]._tmsg == WM_DIABPREVLVL || trigs[i]._tmsg == WM_DIABRTNLVL;
		const bool down = trigs[i]._tmsg == WM_DIABNEXTLVL;
		if ((toTown && up) || (!toTown && down)) {
			stair = remembered;
			return true;
		}
	}
	return false;
}

/** @brief How long a monster that never actually closes in may hold the stairs. */
constexpr int DescentHoldLimit = 900;

/** @brief How long the bot keeps trying to reach the stairs before it forces the level change. */
constexpr int StairGiveUpTicks = 1200;

/** @brief Absolute cap on one walk order, even while progress keeps refreshing the clock. */
constexpr int StairHardLimit = 9000;

/**
 * @brief Carry out a pending floor change on foot.
 *
 * The hero walks to the staircase and steps on it; the engine fires its own level
 * trigger, so the trip is exactly the one a human player makes. Only when the stairs
 * stay unreachable does the bot fall back to the engine call, so it never freezes.
 * @return true while the order is still being carried out.
 */
// ===== Level transitions =====
/** @brief The open town portal standing in town, or (-1,-1) when there is none. */
Point TownPortalInTown()
{
	if (leveltype != DTYPE_TOWN)
		return { -1, -1 };
	for (const Missile &missile : Missiles) {
		if (missile._mitype == MissileID::TownPortal && !missile._miDelFlag)
			return missile.position.tile;
	}
	return { -1, -1 };
}


/**
 * @brief What the hero sees and understands right now, in one trace line.
 *
 * Distance is the bot's stand-in for sight: anything within 12 tiles is "near". Monsters are
 * marked hunting/reachable, objects are counted by kind, and the stair positions show whether
 * the floor even has a way in and out. Deaths and locked corridors are diagnosed from these
 * lines, so the numbers must be the same ones the planner uses.
 */
void TracePerception(const Player &player)
{
	const Point self = player.position.tile;
	int alive = 0;
	int near = 0;
	int hunting = 0;
	int nearReachable = 0;
	int nearest = -1;
	int nearestDistance = 1 << 20;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		alive++;
		const int distance = self.WalkingDistance(monster.position.tile);
		if (distance <= 12) {
			near++;
			if (monster.goal == MonsterGoal::Attack && monster.enemy == MyPlayerId)
				hunting++;
			if (WalkReachable(player, monster.position.tile))
				nearReachable++;
		}
		if (distance < nearestDistance) {
			nearestDistance = distance;
			nearest = i;
		}
	}
	int chests = 0;
	int sarcophagi = 0;
	int bookcases = 0;
	int stands = 0;
	int racks = 0;
	int bodies = 0;
	int barrels = 0;
	int closedDoors = 0;
	Point nearestWork { -1, -1 };
	int nearestWorkDistance = 1 << 20;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag)
			continue;
		if (object.isDoor()) {
			if (object._oVar4 == DoorClosed)
				closedDoors++;
			continue;
		}
		if (object.IsBreakable() && object._oSolidFlag)
			barrels++;
		if (!IsLootableObject(object))
			continue;
		switch (object._otype) {
		case OBJ_CHEST1:
		case OBJ_CHEST2:
		case OBJ_CHEST3:
		case OBJ_TCHEST1:
		case OBJ_TCHEST2:
		case OBJ_TCHEST3:
		case OBJ_SIGNCHEST:
			chests++;
			break;
		case OBJ_SARC:
		case OBJ_L5SARC:
			sarcophagi++;
			break;
		case OBJ_BOOKCASEL:
		case OBJ_BOOKCASER:
			bookcases++;
			break;
		case OBJ_ARMORSTAND:
		case OBJ_WARARMOR:
			stands++;
			break;
		case OBJ_WEAPRACK:
		case OBJ_WEAPONRACK:
		case OBJ_WARWEAP:
			racks++;
			break;
		default:
			bodies++;
			break;
		}
		const int distance = self.WalkingDistance(object.position);
		if (distance < nearestWorkDistance) {
			nearestWorkDistance = distance;
			nearestWork = object.position;
		}
	}
	int loose = 0;
	for (int i = 0; i < MAXITEMS; i++) {
		if (!Items[i].isEmpty())
			loose++;
	}
	static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
	static const int downMessages[] = { WM_DIABNEXTLVL };
	Point up {};
	Point down {};
	const bool hasUp = FindStair(player, upMessages, 2, up);
	const bool hasDown = FindStair(player, downMessages, 1, down);
	char monsterName[64] = "-";
	if (nearest >= 0) {
		const std::string_view name = Monsters[nearest].name();
		std::snprintf(monsterName, sizeof(monsterName), "%.*s", static_cast<int>(name.size()), name.data());
	}
	TraceFmt("bot: see L%d at (%d,%d) hp=%d/%d mana=%d gold=%d xp=%u stash=%d cells=%d pots=%d tps=%d | monsters=%d alive, %d near (hunting %d, reachable %d), closest %s #%d d=%d | work: chests=%d sarcophagi=%d bookcases=%d stands=%d racks=%d bodies=%d barrels=%d doors=%d loose=%d nearest=(%d,%d) d=%d | stairs up=%d(%d,%d) down=%d(%d,%d) | cov=%d visited=%d goal=%d reached=%d",
	    currlevel, self.x, self.y, player._pHitPoints, player._pMaxHP, player._pMana, player._pGold, player._pExperience, Stash.gold,
	    FreeInventoryCells(player), CountBeltPotions(player), CountPortalScrolls(player),
	    alive, near, hunting, nearReachable, monsterName, nearest, nearest >= 0 ? nearestDistance : -1,
	    chests, sarcophagi, bookcases, stands, racks, bodies, barrels, closedDoors, loose,
	    nearestWork.x, nearestWork.y, nearestWorkDistance < (1 << 20) ? nearestWorkDistance : -1,
	    hasUp ? 1 : 0, up.x, up.y, hasDown ? 1 : 0, down.x, down.y,
	    lastCoveredTiles, VisitedTiles(), TargetDungeonLevel, goalReached ? 1 : 0);
}

/**
 * @brief What the planner still considers worth doing, and what it has written off.
 *
 * This is the "understanding" line: every field is produced by the same search the action
 * code uses, so a disagreement between the trace and the movement points straight at the
 * function that lies.
 */
void TraceWork(const Player &player)
{
	Point frontier {};
	Point loot {};
	Point stand {};
	Point barrel {};
	Point door {};
	const bool hasFrontier = FindExplorationTarget(player, player.position.tile, frontier);
	const bool hasLoot = FindLootableObject(player, 200, loot, stand);
	const bool hasBarrel = FindBarrelToSmash(player, 200, barrel);
	const bool hasDoor = FindClosedDoor(player, door, stand);
	int ignoredCount = 0;
	int ignoredFirst = -1;
	int ignoredUntil = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (!IsMonsterIgnored(i))
			continue;
		if (ignoredCount == 0) {
			ignoredFirst = i;
			ignoredUntil = monsterIgnoreUntil[i];
		}
		ignoredCount++;
	}
	TraceFmt("bot: think work: frontier=%d(%d,%d) loot=%d(%d,%d) barrel=%d(%d,%d) door=%d(%d,%d) | ignoredMonsters=%d (first %d until %d) doorIgnored=(%d,%d) until=%d | wantTown=%d wantDescend=%d order=%s at (%d,%d) why=%s",
	    hasFrontier ? 1 : 0, frontier.x, frontier.y,
	    hasLoot ? 1 : 0, loot.x, loot.y,
	    hasBarrel ? 1 : 0, barrel.x, barrel.y,
	    hasDoor ? 1 : 0, door.x, door.y,
	    ignoredCount, ignoredFirst, ignoredUntil, doorIgnored.x, doorIgnored.y, doorIgnoreUntil,
	    wantTown ? 1 : 0, wantDescend ? 1 : 0, orderKind, orderAt.x, orderAt.y, lastOrderWhy);
}

void TraceState(const Player &player, int monsterIndex)
{
	char line[280];
	const Point self = player.position.tile;
	const Point foe = monsterIndex >= 0 ? Point(Monsters[monsterIndex].position.future) : Point { 0, 0 };
	std::snprintf(line, sizeof(line),
	    "bot: tick=%d level=%d hp=%d/%d self=(%d,%d) fut=(%d,%d) pmode=%d walk0=%d act=%d dir=%d monster=%d at (%d,%d) dist=%d steps=%d refused=%d attacks=%d hits=%d air=%d descents=%d quiet=%d order=%s at (%d,%d)",
	    ticks, currlevel, player._pHitPoints, player._pMaxHP, self.x, self.y, player.position.future.x, player.position.future.y,
	    static_cast<int>(player._pmode), static_cast<int>(player.walkpath[0]), static_cast<int>(player.destAction),
	    static_cast<int>(wanderDir), monsterIndex, foe.x, foe.y, monsterIndex >= 0 ? self.WalkingDistance(foe) : -1,
	    stepsTaken, stepsRefused, attacksMade, swingsLanded, swingsIntoAir, descents, quietTicks,
	    orderKind, orderAt.x, orderAt.y);
	Trace(line);
}

} // namespace

namespace bot {

/** @brief Take one step that gets closer to @p target, opening doors and smashing barrels. */
bool StepTowards(Player &player, Point target)
{
	const Point from = player.position.tile;
	int bestDistance = from.WalkingDistance(target);
	Direction best = Direction::NoDirection;
	int doorIndex = -1;
	int barrelIndex = -1;
	for (const Direction dir : AllDirections) {
		const Point next = from + dir;
		if (!InDungeonBounds(next))
			continue;
		const int distance = next.WalkingDistance(target);
		if (distance >= bestDistance)
			continue;
		if (CanStep(player, dir)) {
			best = dir;
			bestDistance = distance;
			doorIndex = -1;
			barrelIndex = -1;
			continue;
		}
		int objectIndex = -1;
		// Only a closed door is worth a detour: an open door is a walkable tile.
		if (GetDoorIndex(next, objectIndex)) {
			best = dir;
			bestDistance = distance;
			doorIndex = objectIndex;
			barrelIndex = -1;
			continue;
		}
		// A barrel in the way is smashed, not walked around: it may be the only opening.
		if (GetBarrelIndex(next, objectIndex)) {
			best = dir;
			bestDistance = distance;
			barrelIndex = objectIndex;
			doorIndex = -1;
		}
	}
	if (best == Direction::NoDirection) {
		// Not one single step closes the distance. Follow the wall for a step instead of
		// standing still; the crawl may come around the obstacle (a body, a corner, a
		// doorway) that the straight-line step could not.
		if (WallFollowStep(player))
			return true;
		stepsRefused++;
		return false;
	}
	if (barrelIndex >= 0)
		return SmashBarrel(player, from + best, barrelIndex);
	if (doorIndex >= 0)
		return OperateDoor(player, from + best, doorIndex);
	BeginStep(player, best, target);
	return true;}
bool StairErrand(Player &player)
{
	static const int downMessages[] = { WM_DIABNEXTLVL };
	static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
	if (!wantTown && !wantDescend)
		return false;
	const bool toTown = wantTown;
	Point stair {};
	// A remembered staircase comes first: the layout is stable for the level seed, so after
	// a town trip this walks straight to the way down instead of re-exploring the floor.
	// The hero's own town portal stands on this floor when the trip home was planned with a
	// scroll: stepping into it is the way home. It is a missile, not a trig, so the stair
	// search cannot find it and it comes first here.
	const Point portalHome = toTown ? TownPortalOnThisFloor() : Point { -1, -1 };
	const Point portalBack = (!toTown && leveltype == DTYPE_TOWN) ? TownPortalInTown() : Point { -1, -1 };
	const bool remembered = portalHome.x < 0 && portalBack.x < 0 && RememberedStair(toTown, stair);
	bool found = portalHome.x >= 0 || portalBack.x >= 0 || remembered
	    || (toTown ? FindStair(player, upMessages, 2, stair) : FindStair(player, downMessages, 1, stair));
	if (portalHome.x >= 0)
		stair = portalHome;
	if (portalBack.x >= 0) {
		stair = portalBack;
		if (ticks % 600 == 0)
			TraceFmt("bot: back to the dungeon through the town portal at (%d,%d)", portalBack.x, portalBack.y);
	}
	if (found && !remembered)
		RememberStair(toTown, stair);
	if (!found) {
		// A floor with no such staircase at all can never satisfy the order on foot. The old
		// code simply returned "nothing to walk to" for ever, so the bot that had reached
		// the bottom of the dungeon (level 16 has no stairs down) sat on it until the run
		// ended, and a town without its down trigger was just as final. After the grace the
		// engine call finishes the trip, exactly as it does for unreachable stairs.
		if (ticks - stairIssuedTick > StairGiveUpTicks) {
			if (toTown) {
				Trace("bot: this level has no way up, climbing out by the engine call");
				SettleForLevelChange(player);
				StartNewLvl(player, WM_DIABPREVLVL, 0);
				levelStartTick = ticks;
				quietTicks = 0;
				levelTicks = 0;
				stairsGuard = 90;
			} else {
				Trace("bot: this level has no stairs down, taking the engine call");
				ForceDescend(player);
			}
			wantTown = false;
			wantDescend = false;
			stairIssuedTick = ticks;
			stairOrderTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			return false;
		}
		if (ticks % 300 == 0)
			TraceFmt("bot: no %s stairs on level %d", toTown ? "way up" : "way down", currlevel);
		return false;   // nothing to walk to on this floor: the caller decides what is next
	}
	if (player.position.tile == stair) {
		if (ticks - stairIssuedTick < NewLvlGrace)
			return true;    // standing on the staircase: the engine changes the floor
		// The trigger never fired: a town portal that expired, or a tile that is not a stair
		// at all. Waiting there froze the hero while monsters ate her, so take the engine's
		// level change instead of standing on the spot for ever.
		TraceFmt("bot: stood on the %s tile for %d ticks without a level change, forcing it", toTown ? "way up" : "way down", ticks - stairIssuedTick);
		if (toTown) {
			SettleForLevelChange(player);
			StartNewLvl(player, WM_DIABPREVLVL, 0);
			levelStartTick = ticks;
			quietTicks = 0;
			levelTicks = 0;
			stairsGuard = 90;
		} else {
			ForceDescend(player);
			wantTown = false;
			wantDescend = false;
		}
		stairIssuedTick = ticks;
		stairOrderTick = ticks;
		stairBestDist = 1 << 20;
		stairGoal = Point { -1, -1 };
		return false;
	}
	// A stair order used to outrank combat: the hero kept walking to the stairs with a
	// monster chewing on her back and died on the way up. A monster in melee breaks the
	// errand and hands the tick back to the combat code; the stairs are resumed when the
	// fight is over. The last step onto the staircase above is deliberately checked first
	// so a hero standing next to the stairs with a monster on her heels still escapes.
	// A hurt hero running home does not stop for a monster in melee: standing in the pack is
	// what killed her. She takes the hits on the way to the stairs instead. The same goes for
	// a floor that is already over the hard cap: better to push through the crowd to the stairs
	// than to stand in it and trade blows with monsters whose blows never land.
	const bool escapeRun = toTown && player._pHitPoints * 2 < player._pMaxHP && CountBeltPotions(player) == 0;
	const bool pushThrough = escapeRun || (!toTown && (skipSweepAfterTown || levelTicks > LevelLimit));
	// A monster in melee outranks the walk whatever its ignore flag says: the combat code
	// attacks anything within two tiles, so standing still instead of fighting froze the hero.
	const int meleeThreat = ThreatWithin(player, 1);
	if (!pushThrough && meleeThreat >= 0 && !IsMonsterUnhittable(meleeThreat))
		return false;
	if (IsBusy(player))
		return true;
	// The give-up clock measures a floor walked without getting any closer, not the length
	// of the walk itself. A town crossing is longer than the old window, and the bot used
	// to drop the route halfway, wander the town and let a forced level change look like a
	// teleport. Every tile of progress restarts the clock.
	const int stairDistance = player.position.tile.WalkingDistance(stair);
	if (stairDistance < stairBestDist) {
		stairBestDist = stairDistance;
		stairOrderTick = ticks;
	}
	// Exactly how a player clicks the stairs: one step into the tile, the trigger fires.
	// This has to be checked before any give-up logic, or a hero already standing next to
	// the stairs would still be teleported down instead of taking the last step.
	if (stairDistance == 1 && PosOkPlayer(player, stair)) {
		const Direction dir = GetDirection(player.position.tile, stair);
		if (dir != Direction::NoDirection) {
			player.walkpath[0] = WalkCode[static_cast<size_t>(dir)];
			player.walkpath[1] = WALK_NONE;
			wantsMove = true;
			stepsTaken += 1;
			return true;
		}
	}
	// A route that exists is not progress. The planner happily re-issues a walk through a
	// shut door or around a pocket, the hero paces the same tiles, experience stands still
	// and the floor is never left. No improvement in distance for a long window means the
	// walk is hopeless and the engine's level change is the way out.
	if (ticks - stairOrderTick > StairGiveUpTicks * 3) {
		Trace(toTown ? "bot: the walk home makes no progress, forcing the climb out" : "bot: the walk to the stairs makes no progress, forcing the level change");
		if (toTown) {
			SettleForLevelChange(player);
			StartNewLvl(player, WM_DIABPREVLVL, 0);
			levelStartTick = ticks;
			quietTicks = 0;
			levelTicks = 0;
			stairsGuard = 90;
		} else {
			ForceDescend(player);
			wantTown = false;
			wantDescend = false;
		}
		stairIssuedTick = ticks;
		stairOrderTick = ticks;
		stairBestDist = 1 << 20;
		stairGoal = Point { -1, -1 };
		return false;
	}
	Point goal = stair;
	if (!PosOkPlayer(player, goal)) {
		// A staircase tile is often an object the pathfinder refuses, so walk to the
		// tile beside it first and let the step above carry the hero in.
		int best = 1 << 20;
		for (const Direction dir : AllDirections) {
			const Point next = stair + dir;
			if (!PosOkPlayer(player, next))
				continue;
			const int distance = player.position.tile.WalkingDistance(next);
			if (distance < best) {
				best = distance;
				goal = next;
			}
		}
	}
	if (PathTo(player, goal, true)) {
		// A route that exists is not progress. Resetting the clock here meant a hero who
		// kept re-planning the same hopeless route never reached the give-up branch and
		// could pace one corridor for hundreds of thousands of ticks.
		if (goal != stairGoal) {
			stairGoal = goal;
			stairOrderTick = ticks;
		}
		return true;
	}
	if (ticks % 300 == 0)
		TraceFmt("bot: stairs pending self=(%d,%d) stair=(%d,%d) goal=(%d,%d) dist=%d best=%d okS=%d",
		    player.position.tile.x, player.position.tile.y, stair.x, stair.y, goal.x, goal.y,
		    stairDistance, stairBestDist, PosOkPlayer(player, stair) ? 1 : 0);
	// A full route needs the floor to be known, and the stairs usually sit in a room the
	// bot has not seen yet. Walking greedily closes the gap attempt by attempt instead of
	// throwing the order away and re-issuing it from the same tile forever.
	if (StepTowards(player, goal))
		return true;
	if (ticks - stairOrderTick <= StairGiveUpTicks && ticks - stairIssuedTick <= StairHardLimit) {
		if (ticks % 60 == 0)
			TraceFmt("bot: no route to stairs at (%d,%d) via (%d,%d), ok=%d dist=%d", stair.x, stair.y, goal.x, goal.y, PosOkPlayer(player, stair) ? 1 : 0, stairDistance);
		return false;   // keep the order alive and explore a route from here
	}
	// No progress for a whole window. Before forcing the change, check whether there is
	// still ground the hero has not seen: a route to the stairs often only appears once
	// the room in front of them is known, and forcing then is the teleport the walk is
	// meant to avoid.
	Point frontier {};
	if (ticks - stairIssuedTick <= StairHardLimit && FindExplorationTarget(player, player.position.tile, frontier))
		return false;
	Trace(toTown ? "bot: stairs home unreachable, forcing the climb out" : "bot: stairs unreachable, forcing the level change");
	if (toTown) {
		// Never walk deeper when the hero is on her way home.
		SettleForLevelChange(player);
		StartNewLvl(player, WM_DIABPREVLVL, 0);
		levelStartTick = ticks;
		quietTicks = 0;
		levelTicks = 0;
		stairsGuard = 90;
	} else {
		ForceDescend(player);
		wantTown = false;
		wantDescend = false;
	}
	stairIssuedTick = ticks;
	stairOrderTick = ticks;
	stairBestDist = 1 << 20;
	stairGoal = Point { -1, -1 };
	return false;}
/** @brief The engine call that actually changes the floor; only used as a last resort. */
void ForceDescend(Player &player)
{
	lastOrderWhy = "force descend";
	if (NormalMode() && currlevel >= TargetDungeonLevel) {
		goalReached = true;
		Trace("bot: GOAL reached, no forced descent past the target");
		return;
	}
	// Endless mode: keep going down; past the last level the dungeon starts over.
	int maxLevel = MaxDungeonLevel;
	if (const char *maxEnv = std::getenv("DEVX_BOT_MAXLVL"); maxEnv != nullptr && std::atoi(maxEnv) > 0)
		maxLevel = std::atoi(maxEnv);
	int nextLevel = currlevel + 1;
	if (NormalMode()) {
		// Normal mode: town goes back to the deepest floor reached, and the goal depth ends
		// the line instead of starting the dungeon over.
		nextLevel = (currlevel == 0) ? savedLevel : currlevel + 1;
		if (nextLevel > TargetDungeonLevel)
			nextLevel = TargetDungeonLevel;
	} else if (nextLevel > maxLevel) {
		nextLevel = 1;
		laps++;
	}
	char line[128];
	std::snprintf(line, sizeof(line), "bot: descend call from level %d to %d (lap %d, covered %d tiles)", currlevel, nextLevel, laps, VisitedTiles());
	Trace(line);
	descents++;
	Trace("bot: descending");
	SettleForLevelChange(player);
	StartNewLvl(player, WM_DIABNEXTLVL, nextLevel);
	levelStartTick = ticks;
	lastCombatTick = ticks;
	quietTicks = 0;
	levelTicks = 0;
	stairsGuard = 90;
	// The floor changed, so its own weights apply from here; the weight file is
	// checkpointed on every descent so even a killed run keeps what it learned.
	currentArm = ChooseArm(currlevel >= 1 && currlevel <= MaxDungeonLevel ? currlevel : 1);
	ResetEpoch(player);
	SaveMemory();}
/** @brief Order the walk down to the next dungeon level; the hero takes the stairs herself. */
void Descend(Player &player)
{
	// The run has a goal depth. Reaching it means the descent is over: go home and idle
	// never dive past the target (the old behaviour kept going to level 16 and died there).
	if (NormalMode() && (currlevel >= TargetDungeonLevel || (currlevel == 0 && savedLevel >= TargetDungeonLevel))) {
		if (!goalReached) {
			goalReached = true;
			TraceFmt("bot: GOAL: target level %d reached, staying home instead of going deeper", TargetDungeonLevel);
		}
		if (currlevel > 0)
			GoTown(player, "goal reached");
		return;
	}
	if (grindFloor > 0) {
		if (savedLevel > grindFloor)
			savedLevel = grindFloor;
		if (currlevel >= grindFloor) {
			// The floor has been swept: a town round trip reloads it, and that used to be the
			// way to find monsters again. A reload keeps the monsters the level already lost
			// so once the floor is empty the farm only produces town trips and never a fight.
			const int farmable = LiveMonsterCount();
			if (farmable >= 5 && NearbyMonsters(player, 30) > 0) {
				if (!wantTown) {
					if (IsBusy(player))
						player.Stop();
					GoTown(player, "farming for a level");
					townLeaveSwept = false;     // come back and fight, not walk to the stairs
				}
				return;
			}
			TraceFmt("bot: nothing left to farm on level %d (%d monsters), resuming the descent", currlevel, farmable);
			grindFloor = 0;
		}
	}
	lastOrderWhy = "stairs down";
	if (wantDescend)
		return;                     // that order is already being carried out
	if (wantTown)
		return;                     // the walk home is worth more than one more floor
	wantDescend = true;
	wantTown = false;
	stairOrderTick = ticks;
	stairIssuedTick = ticks;
	stairBestDist = 1 << 20;
	stairGoal = Point { -1, -1 };
	char line[128];
	std::snprintf(line, sizeof(line), "bot: looking for the stairs down from level %d", currlevel);
	Trace(line);}

/** @brief First junk item in the pack, or -1 when there is nothing to sell. */
int FindJunk(const Player &player)
{
	for (int i = 0; i < player._pNumInv; i++) {
		if (IsJunk(player, player.InvList[i]))
			return i;
	}
	return -1;
}

/** @brief What the smith would pay for everything the bot is willing to sell. */
int JunkValue(const Player &player)
{
	int total = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		if (IsJunk(player, player.InvList[i]))
			total += SellPrice(player.InvList[i]);
	}
	return total;
}

bool HasUpgrade(const Player &player)
{
	bool found = false;
	auto scan = [&](Item *stock, int count) {
		for (int i = 0; i < count; i++) {
			const Item &candidate = stock[i];
			if (candidate.isEmpty() || !player.CanUseItem(candidate))
				continue;               // not for this hero class or level
			if (candidate._itype == ItemType::Bow && player._pClass != HeroClass::Rogue)
				continue;               // a bow is not an upgrade for a warrior or a sorcerer
			const int worn = WornValueFor(player, candidate);
			if (worn < 0 || candidate._iIvalue <= worn)
				continue;               // no better than what is already worn
			// A weapon is not a luxury: an unarmed hero cannot fight at all, so the reserve
			// does not apply to replacing one.
			const int reserve = IsUnarmed(player) ? 0 : GoldReserve;
			if (player._pGold < candidate._iIvalue + reserve)
				continue;               // out of the budget, not out of the shop
			if (!CanFitItemInInventory(player, candidate))
				continue;               // no room in the pack or on the body
			found = true;
		}
	};
	scan(PremiumItems, SMITH_PREMIUM_ITEMS);
	scan(SmithItems, SMITH_ITEMS);
	return found;
}

/** @brief True when a worn or packed piece has lost durability and the smith should fix it. */
bool HasRepairNeeded(const Player &player)
{
	for (const Item &item : player.InvBody) {
		if (!item.isEmpty() && item._iMaxDur > 0 && item._iDurability < item._iMaxDur)
			return true;
	}
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && item._iMaxDur > 0 && item._iDurability < item._iMaxDur)
			return true;
	}
	return false;
}

/**
 * @brief Next supply worth buying at Adria, or -1.
 *
 * Healing potions keep the hero alive and scrolls of town portal are what let it leave a
 * deep floor without the long climb; both are bought whenever the stock and the purse allow.
 */
int FindSupply(const Player &player, bool heal, bool portal)
{
	// Healing potions are Pepin's trade: Adria's rack filters them out (WitchItemOk()), so
	// looking for them in WitchItems found nothing and the potions errand never ran. Her
	// rack is where the town-portal scrolls are.
	const Item *rack = heal ? HealerItems : WitchItems;
	const int count = heal ? static_cast<int>(sizeof(HealerItems) / sizeof(HealerItems[0])) : WITCH_ITEMS;
	for (int i = 0; i < count; i++) {
		const Item &stock = rack[i];
		if (stock.isEmpty())
			continue;
		const bool matches = heal
		    ? (stock._iMiscId == IMISC_HEAL || stock._iMiscId == IMISC_FULLHEAL)
		    : stock.isScrollOf(SpellID::TownPortal);
		if (!matches)
			continue;
		// Only the wanted item's price has to fit the purse. Bailing out on the first
		// expensive piece of stock is what hid the cheap potions behind it.
		if (player._pGold >= stock._iIvalue)
			return i;
	}
	return -1;
}

/** @brief True when neither hand holds anything: an unarmed hero does almost no damage. */
bool IsUnarmed(const Player &player)
{
	return player.InvBody[INVLOC_HAND_LEFT].isEmpty() && player.InvBody[INVLOC_HAND_RIGHT].isEmpty();
}

/**
 * @brief True when the breadth-first search can actually reach @p goal from the hero.
 *
 * Picking a counter tile by "nearest free neighbour" is what sent the hero into Pepin's
 * stall: the floor behind the counter is free and walkable but sealed by walls, so the
 * walk turned into a ping-pong against that wall until the visit timed out. Only tiles
 * the route search itself reaches are worth walking to.
 */
bool ReachableTo(Player &player, Point goal)
{
	static std::array<uint32_t, MAXDUNX * MAXDUNY> seen {};
	static std::array<Point, MAXDUNX * MAXDUNY> queue {};
	static uint32_t stamp = 0;
	stamp++;

	const auto index = [](Point p) { return static_cast<size_t>(p.x + p.y * MAXDUNX); };
	const Point start = player.position.future;
	if (!InDungeonBounds(start) || !InDungeonBounds(goal))
		return false;
	if (start == goal)
		return true;
	seen[index(start)] = stamp;
	queue[0] = start;
	size_t head = 0;
	size_t tail = 1;
	while (head < tail) {
		const Point tile = queue[head++];
		for (const Direction dir : AllDirections) {
			const Point next = tile + dir;
			if (!InDungeonBounds(next))
				continue;
			if (next == goal)
				return true;
			if (seen[index(next)] == stamp)
				continue;
			int doorIndex = -1;
			const bool door = GetDoorIndex(next, doorIndex);
			if (!door && !IsBarrelBlocker(next) && !PosOkPlayer(player, next))
				continue;
			if (IsUnwantedStair(next))
				continue;
			seen[index(next)] = stamp;
			if (tail < queue.size())
				queue[tail++] = next;
		}
	}
	return false;
}

bool PathTo(Player &player, Point target, bool endspace)
{
	// The breadth-first search below costs several milliseconds and every caller asks again on
	// the next tick, which is what capped the bot near 90 ticks/s. While the route already in
	// walkpath still aims at the same tile, keep walking it instead of searching again - but
	// only while its first step is still a step the hero can take. A monster that walked into
	// that tile after the route was laid made the cache keep a dead route for ever: the hero
	// repeated a refused step, and the chase branch below returned before any re-plan.
	static Point routeTarget { -1, -1 };
	if (player.walkpath[0] != WALK_NONE && target == routeTarget) {
		const Direction first = DirectionForWalkCode(player.walkpath[0]);
		if (first == Direction::NoDirection)
			return false;
		const Point next = player.position.future + first;
		int doorIndex = -1;
		const bool shutDoor = GetDoorIndex(next, doorIndex) && doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed;
		// A shut door or a barrel on the first step needs an order, not a walk: fall through
		// to the route builder below, which stops there and issues it. An ordinary free step
		// is simply kept, so the route does not get re-planned every tick.
		if (!shutDoor && !IsBarrelBlocker(next) && PosOkPlayer(player, next)) {
			wantsMove = true;
			return true;
		}
	}
	routeTarget = Point { -1, -1 };

	for (int8_t &step : player.walkpath)
		step = WALK_NONE;
	// Search the level ourselves first: the engine pathfinder has a node budget, cuts wall
	// corners and walks straight over a staircase it was never told to take.
	if (!RouteTo(player, target)) {
		MakePlrPath(player, target, endspace);
		PathBlockedByStair(player);
	}
	if (player.walkpath[0] == WALK_NONE) {
		// FindPath gives up when the goal lies beyond its node budget, which is why a far
		// staircase or vendor used to look unreachable: walk there in legs instead.
		const Point start = player.position.future;
		const int dx = target.x - start.x;
		const int dy = target.y - start.y;
		const int span = std::max(std::abs(dx), std::abs(dy));
		for (int leg = std::min(span, 22); leg >= 3 && player.walkpath[0] == WALK_NONE; leg -= 2) {
			const Point waypoint { start.x + (dx * leg) / span, start.y + (dy * leg) / span };
			MakePlrPath(player, waypoint, true);
			PathBlockedByStair(player);
		}
	}
	if (player.walkpath[0] == WALK_NONE) {
		// The legs above walk straight at the goal and only work in open space. In a
		// labyrinth the route has to be searched: take a waypoint from the breadth-first
		// route and let the engine cover that short leg.
		for (const int steps : { 12, 5, 2 }) {
			const Point waypoint = FloodWaypoint(player, target, steps);
			if (waypoint.x < 0)
				break;
			MakePlrPath(player, waypoint, true);
			PathBlockedByStair(player);
			if (player.walkpath[0] != WALK_NONE)
				break;
		}
	}
	if (player.walkpath[0] == WALK_NONE) {
		// Last resort: one greedy step that shortens the distance, so a wall is walked
		// around leg by leg instead of the errand being declared impossible.
		const Point start = player.position.future;
		Point best {};
		int bestDistance = start.WalkingDistance(target);
		for (const Direction dir : AllDirections) {
			const Point next = start + dir;
			if (!PosOkPlayer(player, next))
				continue;
			if (IsUnwantedStair(next))
				continue;
			const int distance = next.WalkingDistance(target);
			if (distance < bestDistance) {
				bestDistance = distance;
				best = next;
			}
		}
		if (bestDistance < start.WalkingDistance(target))
			MakePlrPath(player, best, true);
	}
	if (player.walkpath[0] == WALK_NONE)
		return false;
	routeTarget = target;

	Point tile = player.position.future;
	size_t length = 0;
	for (const int8_t code : player.walkpath) {
		if (code == WALK_NONE)
			break;
		const Direction dir = DirectionForWalkCode(code);
		if (dir == Direction::NoDirection)
			break;
		tile += dir;
		int doorIndex = -1;
		// A shut door blocks the way even though PosOkPlayer() cannot see objects. The old
		// test also required PosOkPlayer() to be false, so the walkpath kept the step onto
		// the closed door, the engine refused it, the next plan produced the same route, and
		// the hero paced in front of the door for ever. Stop at the first shut door and open
		// it; an open door is ordinary floor.
		if (GetDoorIndex(tile, doorIndex)) {
			const bool shut = doorIndex >= 0 && Objects[doorIndex]._oVar4 == DoorClosed;
			if (shut) {
				if (tile == doorIgnored && ticks < doorIgnoreUntil)
					break;              // this door refuses to open: give up on the route
				player.walkpath[length] = WALK_NONE;
				if (length == 0) {
					OperateDoor(player, tile, doorIndex);
					return true;
				}
				break;
			}
		}
		// An unbroken barrel in the way: walk up to it, then smash it on the next order.
		int barrelIndex = -1;
		if (GetBarrelIndex(tile, barrelIndex)) {
			player.walkpath[length] = WALK_NONE;
			if (length == 0) {
				SmashBarrel(player, tile, barrelIndex);
				return true;
			}
			break;
		}
		length++;
	}
	if (length == 0) {
		// Log where the route died: without this the trace only showed "nothing happened".
		if (ticks % 120 == 0)
			TraceFmt("bot: no route to (%d,%d) from (%d,%d) (engine pathfinder and BFS both failed)", target.x, target.y, player.position.tile.x, player.position.tile.y);
		return false;
	}
	wantsMove = true;
	stepsTaken += static_cast<int>(length);
	return true;
}

/**
 * @brief Move potions from the pack onto the belt.
 *
 * Shops put a bought potion in the pack, exactly like a player's click does; a human then
 * drags it to the belt. The bot never did, so it bought potions and went down with an empty
 * belt - the trace showed "bought 2" and `pots=0` in the same visit, and the hero then died
 * without a single sip. This is the missing drag.
 */
void StockBelt(Player &player)
{
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || !CanBePlacedOnBelt(player, item))
			continue;
		if (item._iMiscId != IMISC_HEAL && item._iMiscId != IMISC_FULLHEAL && item._iMiscId != IMISC_REJUV)
			continue;
		if (!AutoPlaceItemInBelt(player, item, true))
			continue;
		player.RemoveInvItem(i);
		usefulActions++;
		TraceFmt("bot: moved a potion from the pack to the belt (%d on the belt)", CountBeltPotions(player));
	}
}

/** @brief Wear every pack item that beats what is on the hero, one swap per pass. */
void WearBestGear(Player &player)
{
	if (ActiveStore != TalkID::None)
		return;                         // the counter's list is built from the pack: do not reshuffle it
	if (player._pmode > PM_WALK_SIDEWAYS)
		return;                         // mid-swing or mid-cast: the engine refuses to equip
	for (int pass = 0; pass < 4; pass++) {
		int bestSlot = -1;
		int bestGain = 0;
		for (int i = 0; i < player._pNumInv; i++) {
			const Item &item = player.InvList[i];
			if (!item.isEquipment() || !item._iStatFlag)
				continue;
						const int worn = WornValueFor(player, item);
			if (worn < 0 || item._iIvalue <= worn)
				continue;
			if (item._iIvalue - worn > bestGain) {
				bestGain = item._iIvalue - worn;
				bestSlot = i;
			}
		}
		if (bestSlot < 0)
			break;
		if (!WearIfBetter(player, bestSlot))
			break;
	}
}

// ===== Tick phases =====
/** @brief Forget every town errand, so the next visit starts the spending order from the top. */
void ResetTownTasks()
{
	townSoldOut = false;
	townPotionsDone = false;
	townUpgradeDone = false;
	townHealDone = false;
	townIdentifyDone = false;
	townSellMiscDone = false;
	townRepairDone = false;
	townStashDone = false;
	townStop = TownStop::Stash;
	shopRetryTick = 0;
	shop = ShopVisit {};
}

/** @brief Run the DEVX_BOT_TEST* / DEVX_BOT_QUICK debug hooks and report whether the tick is over. */
bool RunTestHooks(Player *player)
{
	if (const char *quickLimit = std::getenv("DEVX_BOT_QUICK"); quickLimit != nullptr && ticks >= std::atoi(quickLimit))
			FinishDemo("quick run");
		// Test hook: drop the hero to a fifth of her health at a given tick, to exercise the
		// hurt -> town -> Pepin path without waiting for a dungeon to grind her down.
		static bool testHurtFired = false;
		if (const char *hurtAt = std::getenv("DEVX_BOT_TESTHURT"); hurtAt != nullptr && !testHurtFired && ticks >= std::atoi(hurtAt)) {
			testHurtFired = true;
			player->_pHitPoints = std::max(1, player->_pMaxHP / 5);
			// The engine recomputes _pHitPoints from the base pair every tick, so hurting only
			// the visible value heals itself: drop the base too.
			player->_pHPBase = std::max(1, player->_pMaxHPBase / 5);
			TraceFmt("bot: test hurt, hp %d of %d", player->_pHitPoints, player->_pMaxHP);
		}
		// Test hook: run the brand-new-game path at a given tick, without needing three deaths.
		static bool testFreshFired = false;
		if (const char *freshAt = std::getenv("DEVX_BOT_TESTFRESH"); freshAt != nullptr && !testFreshFired && ticks >= std::atoi(freshAt)) {
			testFreshFired = true;
			StartFreshGame(*player);
			return true;
		}
		// Test hook: force a death at a given tick to exercise the endless respawn path.
		static bool testDeathFired = false;
		if (const char *killAt = std::getenv("DEVX_BOT_TESTDEATH"); killAt != nullptr && !testDeathFired && ticks >= std::atoi(killAt) && player->_pmode != PM_DEATH) {
			testDeathFired = true;
			StartPlayerKill(*player, DeathReason::MonsterOrTrap);
		}
		// Test hook: put a better copy of the body armour into the pack, so the "wear it instead
		// of the worn piece" swap (which needs the chest slot occupied) can be exercised without
		// waiting for a lucky drop.
		static bool testGearFired = false;
		if (const char *gearAt = std::getenv("DEVX_BOT_TESTGEAR"); gearAt != nullptr && !testGearFired && ticks >= std::atoi(gearAt)
		    && !player->InvBody[INVLOC_CHEST].isEmpty()) {
			Item better = player->InvBody[INVLOC_CHEST];
			better._iIvalue += 1000;
			if (AutoPlaceItemInInventory(*player, better)) {
				testGearFired = true;
				TraceFmt("bot: test gear, a better body armour (value %d) was put in the pack", better._iIvalue);
			}
		}
		// Test hook: hand the hero a scroll of town portal, so scroll casting can be exercised
		// without waiting for one to drop.
		static bool testScrollFired = false;
		if (const char *scrollAt = std::getenv("DEVX_BOT_TESTSCROLL"); scrollAt != nullptr && !testScrollFired && ticks >= std::atoi(scrollAt)) {
			Item scroll;
			scroll._iSeed = AdvanceRndSeed();
			SetRndSeed(scroll._iSeed);
			GetItemAttrs(scroll, IDI_PORTAL, 1);
			scroll._iIdentified = true;
			scroll._iCreateInfo = 1;
			if (AutoPlaceItemInInventory(*player, scroll)) {
				testScrollFired = true;
				Trace("bot: test scroll of town portal put in the pack");
			}
		}
		// Test hook: order a trip to town at a given tick, so the town-portal path is exercised
		// without waiting for a hero who is hurt with an empty belt.
		static bool testTownFired = false;
		if (const char *townAt = std::getenv("DEVX_BOT_TESTTOWN"); townAt != nullptr && !testTownFired && currlevel >= 1 && ticks >= std::atoi(townAt)) {
			testTownFired = true;
			Trace("bot: test town order");
			GoTown(*player, "test");
		}
		// Test hook: grant stat points at a given tick, so the level-up allocation can be
		// exercised without grinding a level first.
		static bool testStatsFired = false;
		if (const char *statsAt = std::getenv("DEVX_BOT_TESTSTATS"); statsAt != nullptr && !testStatsFired && ticks >= std::atoi(statsAt)) {
			testStatsFired = true;
			player->_pStatPts += 10;
			TraceFmt("bot: test stats, %d stat point(s) granted", player->_pStatPts);
		}
		// Test hook: a staff in the pack, so the "sell it at Adria" errand can be exercised.
	static bool testStaffFired = false;
	if (const char *staffAt = std::getenv("DEVX_BOT_TESTSTAFF"); staffAt != nullptr && !testStaffFired && ticks >= std::atoi(staffAt)) {
		testStaffFired = true;
		Item staff;
		staff._iSeed = AdvanceRndSeed();
		SetRndSeed(staff._iSeed);
		GetItemAttrs(staff, IDI_SHORTSTAFF, 1);
		staff._iIdentified = true;
		staff._iCreateInfo = 1;
		if (AutoPlaceItemInInventory(*player, staff))
			Trace("bot: test staff put in the pack");
	}
	// Test hook: an unidentified magic item in the pack and a purse one gold short of Cain's
	// fee, so the "save for the identification instead of shopping" path can be exercised.
	static bool testIdFired = false;
	if (const char *idAt = std::getenv("DEVX_BOT_TESTID"); idAt != nullptr && !testIdFired && ticks >= std::atoi(idAt)) {
		testIdFired = true;
		Item unknown;
		unknown._iSeed = AdvanceRndSeed();
		SetRndSeed(unknown._iSeed);
		GetItemAttrs(unknown, IDI_WARRCLUB, 1);
		unknown._iMagical = ITEM_QUALITY_MAGIC;
		unknown._iIdentified = false;
		unknown._iIvalue = 200;
		if (AutoPlaceItemInInventory(*player, unknown))
			Trace("bot: test identify, an unidentified magic item was put in the pack");
		player->_pGold = IdentifyCost - 1;
		TraceFmt("bot: test identify, purse set to %d, one identification costs %d", player->_pGold, IdentifyCost);
	}
	// Test hook: put mana flasks on the belt, so the "sell all mana at Adria" errand can be
	// exercised without waiting for the hero to pick one up.
	static bool testManaFired = false;
	if (const char *manaAt = std::getenv("DEVX_BOT_TESTMANA"); manaAt != nullptr && !testManaFired && ticks >= std::atoi(manaAt)) {
		testManaFired = true;
		int placed = 0;
		for (const _item_indexes miscId : { IDI_MANA, IDI_FULLMANA }) {
			Item flask;
			flask._iSeed = AdvanceRndSeed();
			SetRndSeed(flask._iSeed);
			GetItemAttrs(flask, miscId, 1);
			flask._iIdentified = true;
			flask._iCreateInfo = 1;
			if (AutoPlaceItemInBelt(*player, flask, true))
				placed++;
		}
		TraceFmt("bot: test mana, %d flask(s) placed on the belt", placed);
	}
	// Test hook: put gold in the purse, so the stash deposit (gold above the reserve) can be
		// exercised without a long shopping run.
		static bool testGoldFired = false;
		if (const char *goldAt = std::getenv("DEVX_BOT_TESTGOLD"); goldAt != nullptr && !testGoldFired && ticks >= std::atoi(goldAt)) {
			Item gold {};
			gold._itype = ItemType::Gold;
			gold._ivalue = 3000;
			if (GoldAutoPlace(*player, gold)) {
				testGoldFired = true;
				player->_pGold = CalculateGold(*player);
				TraceFmt("bot: test gold, purse %d", player->_pGold);
			}
		}

		return false;
}

/** @brief React on the death frame: reload the checkpoint, or hand the new game to the launcher. */
bool HandleDeath(Player *player)
{
	if (player->_pmode == PM_DEATH) {
		deaths++;
		if (NormalMode()) {
			// Normal mode: a death means load the save. DoDeath must never reach
			// MyPlayerIsDead/gamemenu_on(), so the hero stands up for the one frame it
			// takes to reload; the real state then comes from the save file.
			deathStreak++;
			deathLevel = currlevel;
			if (deathStreak >= DeathsBeforeNewGame - 1 && currlevel >= 2) {
				grindFloor = currlevel - 1;
				grindHeroLevel = player->getCharacterLevel();
				TraceFmt("bot: %d death(s) on level %d; farming level %d until hero level %d", deathStreak, currlevel, grindFloor, grindHeroLevel + 1);
			}
			char deathLine[160];
			std::snprintf(deathLine, sizeof(deathLine), "bot: died on level %d (streak %d, deaths %d, tick %d)", currlevel, deathStreak, deaths, ticks);
			Trace(deathLine);
			player->_pmode = PM_STAND;
			MyPlayerIsDead = false;
			player->Stop();
			player->destAction = ACTION_NONE;
			// A load rebuilds the monsters: every index remembered from before the death now
			// points at another monster (or at nothing). Stale indices were the source of the
			// "swinging at empty floor with no monsters nearby" after a death.
			swingTarget = -1;
			attackedMonster = -1;
			chaseTarget = -1;
			chaseProgressMonster = -1;
			loopMonster = -1;
			monsterIgnoreUntil.fill(0);
			monsterUnhittableUntil.fill(0);
			pickupTarget = -1;
			pickupIgnored = -1;
			containerIgnored = { -1, -1 };
			airWatchBase = swingsIntoAir;
			airWatchTick = ticks;
			// A reload walks the same hero into the same trap: the same death then repeats for
			// ever. Every death now hands the job to the launcher (exit 11), which starts a
			// new game with this character - fresh world, same level, stats, pack and gold.
			Trace("bot: died, starting a new game with the same hero");
			SetPlayerHitPoints(*player, player->_pMaxHP);
			player->_pMana = player->_pMaxMana;
			player->_pManaBase = player->_pMaxManaBase;
			Autosave(true);
			std::fflush(nullptr);
			std::_Exit(11);
			return true;
		}
		// Endless mode: instead of a single-player game over, put the hero back on their
		// feet. Reacting on the first death frame keeps DoDeath from ever reaching
		// MyPlayerIsDead/gamemenu_on(), which would pause the whole game.
		SetPlayerHitPoints(*player, player->_pMaxHP);
		player->_pMana = player->_pMaxMana;
		player->_pInvincible = false;
		player->_pBlockFlag = true;
		player->_pmode = PM_STAND;
		MyPlayerIsDead = false;
		NewPlrAnim(*player, player_graphic::Stand, player->_pdir);
		player->Stop();
		player->destAction = ACTION_NONE;
			char deathLine[128];
		std::snprintf(deathLine, sizeof(deathLine), "bot: died on level %d, resurrecting (deaths=%d, ticks=%d)", currlevel, deaths, ticks);
		Trace(deathLine);
		return true;
	}

	return false;
}

/** @brief Watchdog a level change the engine never serviced: the hero would stay off the active level forever. */
bool CheckPendingLevelChange(Player *player)
{
	if (player->_pmode == PM_NEWLVL || !player->isOnActiveLevel()) {
		if (stallNewLvlHeartbeat == 0) {
			stallNewLvlHeartbeat = heartbeat;
		} else if (heartbeat - stallNewLvlHeartbeat > NewLvlGrace) {
			stallNewLvlHeartbeat = 0;
			Trace("bot: level change never landed, reloading the last save");
			player->_pmode = PM_STAND;
			player->Stop();
			player->destAction = ACTION_NONE;
			player->setLevel(currlevel);
			if (gbValidSaveFile) {
				gamemenu_load_game(false);
			} else {
				StartFreshGame(*player);
			}
		}
		return true;
	}

	return false;
}

/** @brief Judge the swing ordered a few ticks ago: did the monster it was aimed at lose blood? */
void UpdateSwingVerdict()
{
	// Resolve the previous swing: did the monster it was aimed at actually lose blood?
	if (swingTarget >= 0) {
		const Monster &swung = Monsters[swingTarget];
		if (swung.hitPoints < swingHitsBefore) {
			swingsLanded++;
			swingTarget = -1;
		} else if (swung.isInvalid) {
			swingTarget = -1; // it died to something else: no verdict
		} else if (swung.hitPoints > swingHitsBefore) {
			swingTarget = -1; // it healed, the sample is spoiled
		} else if (ticks - swingAtTick > 40) {
			// A full swing animation later the monster is untouched: the blow went wide.
			swingsIntoAir++;
			Log("bot: swing at monster {} never landed", swingTarget);
			swingTarget = -1;
		}
	}
}

/** @brief First tick of a run: load the learned strategy and write the opening checkpoint. */
/**
 * @brief Put the saved hero back into a freshly built new game.
 *
 * Reloading the checkpoint after a death walks the same hero into the same trap, and the same
 * death repeats for ever. The launcher therefore starts a new game (fresh world) with the hero
 * file copied to slot RestoreSaveSlot, and this swaps that character into the new game: same
 * level, stats, pack and gold, but new monsters and a rebuilt dungeon.
 */
void RestoreHeroFromSave(Player &player)
{
	if (!OpenSaveArchive(RestoreSaveSlot)) {
		Trace("bot: restore hero: slot 9 has no save, keeping the new hero");
		return;
	}
	// The new world decides where the hero stands and what floor she is on; only the character
	// data comes from the save.
	const Point position = player.position.tile;
	const Point future = player.position.future;
	const uint8_t plrlevel = player.plrlevel;
	const bool hadSave = gbValidSaveFile;
	// LoadHeroItems() (inside the call) opens the global save slot, not the one passed in:
	// point it at the copy so the worn gear and the pack come back with the hero.
	const uint32_t previousSaveNumber = gSaveNumber;
	gSaveNumber = RestoreSaveSlot;
	pfile_read_player_from_save(RestoreSaveSlot, player);
	// A hero who died is stripped of the worn pieces before the death save is written: the
	// previous session's save still has them, so an empty body is worth a fallback - but only
	// when the backup is not a weaker character. The levels matter more than the gear.
	if (IsUnarmed(player) && OpenSaveArchive(ArmedSaveSlot)) {
		static Player armed {};
		const uint32_t previous = gSaveNumber;
		gSaveNumber = ArmedSaveSlot;
		pfile_read_player_from_save(ArmedSaveSlot, armed);
		gSaveNumber = previous;
		int armedWorn = 0;
		for (const Item &piece : armed.InvBody)
			armedWorn += piece.isEmpty() ? 0 : 1;
		int playerWorn = 0;
		for (const Item &piece : player.InvBody)
			playerWorn += piece.isEmpty() ? 0 : 1;
		if (!IsUnarmed(armed) && armedWorn > playerWorn && armed.getCharacterLevel() >= player.getCharacterLevel() && (armed._pHitPoints >> 6) > 0) {
			TraceFmt("bot: the death save has no gear, taking the armed copy (level %d)", armed.getCharacterLevel());
			gSaveNumber = ArmedSaveSlot;
			pfile_read_player_from_save(ArmedSaveSlot, player);
			gSaveNumber = previous;
		}
	}
	if (IsUnarmed(player) && OpenSaveArchive(BackupSaveSlot)) {
		static Player backup {};
		gSaveNumber = BackupSaveSlot;
		pfile_read_player_from_save(BackupSaveSlot, backup);
		if (backup.getCharacterLevel() >= player.getCharacterLevel() && (backup._pHitPoints >> 6) > 0) {
			Trace("bot: the death save has no gear, taking the backup save instead");
			pfile_read_player_from_save(BackupSaveSlot, player);
		} else {
			Trace("bot: the death save has no gear, but the backup is weaker; keeping this hero");
		}
	}
	gSaveNumber = previousSaveNumber;
	gbValidSaveFile = hadSave;
	{
		int worn = 0;
		for (const Item &item : player.InvBody)
			worn += item.isEmpty() ? 0 : 1;
		int pack = 0;
		for (int i = 0; i < player._pNumInv; i++)
			pack += player.InvList[i].isEmpty() ? 0 : 1;
		int belt = 0;
		for (const Item &item : player.SpdList)
			belt += item.isEmpty() ? 0 : 1;
		TraceFmt("bot: restore read slot %d: worn %d, pack %d, belt %d, gold %d", static_cast<int>(RestoreSaveSlot), worn, pack, belt, player._pGold);
	}
	// UnPackPlayer() ran InitPlayer() while the player still carried the *saved* level, so the
	// engine skipped the animation, light and walk setup (it only runs for a player who is on
	// the active level). Without it the hero stands at the spawn and every step is refused.
	// Put the new world's placement back first, then let the engine initialise her properly.
	player.position.tile = position;
	player.position.future = future;
	player.plrlevel = plrlevel;
	for (bool &visited : player._pLvlVisited)
		visited = false;
	for (bool &visited : player._pSLvlVisited)
		visited = false;
	InitPlayer(player, true);
	// UnPackPlayer() starts from a blank player, so plractive is false: ProcessPlayers() then
	// skips the hero entirely, her animation never ticks and every walk order is ignored -
	// the "stands at the spawn and does not move" state. A real player is always active.
	player.plractive = true;
	player._pLvlChanging = false;
	player.pLvlLoad = 0;
	CalcPlrInv(player, true);
	SetPlrAnims(player);
	NewPlrAnim(player, player_graphic::Stand, player._pdir);
	SetPlayerHitPoints(player, player._pMaxHP);
	player._pMana = player._pMaxMana;
	player._pManaBase = player._pMaxManaBase;
	TraceFmt("bot: restored the saved hero into the new game (class %d, level %d, hp %d/%d, gold %d)",
	    static_cast<int>(player._pClass), player.getCharacterLevel(), player._pHitPoints, player._pMaxHP, player._pGold);
}
void OnFirstTick(Player *player)
{
	if (ticks == 1) {
		if (std::getenv("DEVX_BOT_RESTORE_HERO") != nullptr) {
			RestoreHeroFromSave(*player);
		} else if (NormalMode()) {
			// Safety net: slot 0 is what the game loaded, but a death copies the hero to slot 9
			// before the next start and a restart that beats the first autosave leaves a fresh
			// hero in slot 0. Losing a levelled character to a stale save is not acceptable, so
			// the stronger of the two is played.
			static Player saved {};
			if (OpenSaveArchive(RestoreSaveSlot)) {
				const uint32_t previous = gSaveNumber;
				gSaveNumber = RestoreSaveSlot;
				pfile_read_player_from_save(RestoreSaveSlot, saved);
				gSaveNumber = previous;
				if (saved.getCharacterLevel() > player->getCharacterLevel() && (saved._pHitPoints >> 6) > 0) {
					TraceFmt("bot: slot %d holds a stronger hero (level %d, %u xp) than the loaded one (level %d, %u xp), taking it",
					    static_cast<int>(RestoreSaveSlot), saved.getCharacterLevel(), static_cast<unsigned>(saved._pExperience),
					    player->getCharacterLevel(), static_cast<unsigned>(player->_pExperience));
					RestoreHeroFromSave(*player);
				}
			}
		}
		LoadMemory();
		currentArm = ChooseArm(currlevel);
		ResetEpoch(*player);
		char line[192];
		std::snprintf(line, sizeof(line), "bot: first tick, class=%d stats str=%d mag=%d dex=%d vit=%d points=%d strategy=%d epochs=%d",
		    static_cast<int>(player->_pClass), player->_pStrength, player->_pMagic, player->_pDexterity, player->_pVitality,
		    player->_pStatPts, currentArm, epochsScored);
		Trace(line);
		// Normal mode: keep a checkpoint from the very first tick. Without one a death in the
		// first minute had nothing to load and the hero was patched up where he stood.
		if (NormalMode()) {
			lastSaveTick = ticks;
			// Saving on the first tick of a freshly built new game crashes the engine (the
			// first frame has not been drawn yet). The periodic checkpoint a minute later is
			// enough, and a death writes its own save before exiting.
			if (std::getenv("DEVX_BOT_RESTORE_HERO") == nullptr)
				Autosave(true);
		}
	}}

/** @brief Count the stalls: refused steps, doubled tiles, chases that stop closing.
 *  * Each one leaves the hero pacing while every order looks successful. */
void UpdateMovementWatchdogs(Player *player, Point self)
{
	// Notice when the player stops making progress (blocked step, unreachable monster).
	if (self != lastPosition) {
		lastMovedDir = GetDirection(lastPosition, self);
		lastPosition = self;
		stallTicks = 0;

		// Two-tile ping-pong (the classic doorway dance): remember the last tiles and break
		// the loop as soon as the pattern repeats, instead of waiting for the 40-visit
		// circling counter.
		for (int i = 4; i > 0; i--)
			bounceTrail[i] = bounceTrail[i - 1];
		bounceTrail[0] = self;
		if (bounceTrailCount < static_cast<int>(bounceTrail.size()))
			bounceTrailCount++;
		if (bounceTrailCount >= 5 && bounceTrail[0] == bounceTrail[2] && bounceTrail[1] == bounceTrail[3]) {
			if (++bounceHits >= 2) {
				bounceHits = 0;
				TraceFmt("bot: bouncing between (%d,%d) and (%d,%d), breaking the loop", bounceTrail[1].x, bounceTrail[1].y, bounceTrail[0].x, bounceTrail[0].y);
				if (exploreGoal.x >= 0) {
					MarkBlocked(exploreGoal);
					exploreGoal = { -1, -1 };
				}
				circlingPosition = self;
				circlingUntilTick = ticks + 360;
				wanderDir = Direction::NoDirection;
				// The monster the chase was aimed at is what led the hero here: let it go
				// for a while instead of walking straight back into the same dance.
				if (attackedMonster >= 0) {
					IgnoreMonster(attackedMonster, ticks + 1800);
					attackedMonster = -1;
				}
				chaseTarget = -1;
				BeginWallFollow();
				player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			}
		} else {
			bounceHits = 0;
		}
	} else if (wantsMove) {
		stallTicks++;
	}
	wantsMove = false;
	if (stallTicks >= StallLimit) {
		stallTicks = 0;
		wanderDir = Direction::NoDirection;
		if (attackedMonster >= 0) {
			IgnoreMonster(attackedMonster, ticks + 600);
			attackedMonster = -1;
		}
		player->Stop();
		Trace("bot: stalled, ignoring current monster");
	}

	// The hero is walking but the tile never changes: the step is refused because something
	// occupies the next tile (a monster that moved in after the route was laid, a barrel, a
	// doorway). The engine keeps replaying the walk animation, the stale route stays in the
	// walkpath and the chase branch below returns early ("already chasing that monster"), so
	// nothing ever re-plans. Attacking or casting on the spot is excluded: standing still
	// mid-swing is normal, and so is waiting for a store window.
	const bool hadGoal = chaseTarget >= 0 || player->walkpath[0] != WALK_NONE;
	if (self != walkStuckPosition) {
		walkStuckPosition = self;
		walkStuckTicks = 0;
	} else if (hadGoal && player->_pmode <= PM_WALK_SIDEWAYS && ActiveStore == TalkID::None) {
		if (++walkStuckTicks > WalkStuckLimit) {
			walkStuckTicks = 0;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			attackedMonster = -1;
			chaseTarget = -1;
			stillSinceTick = ticks;
			// Dropping only the route was not enough: the pickup/object errand re-planned the
			// same rejected step on the next tick and the hero stood there for minutes. Give
			// the errand up for a while, remember the blocked tile and crawl around it.
			if (orderAt.x >= 0) {
				containerIgnored = orderAt;
				containerIgnoreUntil = ticks + 900;
			}
			pickupNoRoomUntil = ticks + 300;
			pickupTarget = -1;
			exploreGoal = { -1, -1 };
			const Point ahead = self + player->_pdir;
			if (InDungeonBounds(ahead))
				MarkBlocked(ahead);
			BeginWallFollow();
			circlingPosition = self;
			circlingUntilTick = ticks + 300;
			Trace("bot: the step is refused, dropping the errand and walking around");
		}
	} else {
		walkStuckTicks = 0;
	}

	// A chase that is not closing. Two routes of equal length round a corner or a doorway
	// flip their first step on every re-plan, so the hero paces while each order looks
	// successful. When the distance to the chased monster has not improved for a while,
	// leave it alone and let the next tick pick another target or another errand.
	if (attackedMonster != chaseProgressMonster) {
		chaseProgressMonster = attackedMonster;
		chaseBestDistance = 1 << 20;
		chaseProgressTick = ticks;
	}
	if (attackedMonster >= 0) {
		const int distance = self.WalkingDistance(Monsters[attackedMonster].position.tile);
		if (distance < chaseBestDistance) {
			chaseBestDistance = distance;
			chaseProgressTick = ticks;
		} else if (ticks - chaseProgressTick > ChaseProgressTicks) {
			TraceFmt("bot: chase on monster %d is not closing (distance %d), leaving it alone", attackedMonster, distance);
			if (attackedMonster >= 0)
			IgnoreMonster(attackedMonster, ticks + 1800);
			attackedMonster = -1;
			chaseTarget = -1;
			chaseProgressMonster = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			BeginWallFollow();
		}
	}

}

/** @brief Break the loops the per-action counters cannot see: a stale action, a trap area, a
 *  * burst of air swings, an animation the engine never finishes. */
void UpdateStuckWatchdogs(Player *player, Point self)
{
	static Point frozenTile {};
	static int frozenSince = 0;
	if (currlevel > 0) {
		if (self != frozenTile) {
			frozenTile = self;
			frozenSince = ticks;
		} else if (ticks - frozenSince > 300) {
			frozenSince = ticks;
			const int near = ThreatWithin(*player, 2);
			if (near >= 0 && !IsBusy(*player)) {
				if (!StepAway(*player, Monsters[near].position.tile))
					BeginWallFollow();
				TraceFmt("bot: frozen on (%d,%d) with monster %d near, stepping away", self.x, self.y, near);
			}
		}
	}
	// Nothing attacked for a long while while a monster stands in reach: fight it.
	if (currlevel > 0 && ticks - lastCombatTick > 240) {
		const int near = ThreatWithin(*player, 1);
		if (near >= 0 && !IsBusy(*player)) {
			const Direction dir = GetDirection(player->position.tile, Monsters[near].position.tile);
			if (dir != Direction::NoDirection) {
				monsterIgnoreUntil.fill(0);
				monsterUnhittableUntil.fill(0);
				attackedMonster = near;
				chaseTarget = -1;
				player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
				// Same order the ordinary attack path uses: the engine turns and swings.
				player->destAction = ACTION_ATTACKMON;
				player->destParam1 = near;
				attacksMade++;
				lastCombatTick = ticks;
				TraceFmt("bot: forced a swing at monster %d after %d ticks without combat", near, ticks - lastCombatTick);
			}
		}
	}
	// A pending action the engine never resolves keeps IsBusy() true forever, so the
	// bot stops thinking altogether. Clear it once it stops producing movement.
	if (player->destAction != ACTION_NONE) {
		if (self != actionGuardPosition) {
			actionGuardPosition = self;
			actionGuardTicks = 0;
		} else if (++actionGuardTicks > 60) {
			actionGuardTicks = 0;
			player->Stop();
			Trace("bot: stale action cleared");
		}
	} else {
		actionGuardTicks = 0;
		actionGuardPosition = self;
	}

	// "Not getting anywhere" watchdog: coverage, blows and useful actions are the only
	// progress this floor makes. When none of the three moves for ConfineTicks while the
	// hero stays inside a small area, the spot is a trap and the floor timer is too slow to
	// rescue it. Ignore every nearby monster, drop the chase and crawl out along a wall.
	if (ticks % 50 == 0) {
		const int cover = VisitedTiles();
		if (progressAnchor.x < 0) {
			// Distance does not reset the anchor: pacing over a wide area without a single
			// new tile, blow or action is exactly the "walking in circles" the watchdog is
			// for. Only real progress (coverage, blows, useful actions) below resets it.
			progressAnchor = self;
			progressAnchorTick = ticks;
			progressCover = cover;
			progressAttacks = attacksMade;
			progressUseful = usefulActions;
		}
		if (cover > progressCover || attacksMade != progressAttacks || usefulActions != progressUseful) {
			progressCover = cover;
			progressAttacks = attacksMade;
			progressUseful = usefulActions;
			progressAnchorTick = ticks;
			noProgressCount = 0;
		}
		if (currlevel > 0 && !goalReached && ticks - progressAnchorTick > ConfineTicks) {
			int ignoredNear = 0;
			for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
				const Monster &monster = Monsters[i];
				if (!activeMonsterFlag[i] || IsMonsterDead(monster))
					continue;
				const int distance = self.WalkingDistance(monster.position.tile);
				// Never write off a monster that is already in reach: it has to be fought off
				// before any crawling out is possible.
				if (distance <= 2 || distance > 16)
					continue;
				IgnoreMonster(i, ticks + 3000);
				ignoredNear++;
			}
			TraceFmt("bot: no progress for %d ticks (cov %d, attacks %d, actions %d), breaking out of the area (%d nearby monsters ignored)",
			    ticks - progressAnchorTick, cover, attacksMade, usefulActions, ignoredNear);
			attackedMonster = -1;
			chaseTarget = -1;
			chaseProgressMonster = -1;
			swingTarget = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			exploreGoal = { -1, -1 };
			BeginWallFollow();
			circlingPosition = self;
			circlingUntilTick = ticks + 600;
			progressAnchor = self;
			progressAnchorTick = ticks;
			progressCover = cover;
			progressAttacks = attacksMade;
			progressUseful = usefulActions;
			// One wall-crawl may still find a way out. Three breakouts in a row with no
			// single new tile, blow or action in between means this part of the floor is a
			// trap: leave it for the stairs instead of circling until the hard cap.
			noProgressCount++;
			if (noProgressCount >= 3) {
				noProgressCount = 0;
				// Only start the stair errand once: re-stamping stairIssuedTick on every
				// breakout restarted StairHardLimit, so the "stairs unreachable, forcing the
				// level change" fallback could never expire and the hero paced for ever.
				if (!wantDescend) {
					Trace("bot: no progress three times in a row, leaving this area for the stairs");
					wantDescend = true;
					wantTown = false;
					stairOrderTick = ticks;
					stairIssuedTick = ticks;
					stairBestDist = 1 << 20;
					stairGoal = Point { -1, -1 };
				}
			}
		}
	}

	// Air-swing watchdog: a burst of misses means the whole nearby pack is unhittable right
	// now (moving, cornered, overlapping). Standing in it and swinging at nothing is worse
	// than taking a few hits to leave: ban the pack and walk away for a while.
	if (ticks % 50 == 0) {
		if (swingsIntoAir - airWatchBase >= 8 && ticks - airWatchTick < 1500) {
			int banned = 0;
			for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
				const Monster &monster = Monsters[i];
				if (!activeMonsterFlag[i] || IsMonsterDead(monster))
					continue;
				const int distance = self.WalkingDistance(monster.position.tile);
				// Never ban the pack in melee range: with every adjacent monster "unhittable",
				// the hero stops fighting and just stands in the crowd. Banning the distant
				// ones is enough to stop the air-swing loop and walk away.
				if (distance <= 2 || distance > 12)
					continue;
				monsterUnhittableUntil[i] = ticks + 3000;
				IgnoreMonster(i, ticks + 3000);
				banned++;
			}
			TraceFmt("bot: %d swings into air in %d ticks, leaving the fight (%d nearby monsters ignored)", swingsIntoAir - airWatchBase, ticks - airWatchTick, banned);
			attackedMonster = -1;
			chaseTarget = -1;
			swingTarget = -1;
			loopMonster = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			BeginWallFollow();
			circlingPosition = self;
			circlingUntilTick = ticks + 400;
			airWatchBase = swingsIntoAir;
			airWatchTick = ticks;
		} else if (ticks - airWatchTick > 1500) {
			airWatchBase = swingsIntoAir;
			airWatchTick = ticks;
		}
	}

	// Hard confine watchdog: a hero that has not left one small patch of floor for a long
	// time is trapped, whatever the counters say. Every per-action counter can look healthy
	// while the hero paces between the same few tiles, so this one only looks at distance:
	// the floor is left for the stairs instead of circling until the hard cap.
	{
		static Point confineAnchor { -1, -1 };
		static int confineSince = 0;
		const int dx = std::abs(self.x - confineAnchor.x);
		const int dy = std::abs(self.y - confineAnchor.y);
		if (confineAnchor.x < 0 || dx + dy > 6) {
			confineAnchor = self;
			confineSince = ticks;
		} else if (currlevel > 0 && !wantTown && !wantDescend && ticks - confineSince > 4000) {
			Trace("bot: confined to one small area, heading for the stairs");
			confineAnchor = { -1, -1 };
			wantDescend = true;
			wantTown = false;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			return;
		}
	}
	// Experience watchdog: experience only comes from kills, so a hero whose experience has
	// not moved for a couple of minutes is not fighting anything - the loop the player sees.
	// The floor is written off and left for the stairs; a fresh floor brings new monsters.
	{
		static uint32_t lastExperience = 0;
		static int experienceSince = 0;
		if (player->_pExperience != lastExperience) {
			lastExperience = player->_pExperience;
			experienceSince = ticks;
		} else if (currlevel > 0 && !wantTown && !wantDescend && ticks - experienceSince > XpStallTicks) {
			TraceFmt("bot: no experience for %d ticks (%u xp), writing off this floor", ticks - experienceSince, static_cast<unsigned>(lastExperience));
			experienceSince = ticks;
			MarkBlockedRegion(self);
			attackedMonster = -1;
			chaseTarget = -1;
			swingTarget = -1;
			loopMonster = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			// Flat experience has two causes: monsters this floor still has (the bot is walking
			// past them) or a floor with nothing left to kill. Hunt in the first case, take the
			// stairs in the second.
			if (LiveMonsterCount() >= 5) {
				monsterIgnoreUntil.fill(0);
				monsterUnhittableUntil.fill(0);
				wantDescend = false;
				wantTown = false;
				Trace("bot: monsters remain on this floor, hunting instead of walking past them");
			} else {
				wantDescend = true;
				wantTown = false;
				Trace("bot: no monsters left on this floor, taking the stairs");
			}
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			return;
		}
	}
	// The same for an animation the engine never finishes: with an empty walkpath and
	// no pending action, a stalled chop keeps _pmode != PM_STAND forever, IsBusy() eats
	// every decision and the hero stands rooted for the rest of the run.
	if (player->_pmode != PM_STAND && self == pmodeGuardPosition) {
		if (++pmodeGuardTicks > PModeGuardTicks) {
			pmodeGuardTicks = 0;
			loopMonster = -1;
			player->_pmode = PM_STAND;
			NewPlrAnim(*player, player_graphic::Stand, player->_pdir);
			player->Stop();
			player->destAction = ACTION_NONE;
			Trace("bot: stuck animation cleared");
		}
	} else {
		pmodeGuardTicks = 0;
		pmodeGuardPosition = self;
	}

}

/** @brief Per-floor bookkeeping: forget the last floor, keep the stairs, reset the town errands. */
void HandleLevelChange(Player *player, Point self)
{
	// Level bookkeeping must run even while a step animates: the old counters only
	// advanced on idle frames, so the level timer never expired and the bot never
	// took the stairs down.
	if (currlevel != lastLevel) {
		char line[160];
		std::snprintf(line, sizeof(line), "bot: level %d -> %d, bot state reset (last order: %s, wantTown=%d wantDescend=%d)", lastLevel, currlevel, lastOrderWhy, wantTown ? 1 : 0, wantDescend ? 1 : 0);
		Trace(line);
		// A floor change nobody ordered means the engine moved the hero: the only thing that
		// does that in single player is a town portal he stepped on. It is logged loudly
		// because it silently undoes an entire sweep.
		if (lastLevel >= 0 && !wantTown && !wantDescend)
			Trace("bot: level changed without an order - the hero was teleported (town portal?)");
		// Coming back from town refreshes the floor (monsters respawn), so continuing a
		// finished sweep is worthless. But a town trip is often taken mid-floor (a full pack,
		// a hurt hero): then the floor is not finished and the sweep must resume - the old
		// check treated the very first descent from town as a "return" and skipped level 1
		// entirely, stairs or not.
		const bool returnedFromTown = lastLevel == 0 && currlevel > 0 && wentToTown;
		// Do not clear wentToTown on the way *into* town: the flag describes a round trip, and
		// clearing it on the 1 -> 0 step made the 0 -> 1 return look like a fresh entry, so the
		// "go straight to the stairs after town" path never ran.
		if (currlevel == 0) {
			// Keep townLeaveSwept: it is what the return trip needs to know whether the floor
			// was finished. Clearing it here made the return re-sweep the reloaded level and
			// walk home to sell it again, for ever.
			skipSweepAfterTown = false;
		} else if (returnedFromTown) {
			wentToTown = false;
			// A mid-floor trip still has to pass through the deep floors on the way back: the
			// old rule only skipped the sweep of a *finished* floor, so every pack trip sent the
			// hero sweeping level 1 again and the dive never got past level 3.
			skipSweepAfterTown = townLeaveSwept || currlevel < savedLevel;
			if (currlevel < savedLevel) {
				// Back in the dungeon but above the floor the trip left: keep descending.
				wantDescend = true;
				wantTown = false;
				stairOrderTick = ticks;
				stairIssuedTick = ticks;
				stairBestDist = 1 << 20;
				stairGoal = Point { -1, -1 };
			}
			// A level load can leave the actor's "future" tile elsewhere; the engine turns the
			// hero with GetDirection(player.position.future, monster.position.future), so a
			// stale future made every swing face the wrong tile after a town return.
			player->Stop();
			player->position.future = player->position.tile;
		} else if (skipSweepAfterTown && currlevel < savedLevel) {
			// Still on the way back to the floor the trip left (the climb down is one floor at
			// a time): pass through the already cleared floors instead of re-sweeping them.
			// The climb is an order, not a suggestion: with the descend flag cleared the hero
			// stood on level 1 and wandered instead of taking the stairs.
			wentToTown = false;
			wantDescend = true;
			wantTown = false;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			TraceFmt("bot: on the way back down to level %d, passing through level %d", savedLevel, currlevel);
		} else {
			wentToTown = false;
			skipSweepAfterTown = false;
		}
		if (currlevel != 0)
			townLeaveSwept = false;
		if (skipSweepAfterTown) {
			TraceFmt("bot: back from town on level %d; the floor was already finished, walking straight to the remembered stairs", currlevel);
		} else if (returnedFromTown) {
			TraceFmt("bot: back from town on level %d; the floor was not finished, resuming the sweep", currlevel);
		}
		// "Deaths in a row" means deaths at the same checkpoint. Reaching a new floor proves
		// the save is survivable again; without this the third death of a whole run - hours
		// apart, on three different floors - dropped the hero back to a full heal and town.
		if (deathLevel >= 0 && currlevel > deathLevel)
			deathStreak = 0;
		lastLevel = currlevel;
		// Do not save on the very tick a floor is entered: the engine is still finishing the
		// level change, and the crash log ended right after "saved (level N, tick ...)" on a
		// fresh floor. The periodic safe save (a minute later, when the hero is settled) is
		// the checkpoint; the death handler still has the town save as a fallback.
		if (NormalMode())
			lastSaveTick = ticks;
		stallTicks = 0;
		noProgressCount = 0;
		attackedMonster = -1;
		monsterIgnoreUntil.fill(0);
		monsterUnhittableUntil.fill(0);
		loopMonster = -1;
		operateAttempted = { -1, -1 };
		operateAttempts = 0;
		containerIgnored = { -1, -1 };
		containerIgnoreUntil = 0;
		ResetTownTasks();
		// A new floor starts with a fresh look at whether the pack takes loot: the trip to
		// town that this flag earns is what empties it.
		packFull = false;
		lastCoveredTiles = -1;
		lastCoverTick = ticks;
		progressAnchor = { -1, -1 };
		progressAnchorTick = ticks;
		progressCover = -1;
		progressAttacks = attacksMade;
		progressUseful = usefulActions;
		// Walking back into the dungeon with an empty belt means the town had nothing to sell
		// (no gold, no stock)
		if (currlevel > 0 && MyPlayer != nullptr && CountBeltPotions(*MyPlayer) == 0)
			restockFailedTick = ticks;
		wanderDir = Direction::NoDirection;
		lastPosition = self;
		levelStartTick = ticks;
		lastCombatTick = ticks;
		visitedMap.fill(0);
		blockedMap.fill(0);
		exploreGoal = { -1, -1 };
		exploreGoalTries = 0;
		swingTarget = -1;
		tileVisits.fill(0);
		lastLoopPosition = { -1, -1 };
		circlingUntilTick = 0;
		stillPosition = { -1, -1 };
		stillSinceTick = ticks;
		stairsGuard = 90;
		descentHeldSince = -1;
		holdReported = false;
		sweptSince = -1;
		// The floor changed, so the stair order that got us here is fulfilled
		// home crosses several floors, and dropping the order on every level change left
		// the bot wandering the crypt instead of climbing out. It lives until town.
		if (wantTown && currlevel != 0) {
			wantTown = true;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
		} else {
			wantTown = false;
		}
		wantDescend = false;
		if (currlevel == 0) {
			townStartTick = ticks;      // a fresh visit starts now, not when the last one began
			ResetTownTasks();
		}
		// The run has a goal depth: say so once when it is reached, and print what the hero
		// sees on the new floor so a bad plan is visible from the first tick.
		if (NormalMode() && currlevel >= TargetDungeonLevel && !goalReached) {
			goalReached = true;
			TraceFmt("bot: GOAL reached: entered level %d (target %d), the way down is closed from here", currlevel, TargetDungeonLevel);
		}
		TracePerception(*player);
	}
}

/** @brief Spend the stat points a level-up granted, wear the best gear, fill the belt, mark the map. */
void UpdateHeroUpkeep(Player *player, Point self)
{
	// Announce a level-up: the points it grants are spent just below, and a trace line that
	// pairs the two makes the allocation easy to follow.
	if (player->getCharacterLevel() != lastPlayerLevel) {
		if (lastPlayerLevel >= 0)
			TraceFmt("bot: hero level %d -> %d (hp %d/%d, %d stat point(s) to spend)",
			    lastPlayerLevel, player->getCharacterLevel(), player->_pHitPoints, player->_pMaxHP, player->_pStatPts);
		lastPlayerLevel = player->getCharacterLevel();
	}
	// The farm after two deaths ends as soon as the hero is stronger.
	if (grindFloor > 0 && player->getCharacterLevel() > grindHeroLevel) {
		TraceFmt("bot: hero level %d reached, the farm stop at level %d is over", player->getCharacterLevel(), grindFloor);
		grindFloor = 0;
	}
	// Spend the points the last level-up granted before choosing gear: a stat raised here can
	// make the better weapon in the pack usable, and WearBestGear below then puts it on.
	SpendStatPoints(*player);
	// Wear the best thing in the pack. The engine's auto-equip only fills empty slots, so
	// without this step a better sword found or bought while one was already worn stayed in
	// the pack for ever: the hero fought with the old weapon and the bot kept buying the
	// same "upgrade" on every town trip.
	WearBestGear(*player);
	// Potions bought in town sit in the pack until someone drags them to the belt; do it.
	// The same beat drops empty husks an old build may have copied into the pack.
	if (ticks % 50 == 0) {
		CompactInventory(*player);
		StockBelt(*player);
	}
	MarkVisited(self);
	// Treat seen-but-unwalked floor as explored: only the black (unseen) areas stay frontiers.
	if (ticks % 20 == 0)
		MarkSeenTiles();
	if (ticks % 600 == 0) {
		char body[200] = "";
		for (int slot = 0; slot < NUM_INVLOC; slot++) {
			const Item &worn = player->InvBody[slot];
			char one[24];
			if (worn.isEmpty())
				std::snprintf(one, sizeof(one), " %d:-", slot);
			else
				std::snprintf(one, sizeof(one), " %d:%d/%d/f%d/d%d", slot, static_cast<int>(worn._itype), worn._iMagical, worn._iStatFlag ? 1 : 0, worn._iDurability);
			std::strncat(body, one, sizeof(body) - std::strlen(body) - 1);
		}
		TraceFmt("bot: body%s%s", body, IsUnarmed(*player) ? " | UNARMED" : "");
	}
}

/** @brief Break the walks that never arrive: circling over one tile, rooted steps, frozen animations. */
void BreakStuckAnimations(Player *player, Point self)
{
	// Every errand has a stand point it wants, and a stand point the engine cannot reach
	// turns the walk orders into a ping-pong between two tiles: the bot reports steady
	// progress while it has actually been circling for thousands of ticks. Counting the
	// visits to each tile notices that, and the loop is broken by walking away.
	if (self != lastLoopPosition) {
		lastLoopPosition = self;
		const size_t spot = static_cast<size_t>(self.x + self.y * MAXDUNX);
		if (tileVisits[spot] < UINT16_MAX)
			tileVisits[spot]++;
		if (tileVisits[spot] == VisitLimit) {
			char line[96];
			std::snprintf(line, sizeof(line), "bot: circling around (%d,%d), breaking the loop", self.x, self.y);
			Trace(line);
			circlingPosition = self;
			circlingUntilTick = ticks + CircleBreakTicks;
			wanderDir = Direction::NoDirection;
			if (attackedMonster >= 0) {
				IgnoreMonster(attackedMonster, ticks + 600);
				attackedMonster = -1;
			}
			BeginWallFollow();
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
		}
	}
	levelTicks = ticks - levelStartTick;
	quietTicks = ticks - lastCombatTick;
	// The engine accepts the walk order and the hero still does not leave the tile: either
	// the first step of the route is blocked by something that never attacks, or the tile
	// itself refuses to let go. Planned steps keep growing, so every progress counter looks
	// healthy while the bot stands still for thousands of ticks.
	if (self != stillPosition) {
		stillPosition = self;
		stillSinceTick = ticks;
	} else if (!IsBusy(*player) && player->walkpath[0] != WALK_NONE && ticks - stillSinceTick > StillLimit) {
		char line[96];
		std::snprintf(line, sizeof(line), "bot: rooted at (%d,%d) for %d ticks, breaking free", self.x, self.y, ticks - stillSinceTick);
		Trace(line);
		player->Stop();
		std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
		stairOrderTick = ticks;
		stillSinceTick = ticks;
		if (!StepAway(*player, self))
			WanderStep(*player);
	}
	// The engine can also freeze in the middle of a step: the walk animation reaches its
	// last frame and never lands the tile because something moved onto it (a monster that
	// stands there without attacking, a door that closed). Every counter the bot keeps
	// reads movement, so the hero stands in one spot for tens of thousands of ticks while
	// the level timer runs out. A frozen animation is unmistakable, so break that one too.
	{
		const int frame = player->AnimInfo.currentFrame;
		const int counter = player->AnimInfo.tickCounterOfCurrentFrame;
		if (frame == animFrozenFrame && counter == animFrozenCounter) {
			if (animFrozenSinceTick != 0 && ticks - animFrozenSinceTick > StillLimit) {
				char line[96];
				std::snprintf(line, sizeof(line), "bot: walk frozen at (%d,%d) for %d ticks, breaking free", self.x, self.y, ticks - animFrozenSinceTick);
				Trace(line);
				player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
				stillSinceTick = ticks;
				animFrozenSinceTick = 0;
				if (!StepAway(*player, self))
					WanderStep(*player);
			}
		} else {
			animFrozenFrame = frame;
			animFrozenCounter = counter;
			animFrozenSinceTick = ticks;
		}
	}

}

/** @brief Sip a potion when hurt and keep the checkpoint save fresh. */
void NormalModeUpkeep(Player *player)
{
	// Normal mode housekeeping: sip a potion when hurt and keep the save file fresh, so a
	// death costs a floor instead of the whole run.
	if (NormalMode()) {
		if (player->_pHitPoints * 3 < player->_pMaxHP)
			DrinkHealPotion(*player);
		if (ticks - lastSaveTick >= SaveInterval) {
			lastSaveTick = ticks;
			Autosave();             // safe spots only: a checkpoint in a losing fight is a death loop
		}
	}

}

/** @brief Every decision that happens in town: errands, healing, the visit clock, the way down. */
bool QuestErrand(Player &player)
{
	static int keyTick = 0;
	static int enterCount = 0;
	static _item_indexes lastItem = IDI_NONE;
	for (const QuestDelivery &delivery : QuestDeliveries) {
		if (FindQuestItem(player, delivery.item) < 0) {
			if (lastItem == delivery.item) {
				lastItem = IDI_NONE;
				enterCount = 0;
			}
			continue;
		}
		Point towner {};
		if (!TownerTile(delivery.towner, towner))
			continue;
		if (ActiveStore != delivery.store) {
			if (player.position.tile.WalkingDistance(towner) > 2) {
				if (!PathTo(player, towner, true))
					StepTowards(player, towner);
				return true;
			}
			if (ActiveStore != TalkID::None)
				StoreESC();
			StartStore(delivery.store);
			if (lastItem != delivery.item) {
				lastItem = delivery.item;
				enterCount = 0;
			}
			TraceFmt("bot: talking to the towner about %s", delivery.name);
			return true;
		}
		if (enterCount >= 3) {
			TraceFmt("bot: the towner will not take %s, leaving it", delivery.name);
			StoreESC();
			enterCount = 0;
			return true;
		}
		if (ticks - keyTick < 20)
			return true;
		keyTick = ticks;
		int targetLine = -1;
		for (int line = 0; line < 60; line++) {
			const std::string_view text = GetStoreLineText(line);
			if (!text.empty() && LineMentions(text, delivery.keyword)) {
				targetLine = line;
				break;
			}
		}
		if (targetLine < 0) {
			if (ticks % 60 == 0)
				TraceFmt("bot: no line about %s in the towner menu", delivery.keyword);
			return true;
		}
		const int line = StoreBotLine();
		if (line < targetLine)
			StoreDown();
		else if (line > targetLine)
			StoreUp();
		else {
			StoreEnter();
			enterCount++;
			if (FindQuestItem(player, delivery.item) < 0) {
				TraceFmt("bot: handed over %s", delivery.name);
				StoreESC();
				enterCount = 0;
			}
		}
		return true;
	}
	return false;
}

bool TownErrand(Player &player)
{
	if (ticks % 300 == 0)
		TraceFmt("bot: town errand tick, task %d stop %d, gold %d, cells %d", static_cast<int>(shop.task), static_cast<int>(townStop), player._pGold, FreeInventoryCells(player));
	for (int i = 0; i < player._pNumInv; i++) {
		if (player.InvList[i].isEmpty() || player.InvList[i].IDidx != IDI_ROCK)
			continue;
		if (InvDropItem(player, i + INVITEM_INV_FIRST))
			Trace("bot: dropped the magic rock (a quest piece the bot never hands in)");
		else
			player.RemoveInvItem(i);
		return true;
	}
	if (QuestErrand(player))
		return true;
	if (ReadBook(player))
		return true;
	// A warrior never drinks mana: move any mana potion that came in with an old save from the
	// belt to the pack, where the Adria sell visit can turn it into gold instead of carrying it.
	if (player._pClass == HeroClass::Warrior) {
		for (int beltSlot = 0; beltSlot < MaxBeltItems; beltSlot++) {
			Item &beltItem = player.SpdList[beltSlot];
			// Item::clear() resets only _itype/_iSeed, so a slot that held a flask keeps its
			// _iMiscId. Matching on the id alone re-copied that husk into the pack on every
			// town tick: the grid filled with invisible "items" nothing could sell or drop.
			if (beltItem.isEmpty())
				continue;
			if (beltItem._iMiscId != IMISC_MANA && beltItem._iMiscId != IMISC_FULLMANA)
				continue;
			if (AutoPlaceItemInInventory(player, beltItem)) {
				player.RemoveSpdBarItem(beltSlot);
				Trace("bot: moved a mana flask from the belt to the pack for sale");
			}
		}
	}
	// One line per town visit: what the belt holds and what the junk scans make of it, so a
	// potion that is never offered at a counter is visible in the trace.
	static int beltReportedTick = -1;
	if (beltReportedTick != townStartTick) {
		beltReportedTick = townStartTick;
		char belt[160] = "";
		for (const Item &beltItem : player.SpdList) {
			char one[16];
			if (beltItem.isEmpty())
				std::snprintf(one, sizeof(one), " .");
			else
				std::snprintf(one, sizeof(one), " %d", static_cast<int>(beltItem._iMiscId));
			std::strncat(belt, one, sizeof(belt) - std::strlen(belt) - 1);
		}
		TraceFmt("bot: belt misc ids:%s | junk=%d miscJunk=%d", belt, FindJunk(player) >= 0 ? 1 : 0, HasMiscJunk(player) ? 1 : 0);
		for (int i = 0; i < player._pNumInv; i++) {
			const Item &item = player.InvList[i];
			if (item.isEmpty())
				continue;
			// What the pack actually holds: the full pack that no counter buys is diagnosed
			// from these lines, not from guesses.
			TraceFmt("bot: pack %d: type %d misc %d quality %d value %d identified %d junk %d miscJunk %d", i,
			    static_cast<int>(item._itype), static_cast<int>(item._iMiscId), item._iMagical, item._iIvalue,
			    item._iIdentified ? 1 : 0, IsJunk(player, item) ? 1 : 0, IsMiscJunk(player, item) ? 1 : 0);
			if (item._itype != ItemType::Misc && item._itype != ItemType::Staff)
				continue;
			TraceFmt("bot: adria item %d: type %d misc %d spell %d value %d usable %d junk %d identified %d", i,
			    static_cast<int>(item._itype), static_cast<int>(item._iMiscId), static_cast<int>(item._iSpell), item._iIvalue,
			    player.CanUseItem(item) ? 1 : 0, IsMiscJunk(player, item) ? 1 : 0, item._iIdentified ? 1 : 0);
		}
	}
	// The stash holds the gold this run banked, and the counters are paid from the purse:
	// take money back out before the errands pick a task, so a visit is not wasted standing
	// at a counter the purse cannot afford.
	if (player._pGold < StashWithdrawTarget && Stash.gold > 0)
		WithdrawGoldFromStash(player, StashWithdrawTarget - player._pGold);
	// Not a single sip in town: Pepin mends wounds for nothing and the belt is meant for the
	// dungeon. Drinking here is what sent the hero home with two empty flasks and straight
	// back down again.
	//
	// Choose the next counter job, in the order the player asked for: heal, identify, sell,
	// mana and scrolls to Adria, five potions, repairs, two town-portal scrolls, potions up
	// to fifteen, new gear, and finally the stash.
	//
	// Identification comes before every purchase, but Cain wants 100 gold up front: while
	// that fee is missing the shopping waits and the bot sells loot to earn it. Without this
	// the hero walked to Cain with 99 gold, met "not enough gold", and turned around to ask
	// again for ever (the trace counted dozens of "shop counter opened for task 5").
	const bool identifyPending = FindUnidentifiedToIdentify(player) >= 0 || HasUnidentifiedWorn(player);
	const bool savingForIdentify = identifyPending && player._pGold < IdentifyCost;
	static int savingReportedTick = -1;
	if (savingForIdentify && savingReportedTick != townStartTick) {
		savingReportedTick = townStartTick;
		TraceFmt("bot: saving for Cain: purse %d of the %d gold one identification costs", player._pGold, IdentifyCost);
	}
	if (shop.task == ShopTask::None) {
		shop.goalSet = false;           // a new errand means a new counter to walk to
		shop.badGoals = 0;              // a new errand may try every side again
		// Not gated on townIdentifyDone: a worn magic piece the last visit could not pay
		// for must be shown to Cain again instead of being carried into the dungeon.
		PickTownTask(player, identifyPending, savingForIdentify);
		if (shop.task == ShopTask::None && townStop == TownStop::None) {
			// The whole route is done: standing in town proves nothing, take the way down.
			Trace("bot: the town route is done, taking the way down");
			Descend(player);
			return true;
		}
	}
	if (shop.task != ShopTask::None) {
		ShopStep(player);
		return true;
	}
	return false;
}

bool ServeTown(Player *player)
{
	if (NormalMode() && currlevel == 0) {
		// The way down is ordered when the town route is done (Descend sets it), never on
		// arrival: ordering it here sent the hero back into the dungeon with the loot unsold
		// and unnamed.
		// A mend the hero still owes outranks a pending trip down. With the descent checked
		// first, a hurt hero who had walked up from the dungeon marched past Pepin's house
		// and straight back to the stairs, which is the town/dungeon ping-pong.
		if (!townHealDone && player->_pHitPoints * 10 < player->_pMaxHP * 7 && TownErrand(*player))
			return true;
		// Town: errands first, then back down to the deepest floor reached.
		const bool errands = TownErrand(*player);
		// A counter errand outranks a pending walk down. Servicing the stair order first made
		// the two walk orders overwrite each other on every tick: ShopStep laid a route to
		// the smith, StairErrand laid one to the cathedral, and the hero random-walked across
		// Tristram until the shop errand hit its hard cap. The stairs are walked once
		// nothing is left to buy, sell or mend.
		if (!errands && ticks < shopRetryTick)
			return true;    // the counters are on cooldown: stay and wait, do not run off
		if (!errands && wantDescend && StairErrand(*player))
			return true;
		// The visit clock is a cap on idling in town, not on serving a counter. It used to cut
		// the visit short in the very tick the counter opened: Pepin healed the hero, the clock
		// expired, Descend() took over and the store window stayed on screen while the bot
		// walked away - the stale heal task then timed out on a later visit. A visit in the
		// middle of a transaction is left alone; ShopStep ends it on its own limit.
		if (ticks - townStartTick > TownStayMax && shop.task == ShopTask::None) {
			// Whatever is left, the hero cannot live in town: close anything stray that is
			// still on screen and go back down.
			if (ActiveStore != TalkID::None) {
				StoreESC();
				shopRetryTick = ticks + ShopRetryDelay;
			}
			if (wantDescend && !IsBusy(*player)) {
				Trace("bot: the town visit is over, taking the way down");
				ForceDescend(*player);
				return true;
			}
			if (IsBusy(*player))
				player->Stop();
			Descend(*player);
			return true;
		}
		// Half-dead with the mend still owed: walking down here is exactly what caused the
		// town/dungeon ping-pong (down, hurt, back up, no mend, down again). Keep the hero
		// in town until the counter is served or the visit clock runs out.
		if (!errands && !townHealDone && player->_pHitPoints * 2 < player->_pMaxHP) {
			wantDescend = false;
			if (!IsBusy(*player))
				WanderStep(*player);
			return true;
		}
		// Nothing left to buy, sell or mend: standing about town is not progress. The hero
		// used to pace in circles by Pepin's corner waiting out the clock
		// stairs the moment the errands are over.
		if (!errands) {
			// The run's goal depth is behind us: town is the end of the line. Idle here
			// instead of diving to level 6 and beyond.
			if (goalReached) {
				if (ticks % 600 == 0)
					TraceFmt("bot: goal reached (level %d done), idling in town", TargetDungeonLevel);
				if (!IsBusy(*player))
					WanderStep(*player);
				return true;
			}
			if (wantDescend) {
				// The order is already pending and StairErrand could not move us this tick:
				// returning here without a step is what froze the hero by the healer's house
				// for two thousand ticks, staring at the cathedral from across the square.
				// A walk out of town that never ends is worse: after the hard cap the engine
				// takes the hero down instead of leaving her pacing the square for ever.
				if (ticks - stairIssuedTick > StairHardLimit) {
					Trace("bot: the way down out of town never came, forcing the trip");
					ForceDescend(*player);
					return true;
				}
				if (!IsBusy(*player))
					WanderStep(*player);
				return true;
			}
			if (ActiveStore != TalkID::None) {
				// A counter left on screen must not ride along into the dungeon.
				StoreESC();
				shopRetryTick = ticks + ShopRetryDelay;
			}
			if (IsBusy(*player))
				player->Stop();
			Descend(*player);
			return true;
		}
		// A counter errand drives its own walking. Wandering here overwrote the route it had
		// just laid down whenever the hero was standing, which is why she never arrived.
		if (shop.task == ShopTask::None && !IsBusy(*player))
			WanderStep(*player);
		return true;
	}

	return false;
}

/** @brief Decide whether the pack, the wounds or the sweep earn a walk to town, and start it. */
bool MaybeGoTown(Player *player, bool lowHealth, bool swept, bool floorDone)
{
	// A trip home does not need a finished floor: a hurt hero or a full pack is worth the walk
	// up even mid-floor, and the visit ends by walking back down to this same floor.
	// A mend that just failed to reach Pepin must not repeat instantly, or the hero bounces
	// between the stairs and the counter for ever instead of fighting.
	const bool healTrip = lowHealth && CountBeltPotions(*player) == 0
	    && (healFailedTick < 0 || ticks - healFailedTick > HealRetryTicks);
	// A trip home has to earn itself: an empty belt, a pack too full to pick anything up, or
	// loot worth selling from a floor that is already swept.
	// An empty belt alone is not worth a walk home: without gold no counter can fill it, and
	// the trip itself cleared townPotionsDone, so the hero bounced town -> stairs -> town for
	// ever. The trip needs money, and a trip that came back empty-handed buys silence for a while.
	const bool restockCooldown = restockFailedTick < 0 || ticks - restockFailedTick > RestockRetryTicks;
	// An empty belt alone is no longer a ticket home: the hero used to leave an un-swept floor
	// for a restock that the town could not fill, then walk straight back down and ask again
	// (49 trips and 102 level changes in one run). The belt is filled as part of the trip that
	// ends a swept floor; a full pack still earns a walk out at any moment.
	// A walk out for pack space only earns itself when something in the pack can be sold:
	// without junk the smith has nothing to buy and the hero came back with the same pack,
	// left again on the next "no room", and bounced town <-> dungeon eight times in a row.
	// The walk home also has to pay for itself: one rusty sword worth five gold is not worth
	// crossing Tristram, while a pack with a real load of loot is. A genuinely full pack
	// still goes home at once, whatever the loot is worth.
	const int junkValue = JunkValue(*player);
	const bool hasJunk = junkValue > 0;
	const bool packNeedsTrip = player->_pNumInv >= 32 ? hasJunk : (packFull && junkValue >= 50);
	// "The pack is nearly full" is about free cells, not item count: forty small items and a
	// two-by-three suit of armour are not the same thing. With fewer than a handful of free
	// cells the hero goes to town to sell, identify and stash, even when nothing has failed
	// to fit yet - that was the missing trigger behind "inventory almost full, still diving".
	const int freeCells = FreeInventoryCells(*player);
	const bool packCrowded = freeCells <= 2;
	const bool crowdedTrip = packCrowded && restockCooldown;
	const bool restock = restockCooldown && !townSoldOut && packNeedsTrip && floorDone;
	const bool worthlessFloor = !IsUnarmed(*player) && player->getCharacterLevel() >= static_cast<int>(currlevel) + 6;
	const bool sellTrip = floorDone && !townSoldOut && hasJunk && freeCells <= 8 && !worthlessFloor;
	const bool clearedTrip = swept && sweptTripLevel != currlevel && !worthlessFloor;
	// A better piece just went on: the old one is in the pack and the smith should buy it.
	// Only after the floor is finished: a mid-floor walk home reloads the level, so the whole
	// sweep starts over for the price of one old sword.
	const bool gearTrip = gearSaleWanted && hasJunk && (swept || floorDone);
	// On the way back from town the floor was just reloaded and skipSweepAfterTown is set, so
	// floorDone is true before a single tile is seen. Selling its loot now sends the hero home
	// again, and the trip back reloads the floor again: a town <-> dungeon loop that never
	// descends. Only survival reasons may interrupt the walk to the stairs.
	if (skipSweepAfterTown && !healTrip && !crowdedTrip)
		return false;
	// The floor budget keeps the hero from leaving for trivial reasons in its second half, but
	// a full pack always earns the walk home: with no room he can neither loot nor fight on.
	if (levelTicks > LevelLimit / 2 && !healTrip && !packNeedsTrip && !crowdedTrip)
		return false;
	if (NormalMode() && !wantTown && !wantDescend && (clearedTrip || sellTrip || healTrip || restock || crowdedTrip || gearTrip)) {
		if (IsBusy(*player))
			player->Stop();
		Autosave();
		if (clearedTrip)
			sweptTripLevel = currlevel;
		// Remember whether this trip leaves a finished floor behind: only then is skipping the
		// sweep on the way back right. A mid-floor trip (pack, hurt) must resume the sweep.
		townLeaveSwept = swept || floorDone;
		GoTown(*player, gearTrip ? "old gear to sell" : (sellTrip ? "loot to sell" : (clearedTrip ? "floor cleared" : (healTrip ? "hurt" : (restock ? "needs restocking" : "pack nearly full")))));
		return true;
	}
	return false;
}

/** @brief The floor is finished: pick up what lies underfoot, then walk to the stairs. */
void FinishFloor(Player *player, bool almostDone)
{
	if (IsBusy(*player))
		player->Stop();
	// Nothing left to kill here, but loot is loot: sweep what is within reach before
	// taking the stairs. After a town trip the floor was rebuilt, so go straight for
	// the stairs and do not re-loot.
	if (!skipSweepAfterTown && !almostDone && PickUpNearby(*player))
		return;
	Descend(*player);
	return;
}

/** @brief Score the monsters and return the closest one worth attacking (-1 when none). */
int ChooseTarget(Player *player, Point self, bool escapeRun, bool swept, int &targetDistance)
{
	// Closest living monster within walking reach.
	int target = -1;
	// Stay on the monster that was hit last: one blow each into a pack kills nobody, which is
	// exactly what the trace showed (a new target every swing, no experience for hours).
	if (attackedMonster >= 0 && attackedMonster < static_cast<int>(MaxMonsters)) {
		const Monster &sticky = Monsters[attackedMonster];
		if (activeMonsterFlag[attackedMonster] && !IsMonsterDead(sticky) && !CanTalkToMonst(sticky)
		    && !IsMonsterUnhittable(attackedMonster) && !IsMonsterIgnored(attackedMonster)
		    && !(player->getCharacterLevel() < 10 && IsForbiddenUnique(sticky))
		    && self.WalkingDistance(sticky.position.tile) <= 2) {
			targetDistance = 1;
			return attackedMonster;
		}
	}
	// Something standing on the tile the hero already faces is hit first: a surrounded hero
	// otherwise kept stepping "round" a monster beside it and never attacked anything.
	const Monster *facingMonster = FindMonsterAtPosition(self + player->_pdir);
	const int facingIndex = facingMonster != nullptr ? static_cast<int>(facingMonster - Monsters) : -1;
	if (facingMonster != nullptr && facingIndex >= 0 && activeMonsterFlag[facingIndex] && !IsMonsterDead(*facingMonster) && !CanTalkToMonst(*facingMonster) && CanMeleeAttack(*player, facingMonster->position.tile)
	    && !(player->getCharacterLevel() < 10 && IsForbiddenUnique(*facingMonster))) {
		target = static_cast<int>(facingMonster - Monsters);
	}
	// Each strategy looks at a different radius: explorer ignores distant monsters,
	// rusher skips deep fights, hunter sweeps the whole floor. Once the floor has no work
	// left except the remaining monsters, the radius stops mattering: hunt them everywhere
	// instead of wandering in circles while the last stragglers keep the stairs closed.
	const int reach = swept ? AttackRadius : (currentArm == 1 ? 6 : (currentArm == 2 ? 12 : AttackRadius));
	targetDistance = (target >= 0) ? 1 : reach + 1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		// Where the monster's body is, not where it is walking to: the hit test reads the
		// tile the hero faces, so a target scored by `.future` is scored at a place it may
		// never occupy.
		const Point position = monster.position.tile;
		if (!InDungeonBounds(position))
			continue;
		// A talkable monster is not a melee target: DoAttack() returns before the hit for it
		// (CanTalkToMonst), so the hero swung at it for ever while nothing happened.
		if (CanTalkToMonst(monster))
			continue;
		// Do not pick a fight with the Butcher or Leoric before level 10.
		if (MyPlayer != nullptr && MyPlayer->getCharacterLevel() < 10 && IsForbiddenUnique(monster))
			continue;
		// A monster standing inside a wall is unhittable: the hero swings at the wall for ever.
		// This is the "attacking air" loop the trace shows as a swing that never lands.
		if (IsTileSolid(position))
			continue;
		if (IsMonsterUnhittable(i))
			continue;                   // its blows never land: do not fight it at all
		const int distance = self.WalkingDistance(position);
		// Adjacent behind a wall is not an attackable target: the blow would land on the wall
		// and the player sees no monster there at all. Only skip the "through the wall" cases;
		// a real adjacent monster still gets fought.
		if (distance <= 1 && !CanMeleeAttack(*player, position))
			continue;
		// Do not filter monsters that are mid-step: two monsters pacing around the hero were
		// skipped every tick, so the bot wandered off instead of finishing the fight, and they
		// followed it around the floor. The walkpath clear before each swing (plus the
		// NoDirection/overlap guards) is what keeps the blows from going into the air.
		// A monster that is running away (Fallen Ones do this constantly) is a treadmill:
		// chasing it produced the "lost in the dungeon" pacing around the same few tiles
		// while loot and chests waited. Let it go unless it is already in reach.
		if (monster.goal == MonsterGoal::Retreat && distance > 2)
			continue;
		// "Ignored" is a walking decision, not a fighting one: a monster written off across
		// the floor still gets attacked when it closes to melee range. Ignoring a whole
		// crowd during a breakout otherwise left the hero standing still while it was eaten.
		if (IsMonsterIgnored(i) && distance > 2)
			continue;
		// A monster sharing the hero's tile cannot be attacked from here: the engine has no
		// direction to face and the swing goes into the air. Step aside first (below).
		if (distance == 0)
			continue;
		if (distance < targetDistance) {
			targetDistance = distance;
			target = i;
		}
	}
	// A monster sealed behind a wall is not a target: chasing it only produces routes that
	// cannot arrive (the old behaviour paced in front of closed doors for thousands of
	// ticks). Doors and barrels are passable for this test, so a monster behind a shut door
	// or a stack of barrels is still fair game: the route opens/smashes them.
	if (target >= 0 && !WalkReachable(*player, Monsters[target].position.tile)) {
		IgnoreMonster(target, ticks + 1800);
		target = -1;
	}
	if (escapeRun)
		target = -1;                    // do not stop to fight: the stairs are the way out

	return target;
}

/** @brief A monster standing on the hero's own tile cannot be hit: step aside first. */
bool StepOffOwnTile(Player *player, Point self)
{
	// A monster sharing the hero's tile: step aside so it becomes a normal adjacent target.
	// Swinging at it from the same tile has no direction to face and only feeds the "air".
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		if (monster.position.tile != self)
			continue;
		TraceFmt("bot: monster %d is standing on the hero's tile, stepping aside", i);
		if (StepAway(*player, self))
			return true;
		// No free tile around: the hero is boxed in by the pack. Falling through (instead of
		// returning every tick) lets her attack the adjacent monsters anyway; standing frozen
		// in the overlap was the "does nothing" state.
	}

	return false;
}

/** @brief Swing at an adjacent monster, or walk up to a far one, guarding against empty swings. */
bool AttackOrApproach(Player *player, Point self, int target, int targetDistance)
{
	if (target >= 0) {
		const Point position = Monsters[target].position.tile;
		if (targetDistance <= 1) {
			if (!CanMeleeAttack(*player, position)) {
				// A wall or a corner sits between the two tiles: the blow would land on the
				// wall and the player would see no monster at all. Let it go instead.
				IgnoreMonster(target, ticks + 600);
				return true;
			}
			// Swing only when the monster really is on the tile the hero will face.
			// DoAttack() resolves the blow through FindMonsterAtPosition(tile + _pdir), so a
			// swing that misses is one where the monster stepped off the facing tile between
			// the order and the hit frame: the visible "hits into nowhere", where the
			// animation played and nothing was hit.
			// The engine's ACTION_ATTACKMON computes the facing itself from the monster's
			// position; the old pre-check ("is it exactly on the tile the hero faces") used
			// position.tile, so any monster mid-step - every fleeing Fallen One - failed the
			// test and the hero kept "stepping round" it for hours without one blow. Let the
			// engine swing; the loop guard below gives up if the blows really never land.
			{
				// The engine refuses some attacks that look adjacent: a corner between the two
				// tiles, a monster shoved into a wall. Hammering it every tick froze the bot for
				// thousands of ticks in builds 50-60, so count hits that actually land.
				const int targetHits = Monsters[target].hitPoints;
				if (loopMonster != target || loopMonsterHits != targetHits) {
					loopMonster = target;
					loopMonsterHits = targetHits;
					loopSince = ticks;
				} else if (ticks - loopSince > AttackLoopTicks) {
					// The blows really never land (inside a wall, a corner the engine cannot
					// connect through). Ban it for a long while and step away, or the hero
					// stands there swinging at empty air for ever.
					MarkUnhittable(target, ticks + 6000);
					IgnoreMonster(target, ticks + 6000);
					loopMonster = -1;
					attackedMonster = -1;
					swingTarget = -1;
					Log("bot: attacks on monster {} at ({}, {}) never land, giving up", target, position.x, position.y);
					StepAway(*player, position);
					return true;
				}
				// Adjacent: same effect as clicking on the monster.
				// Mid-swing the engine is already playing this blow out, and it clears
				// destAction as soon as the frame is consumed at the end of _pmode.
				// Re-issuing on every tick restarted the animation before its hit frame,
				// which is what made the hero swing at empty floor over and over.
				if (player->_pmode == PM_ATTACK && attackedMonster == target) {
					lastCombatTick = ticks;
					return true;
				}
				// The engine's ACTION_ATTACKMON turns the hero with
				// GetDirection(player.position.future, monster.position.future). If the two
				// future tiles coincide (a monster stepping onto the hero, or the hero onto
				// it) that direction is NoDirection: the swing goes into the air at best and
				// StartAttack() with an invalid facing is not safe. Step aside instead.
				// The engine's attack check uses the *future* tiles and only fires within one
				// step; ordering a blow at a target that walked two tiles away made CheckNewPath
				// turn the order into a walk, and the bot kept re-ordering it (the "swing never
				// landed" burst before the crash). Re-verify the live distance before every blow.
				const Point playerFuture = player->position.future;
				const Point monsterFuture = Monsters[target].position.future;
				const int nowDistance = self.WalkingDistance(Monsters[target].position.tile);
				if (nowDistance > 1 || std::abs(playerFuture.x - monsterFuture.x) > 1 || std::abs(playerFuture.y - monsterFuture.y) > 1) {
					StepTowards(*player, Monsters[target].position.tile);
					return true;
				}
				const Direction attackDirection = GetDirection(playerFuture, monsterFuture);
				if (attackDirection == Direction::NoDirection) {
					TraceFmt("bot: monster %d has no direction from the hero (future overlap), stepping aside", target);
					StepAway(*player, Monsters[target].position.future);
					return true;
				}
				TraceFmt("bot: swing-order self=(%d,%d) fut=(%d,%d) pdir=%d tgt=%d tile=(%d,%d) tfut=(%d,%d) dist=%d mode=%d hp=%d talk=%d hits=%d air=%d",
				    self.x, self.y, player->position.future.x, player->position.future.y, static_cast<int>(player->_pdir),
				    target, position.x, position.y, Monsters[target].position.future.x, Monsters[target].position.future.y,
				    targetDistance, static_cast<int>(Monsters[target].mode), Monsters[target].hitPoints,
				    static_cast<int>(Monsters[target].talkMsg), swingsLanded, swingsIntoAir);
				// A stale walkpath wins over the attack in the engine: CheckNewPath() walks
				// while walkpath[0] is set, so the ordered swing is never played and the bot
				// keeps re-ordering it - the "swings into air" loop right after a town return
				// (an old route to the stairs was still in walkpath). Drop it before swinging.
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
				NoteOrder("attack", position);
				player->destAction = ACTION_ATTACKMON;
				player->destParam1 = target;
				attacksMade++;
				if (swingTarget < 0) {
					// Take one blood sample per swing: the resolution check at the top of
					// Tick() only judges the swing it ordered.
					swingTarget = target;
					swingHitsBefore = targetHits;
					swingAtTick = ticks;
				}
				attackedMonster = target;
				lastCombatTick = ticks;
				Log("bot: attack monster {} at ({}, {})", target, position.x, position.y);
				return true;
			}
		}
		// Keep the side of the wall the hero already picked. The two ways round are the
		// same length, so a fresh plan from the next tile breaks the tie the other way and
		// the hero paces in front of the door for thousands of ticks.
		if (chaseTarget == target && lastMovedDir != Direction::NoDirection) {
			const Point step = self + lastMovedDir;
			if (PosOkPlayer(*player, step) && step.WalkingDistance(position) <= self.WalkingDistance(position)
			    && StepTowards(*player, step)) {
				NoteOrder("chase-same", step);
				lastCombatTick = ticks;
				return true;
			}
		}
		// Far away: let the engine pathfinder route the whole way there.
		if (PathTo(*player, position, false)) {
			NoteOrder("chase", position);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		if (StepTowards(*player, position)) {
			NoteOrder("chase-raw", position);
			attackedMonster = target;
			chaseTarget = target;
			lastCombatTick = ticks;
			return true;
		}
		// No straight-line step gets closer: give up on this one for a while. A full-level
		// BFS already failed inside PathTo, so the monster sits behind a shut door or a wall
		// pocket. Retrying every 200 ticks made the hero pace the same four tiles for
		// thousands of ticks; a long timeout lets exploration find the way in instead.
		IgnoreMonster(target, ticks + 1200);
		Log("bot: monster {} at ({}, {}) has no path to it, leaving it for a while", target, position.x, position.y);
	}

	return false;
}

/**
 * @brief One tick of the bot: the whole decision pipeline, once per game frame.
 *
 * The phases run in a fixed order and the first one that takes an order ends the tick with an
 * early return. Read it top to bottom as a checklist: safety nets, bookkeeping, town, combat,
 * then the floor sweep.
 *
 * A pending destAction is never cleared here just because the hero stands: the engine
 * processes the action in game_loop (CheckNewPath) after this tick, and clearing it ate the
 * orders issued while a step was finishing (the hero "searched" the same chest forever).
 * UpdateStuckWatchdogs() clears only orders that really hang.
 */
void Tick()
{
	if (!IsEnabled())
		return;
	if (demoFinished)
		return;

	Player *player = MyPlayer;
	if (player == nullptr)
		return;
	orderKind = "idle";
	orderAt = { -1, -1 };
	heartbeat++;
	TraceHeartbeat(*player);
	// Periodic perception and plan dumps. They are the "what does it see / what does it
	// think" lines that make a stuck run diagnosable afterwards.
	if (ticks % 100 == 0)
		TracePerception(*player);
	if (ticks % 300 == 0)
		TraceWork(*player);
	if (RunTestHooks(player))
		return;
	if (HandleDeath(player))
		return;

	// A level change parks the hero in PM_NEWLVL with _pLevel already aimed at the new
	// floor. If the engine never services the request the hero stays "not on the active
	// level" for good: tick stops, every counter freezes and the screen keeps showing an
	// empty black room. Watchdog it on the heartbeat, which keeps counting regardless.
	if (CheckPendingLevelChange(player))
		return;

	stallNewLvlHeartbeat = 0;

	ticks++;
	// Snapshot the engine's active-monster list once per tick: stale entries (saved corpses,
	// removed monsters) must not be targeted, counted as alive or chased.
	activeMonsterFlag.fill(false);
	for (size_t activeIndex = 0; activeIndex < ActiveMonsterCount; activeIndex++)
		activeMonsterFlag[ActiveMonsters[activeIndex]] = true;
	if (ticks % 600 == 0)
		DumpAutomap(*player);
	// Keep the Butcher's and Leoric's tiles out of the route until the hero is level 10.
	if (ticks % 100 == 0 && player->getCharacterLevel() < 10) {
		for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
			if (!activeMonsterFlag[i] || IsMonsterDead(Monsters[i]) || !IsForbiddenUnique(Monsters[i]))
				continue;
			MarkBlocked(Monsters[i].position.tile);
		}
	}
	UpdateSwingVerdict();
	OnFirstTick(player);

	const Point self = player->position.tile;
	UpdateMovementWatchdogs(player, self);
	UpdateStuckWatchdogs(player, self);
	HandleLevelChange(player, self);
	UpdateHeroUpkeep(player, self);
	BreakStuckAnimations(player, self);
	NormalModeUpkeep(player);
	// Get off the stair tile immediately: standing on it re-arms the level trigger,
	// so the engine ping-pongs the player between two floors.
	if (stairsGuard > 0) {
		stairsGuard--;
		if (!IsBusy(*player))
			WanderStep(*player);
		return;
	}

	// A looping bot has to leave the spot before it can think straight: every errand would
	// just walk it back to the same two tiles. Follow the wall out of the trap.
	if (ticks < circlingUntilTick) {
		if (!IsBusy(*player) && !WallFollowStep(*player) && !StepAway(*player, circlingPosition))
			WanderStep(*player);
		return;
	}

	// A pending walk to the stairs is serviced before any clearing logic: otherwise the
	// order would sit unnoticed while the bot keeps fighting or saving.
	if (StairErrand(*player)) {
		NoteOrder("stairs");
		return;
	}

	// Endless clearing: once nothing on the level is still alive the bot takes the stairs
	// down; the timers are only a fallback for levels it cannot finish (stragglers behind
	// walls, unreachable pockets).
	int liveMonsters = 0;
	for (const Monster &monster : Monsters) {
		if (!IsMonsterDead(monster))
			liveMonsters++;
	}
	// Field healing: a belt potion is worth more than a two-level walk back to town.
	// Without this the hero ran to Pepin from the second floor every time she dropped
	// under half health, climbed back down, and was hurt again a minute later.
	if (NormalMode() && CountBeltPotions(*player) > 0 && player->_pHitPoints * 10 < player->_pMaxHP * 6
	    && ticks - lastPotionTick > 120) {
		if (DrinkHealPotion(*player)) {
			lastPotionTick = ticks;
			NoteOrder("potion");
			return;
		}
	}
	const bool lowHealth = player->_pHitPoints * 2 < player->_pMaxHP;
	// A quiet floor is not a finished floor: as long as a frontier or a shut door is
	// left, the bot keeps walking instead of running to town and straight back down.
	const bool moreToExplore = HasWorkLeft(*player);
	// Never take the stairs while something is still on the hero's heels: monsters used to
	// chase her all the way down the steps. The level counts as finished only when nothing
	// alive is within reach of the staircase dash.
	const int chasers = NearbyMonsters(*player, 12);
	// A monster that never closes in must not pin the hero to the floor for the whole run:
	// sleepers behind a wall sit inside this radius forever, and the bot used to shuffle one
	// tile on and off the staircase waiting for them to arrive.
	if (chasers > 0) {
		if (descentHeldSince < 0)
			descentHeldSince = ticks;
	} else {
		descentHeldSince = -1;
	}
	const bool holdExpired = descentHeldSince >= 0 && ticks - descentHeldSince > DescentHoldLimit;
	if (holdExpired && !holdReported) {
		holdReported = true;
		TraceFmt("bot: %d monsters never made contact for %d ticks, taking the stairs anyway", chasers, DescentHoldLimit);
	}
	if (chasers == 0)
		holdReported = false;
	// A floor is finished only when it is truly swept: nothing left to walk to and nothing
	// left to pick up. A quiet timer or a low health bar used to stand in for coverage, so the
	// hero dove to the next level with two thirds of the map unseen and loot in the rooms.
	const bool swept = !moreToExplore && !LootLeft(*player);
	if (swept && sweptSince < 0)
		sweptSince = ticks;
	else if (!swept)
		sweptSince = -1;
	// Clearing the monsters is not the same as finishing the floor: the hero used to dive
	// the moment the last one fell, with rooms unseen and loot still lying in them. The
	// stairs wait for the sweep; only a floor that has stopped yielding new tiles may be
	// abandoned, and a monster that keeps its distance may delay the stairs but never
	// abbreviate the floor.
	// The floor timer is a stuck-detector, not a schedule: as long as the hero keeps opening
	// new tiles the sweep is still going somewhere. A floor that has yielded nothing new for
	// ExploreStallTicks is stuck, and waiting for the old LevelLimit on top of that left the
	// bot circling a dead floor for another twenty thousand ticks before taking the stairs.
	const int coveredTiles = VisitedTiles();
	if (coveredTiles > lastCoveredTiles) {
		lastCoveredTiles = coveredTiles;
		lastCoverTick = ticks;
	}
	const bool exploreStalled = ticks - lastCoverTick > ExploreStallTicks;
	if (levelTicks > LevelLimit && !swept && !exploreStalled && ticks % 3000 == 0)
		TraceFmt("bot: floor over the clock (%d ticks) but still growing, keeping the sweep at %d tiles", levelTicks, coveredTiles);
	// Known, reachable work (a chest, a bookcase, a barrel) is never abandoned on the stall
	// timer: the timer only covers ground the bot cannot find. Without this the sweep walked
	// across already-known ground towards a chest, saw "no new tiles", and dived past it.
	Point leftoverObject {};
	Point leftoverStand {};
	Point leftoverBarrel {};
	const bool usefulObjectsLeft = FindLootableObject(*player, 200, leftoverObject, leftoverStand)
	    || FindBarrelToSmash(*player, 200, leftoverBarrel);
	// A hard cap per floor. The sweep can legitimately take a while, but one floor spent
	// 1.5 million ticks (eight hours) on a pack it could not finish - the floor timer only
	// looked at "coverage stopped growing", and a few far barrels kept the fallback off.
	// After this many ticks the way down matters more than the last barrel.
	const bool floorOverdue = levelTicks > LevelLimit;
	if (floorOverdue && ticks % 600 == 0)
		TraceFmt("bot: floor over the hard cap (%d ticks), taking the stairs with %d monsters and %d useful objects left", levelTicks, liveMonsters, usefulObjectsLeft ? 1 : 0);
	// "Almost done": every container, sarcophagus, bookcase, barrel and shut door on the
	// floor is finished and nothing is hunting nearby - only distant monsters and a few
	// unreachable loose items remain. Searching the last dark corner for them is the
	// end-of-floor circling the player sees; after a short grace the way down matters more.
	const bool almostDone = !usefulObjectsLeft && chasers == 0 && levelTicks > 8000;
	if (almostDone && floorOverdue == false && ticks % 600 == 0)
		TraceFmt("bot: floor practically done (no containers/barrels left, no hunters), taking the stairs after %d ticks", levelTicks);
	// Every monster is worth killing: they drop gold and gear even when the kill gives no
	// experience at all (a high-level hero on a shallow floor).
	const bool tooShallow = false;
	if (tooShallow && ticks % 600 == 0)
		TraceFmt("bot: level %d is far below the hero (level %d), kills are worth nothing here; taking the stairs", currlevel, player->getCharacterLevel());
	const bool floorDone = floorOverdue || almostDone || tooShallow
	    || ((skipSweepAfterTown || chasers == 0 || holdExpired)
	        && (skipSweepAfterTown || swept || (exploreStalled && levelTicks > 12000)));
	if (skipSweepAfterTown && !floorDone && ticks % 600 == 0)
		Trace("bot: back from town, skipping the sweep and heading for the stairs");
	if (swept && !floorDone && ticks % 1800 == 0)
		TraceFmt("bot: floor swept, %d monsters still alive", liveMonsters);
	if (!floorDone && chasers > 0 && ticks % 600 == 0)
		TraceFmt("bot: descent held, %d monsters still hunting nearby", chasers);
	if (ServeTown(player))
		return;

	if (MaybeGoTown(player, lowHealth, swept, floorDone))
		return;
	if (floorDone) {
		FinishFloor(player, almostDone);
		return;
	}

	// A hurt hero with no potions who is already on the way home does not stop to fight a
	// crowd: standing in the middle of a pack at 40% health is how the level-2 run died.
	// The same goes for the walk back down after a town trip, or for a floor over the cap:
	// the stairs are the goal, and fighting the freshly respawned pack on the way is what
	// produced the "swings into air" right after the second dungeon entry.
	const bool hurtEscape = wantTown && player->_pHitPoints * 2 < player->_pMaxHP && CountBeltPotions(*player) == 0;
	const bool stairEscape = wantDescend && (skipSweepAfterTown || levelTicks > LevelLimit);
	const bool escapeRun = hurtEscape || stairEscape;

	if (IsBusy(*player)) {
		if (escapeRun)
			return;                 // the run home is not interrupted by the pack
		// The route is still playing out, but the hero keeps her eyes open: a monster within
		// reach breaks the walk and the combat code below takes over. Mid-swing or mid-menu
		// the tick is left alone, otherwise every blow would be cancelled by its own check.
		if (player->_pmode > PM_WALK_SIDEWAYS)
			return;
		const int threat = ThreatWithin(*player, ThreatInterruptRadius);
		// A chase is a walk towards a monster on purpose. Cancelling it every tick cancelled
		// the very step that closed the distance: with a monster four tiles away the hero
		// stuttered between two neighbouring tiles for thousands of ticks, never reaching it
		// and never swinging, while the trace counted a fresh chase order every tick. Only
		// walks that are *not* aimed at the threat are worth interrupting.
		if (threat < 0 || threat == attackedMonster)
			return;
		player->Stop();
		std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
	}
	// Forget a chase whose monster is gone, so a recycled monster slot cannot be mistaken
	// for "the walk we are already making" by the interrupt test above.
	if (attackedMonster >= 0 && (IsMonsterDead(Monsters[attackedMonster]) || !activeMonsterFlag[attackedMonster]))
		attackedMonster = -1;
	if (ticks % 100 == 0)
		TraceState(*player, attackedMonster);

	// Learning epoch boundary: score the strategy just used and switch if another looks better.
	if (!IsBusy(*player) && ticks - epochStartTick >= EpochTicks)
		ScoreEpoch(*player, "timer");
	// No strategy takes the stairs early: a floor is left only once it is swept (floorDone).
	// The arms differ in how boldly they fight and how often they think, not in how soon they
	// abandon a level.

	// Books teach spell levels and are dead weight otherwise: read them in the field too,
	// not only on the town stop. Only when nothing is close enough to interrupt.
	if (!IsBusy(*player) && ThreatWithin(*player, 6) < 0 && ReadBook(*player)) {
		NoteOrder("read");
		return;
	}
	// A healing scroll is a potion in paper form: use one when the belt has run out.
	if (player->_pHitPoints * 3 < player->_pMaxHP && CountBeltPotions(*player) == 0
	    && ticks - lastPotionTick > 120 && CastScrollAt(*player, SpellID::Healing, player->position.tile)) {
		lastPotionTick = ticks;
		NoteOrder("heal-scroll");
		return;
	}

	// Sip a healing potion before the next swing, not after: the combat branch below returns
	// early, so the housekeeping sip further down never ran while a monster was in range and
	// the hero fought all the way to zero at three percent health.
	if (NormalMode() && player->_pHitPoints * 3 < player->_pMaxHP) {
		if (DrinkHealPotion(*player))
			return;
	}
	// Nothing left in the belt and the hero is nearly dead: put distance between himself and
	// the nearest monster instead of trading blows he cannot survive.
	if (NormalMode() && player->_pHitPoints * 4 < player->_pMaxHP && ThreatWithin(*player, 20) >= 0) {
		if (FleeStep(*player)) {
			NoteOrder("flee");
			return;
		}
	}

	// Loot underfoot comes before the next fight: the hero should not leave gold lying a
	// step away just because some monster three rooms over is still on the target list.
	// Loot the hero is already standing on is free: take it even with a monster in sight.
	if (PickUpNearby(*player, 2)) {
		NoteOrder("pickup-near");
		return;
	}
	// Otherwise reach for loot only when no monster is close enough to break the walk there.
	// The old 3-tile gate meant nearly every item was skipped: the dungeon almost always has
	// something on the target list inside that radius.
	if (ThreatWithin(*player, 9) < 0 && PickUpNearby(*player)) {
		NoteOrder("pickup-far");
		return;
	}

	int targetDistance = 1;
	int target = ChooseTarget(player, self, escapeRun, swept, targetDistance);
	if (StepOffOwnTile(player, self))
		return;
	// Badly hurt: back off instead of trading blows - but only while the threat is not
	// already in melee. Running from an adjacent monster just takes hits without answering
	// them; the old rule turned "low health and surrounded" into standing still and dying.
	if (player->_pHitPoints * 3 < player->_pMaxHP && target >= 0 && targetDistance > 1) {
		if (StepAway(*player, Monsters[target].position.tile))
			return;
	}

	if (AttackOrApproach(player, self, target, targetDistance))
		return;

	// A pending floor change is walked, never teleported: the hero goes to the stairs
	// herself. Monsters within reach were handled above, so the trip is still safe.
	if (StairErrand(*player)) {
		NoteOrder("stairs");
		return;
	}

	// No monster in reach: sweep up whatever lies on the floor before moving on. After a town
	// trip the floor is fresh and the sweep would be a waste: only the stairs matter.
	if (!skipSweepAfterTown) {
		if (PickUpNearby(*player)) {
			NoteOrder("pickup");
			return;
		}

		// Anything still useful on the floor - a chest, a bookcase, a barrel - is worth a detour
		// before wandering off. This is what makes the sweep actually finish the level.
		if (OperateNearbyObject(*player)) {
			NoteOrder("object");
			return;
		}
	}

	// Nothing reachable nearby: keep exploring the level for monsters or stairs.
	if (currentArm == 1 || ticks % 3 == 0) {
		NoteOrder("wander");
		WanderStep(*player);
	}
}

bool IsNormalMode()
{
	return NormalMode();
}

} // namespace bot

} // namespace devilution
