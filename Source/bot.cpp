#include "bot.h"
#include "bot/tick.h"
#include "bot/trace.h"
#include "bot/watchdog.h"
#include "bot/loot.h"
#include "bot/combat.h"
#include "bot/diag.h"
#include "bot/doors.h"
#include "bot/explore.h"
#include "bot/monsters.h"
#include "bot/items.h"
#include "bot/level.h"
#include "bot/move.h"
#include "bot/objects.h"
#include "bot/pickup.h"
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
using bot::NoteOrder;
using bot::MaybeGoTown;
using bot::Tick;
using bot::OnFirstTick;
using bot::HandleDeath;
using bot::RunTestHooks;
using bot::UpdateMovementWatchdogs;
using bot::UpdateStuckWatchdogs;
using bot::BreakStuckAnimations;
using bot::UpdateSwingVerdict;
using bot::NormalModeUpkeep;
using bot::UpdateHeroUpkeep;
using bot::MarkSeenTiles;
using bot::BeginWallFollow;
using bot::SellPrice;
using bot::IsBusy;
using bot::IsTownPortalTile;
using bot::TownPortalOnThisFloor;
using bot::ticks;
using bot::visitedMap;
using bot::blockedMap;
using bot::IsVisited;
using bot::MarkVisited;
using bot::IsBlocked;
using bot::MarkBlocked;
using bot::MarkBlockedRegion;
using bot::VisitedTiles;
using bot::CanStep;
using bot::IsUnwantedStair;
using bot::IsBarrelBlocker;
using bot::IsLevelTrigger;
using bot::FindExplorationTarget;
using bot::WallFollowStep;
using bot::WanderStep;
using bot::GetBarrelIndex;
using bot::SmashBarrel;
using bot::IsLootableObject;
using bot::FindLootableObject;
using bot::FindBarrelToSmash;
using bot::HasWorkLeft;
using bot::OperateNearbyObject;
using bot::PickUpNearby;
using bot::DeathsBeforeNewGame;
using bot::ThreatInterruptRadius;
using bot::lastPotionTick;
using bot::ExploreStallTicks;
using bot::DescentHoldLimit;
using bot::LevelLimit;
using bot::RestockRetryTicks;
using bot::HealRetryTicks;
using bot::grindHeroLevel;
using bot::grindFloor;
using bot::SaveInterval;
using bot::chaseProgressTick;
using bot::chaseBestDistance;
using bot::chaseProgressMonster;
using bot::ChaseProgressTicks;
using bot::StallLimit;
using bot::StillLimit;
using bot::XpStallTicks;
using bot::PModeGuardTicks;
using bot::pmodeGuardPosition;
using bot::pmodeGuardTicks;
using bot::actionGuardPosition;
using bot::actionGuardTicks;
using bot::laps;
using bot::CircleBreakTicks;
using bot::VisitLimit;
using bot::circlingPosition;
using bot::animFrozenSinceTick;
using bot::animFrozenCounter;
using bot::animFrozenFrame;
using bot::WalkStuckLimit;
using bot::walkStuckTicks;
using bot::walkStuckPosition;
using bot::bounceHits;
using bot::bounceTrailCount;
using bot::bounceTrail;
using bot::airWatchTick;
using bot::airWatchBase;
using bot::ConfineTicks;
using bot::chaseTarget;
using bot::swingAtTick;
using bot::swingHitsBefore;
using bot::loopSince;
using bot::AttackLoopTicks;
using bot::AttackRadius;
using bot::tileVisits;
using bot::target;
using bot::sweptSince;
using bot::holdReported;
using bot::descentHeldSince;
using bot::stillSinceTick;
using bot::stillPosition;
using bot::circlingUntilTick;
using bot::lastLoopPosition;
using bot::swingTarget;
using bot::lastPosition;
using bot::progressUseful;
using bot::progressAttacks;
using bot::progressCover;
using bot::progressAnchorTick;
using bot::progressAnchor;
using bot::lastCoverTick;
using bot::noProgressCount;
using bot::loopMonsterHits;
using bot::loopMonster;
using bot::townReason;
using bot::attackedMonster;
using bot::stallTicks;
using bot::lastSaveTick;
using bot::stairsGuard;
using bot::lastPlayerLevel;
using bot::lastLevel;
using bot::lastCombatTick;
using bot::levelStartTick;
using bot::deathLevel;
using bot::deathStreak;
using bot::stallNewLvlHeartbeat;
using bot::wentToTown;
using bot::StairGiveUpTicks;
using bot::townLeaveSwept;
using bot::skipSweepAfterTown;
using bot::NewLvlGrace;
using bot::stairGoal;
using bot::stairBestDist;
using bot::stairOrderTick;
using bot::sweptTripLevel;
using bot::lastOrderWhy;
using bot::orderKind;
using bot::demoFinished;
using bot::swingsIntoAir;
using bot::swingsLanded;
using bot::orderAt;
using bot::lastCoveredTiles;
using bot::quietTicks;
using bot::levelTicks;
using bot::descents;
using bot::attacksMade;
using bot::heartbeat;
using bot::stepsRefused;
using bot::stepsTaken;
using bot::DumpAutomap;
using bot::TraceHeartbeat;
using bot::TracePerception;
using bot::TraceWork;
using bot::TraceState;
using bot::FinishDemo;
using bot::LootLeft;
using bot::IgnorePickup;
using bot::pickupTarget;
using bot::pickupSince;
using bot::pickupFrom;
using bot::pickupIgnored;
using bot::pickupIgnoredAt;
using bot::pickupIgnoreUntil;
using bot::pickupNoRoomUntil;
using bot::SafeToSave;
using bot::Autosave;
using bot::BackupSaveSlot;
using bot::RestoreSaveSlot;
using bot::OpenTownPortal;
using bot::GoTown;
using bot::CheckPendingLevelChange;
using bot::StartFreshGame;
using bot::SettleForLevelChange;
using bot::FinishFloor;
using bot::HandleLevelChange;
using bot::ArmedSaveSlot;
using bot::BeltHasRoom;
using bot::DrinkHealPotion;
using bot::CastScrollAt;
using bot::CountBeltPotions;
using bot::CompactInventory;
using bot::WearIfBetter;
using bot::RaiseAttribute;
using bot::SpendStatPoints;
using bot::StatPlanFor;
using bot::StockBelt;
using bot::WearBestGear;
using bot::FindScrollSlot;
using bot::containerIgnored;
using bot::containerIgnoreUntil;
using bot::OperateAttemptLimit;
using bot::operateAttempts;
using bot::operateAttempted;
using bot::exploreGoal;
using bot::exploreGoalTries;
using bot::exploreGoalSince;
using bot::ExploreGoalTriesLimit;
using bot::ExploreGoalTicks;
using bot::wanderDir;
using bot::BeginStep;
using bot::StepAway;
using bot::IsForbiddenUnique;
using bot::GetDoorIndex;
using bot::FindClosedDoor;
using bot::OperateDoor;
using bot::DoorClosed;
using bot::usefulActions;
using bot::lastDoorIndex;
using bot::doorAttempts;
using bot::doorIgnored;
using bot::doorIgnoreUntil;
using bot::lastOpenedDoorIndex;
using bot::lastOpenedDoorTick;
using bot::lastOpenedDoorTile;
using bot::LiveMonsterCount;
using bot::NearbyMonsters;
using bot::ThreatWithin;
using bot::ChooseTarget;
using bot::AttackOrApproach;
using bot::CanMeleeAttack;
using bot::FleeStep;
using bot::StepOffOwnTile;
using bot::IsMonsterDead;
using bot::WalkReachable;
using bot::DirectionForWalkCode;
using bot::WalkCode;
using bot::lastMovedDir;
using bot::WallFollowRunTicks;
using bot::WallFollowSteps;
using bot::wallHeading;
using bot::wallFollowUntil;
using bot::wallTrailCount;
using bot::wallTrail;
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
using bot::TownErrand;
using bot::ServeTown;
using bot::ResetTownTasks;
using bot::NormalMode;
using bot::ReadBook;
using bot::QuestErrand;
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
using bot::TownStayMax;
using bot::StairHardLimit;
using bot::goalReached;
using bot::TargetDungeonLevel;
using bot::stairIssuedTick;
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

/** @brief How far the bot is willing to walk to reach a monster. */

/** @brief A monster this close breaks whatever route the hero is walking. */

/** @brief Ticks without movement before the current target is considered blocked. */

/**
 * @brief Fallback: leave a level the bot has been unable to finish for this long.
 *
 * Only a last resort now that the stairs wait for a swept floor. At the K=1 pace (~100
 * ticks/s) this is about five minutes, enough for a full sweep plus the fights on the way;
 * the old seventy-two seconds cut most floors in half.
 */

/** @brief Deepest Diablo level; below it the bot keeps going down, at it the dungeon wraps. */
/** @brief Depth this run is aiming for: normal mode stops here, goes home and idles. */
/** @brief Set once the target depth has been reached, so the bot does not dive past it. */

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


/** @brief Hero level last seen, so a level-up is noticed and reported. */

/// Floor whose cleared sweep already earned a walk to town.
/** @brief Hero level last seen, so a level-up is noticed and reported. */


/** @brief Tick the descent was first blocked by nearby monsters (-1 = not blocked). */
/** @brief Tick the floor first counted as swept (no frontier, no loot left), -1 if not. */
/** @brief Chase-progress bookkeeping: the chased monster, its best distance, and when that improved. */
/** @brief How long a chase may fail to close before the monster is left alone for a while. */
/**
 * @brief "Not getting anywhere" watchdog.
 *
 * Coverage, blows landed and useful actions are the three ways progress shows on a floor.
 * When none of them moves for a while and the hero has not left a small area, the spot is a
 * trap - a monster that cannot be closed with, a corner the planner cannot leave, a doorway
 * dance - and waiting for the floor timer just circles for twenty minutes. The trap is broken
 * by ignoring every nearby monster and crawling out along a wall.
 */
/** @brief Air-swing watchdog window: the miss counter and when the window opened. */
/**
 * @brief Direction the hero actually moved last tick, and the monster that walk served.
 *
 * Two routes of equal length round a wall flip their first step every time the hero
 * changes tile: the plan is rebuilt from the new tile, the tie breaks the other way, and
 * the hero paces between two tiles in front of a door while every progress counter says
 * she is walking. Re-issuing the step she already took breaks that loop.
 */
/**
 * @brief Last few tiles the hero entered, and how often that was a two-tile ping-pong.
 *
 * The bot used to pace A -> B -> A -> B in a doorway while every progress counter looked
 * healthy: the route was re-planned from the new tile, the tie broke the other way, and the
 * hero stepped back. Spotting that pattern early is cheaper than the 40-visit circling
 * counter, which only fires after the floor has been circled for a long time.
 */

/** @brief How long one wall-follow run lasts before the trail is forgotten. */
/** @brief Tiles one wall-follow run remembers before it starts over. */
/** @brief Heading of the current wall-follow crawl, the tiles it walked, and when to reset. */
/** @brief What the bot last ordered, so a trace slice shows the goal, not just the walk. */
/** @brief Human-readable reason for the current order (stairs, goal reached, errand...). */
/**
 * @brief Tile the hero keeps trying to leave while the walk animation runs, and for how long.
 *
 * A step refused by something that moved onto the next tile leaves the hero repeating the
 * walk animation without ever changing tiles. The bot's own stall counter only advances
 * when it orders a move this tick, and the chase branch returns before that while a monster
 * is in sight, so this counter is the one that notices the frozen walk.
 */
/** @brief Heartbeat at which a level change was first seen pending (0 = none). */
/**
 * @brief Swings that actually drained the monster they were aimed at.
 *
 * "The hero hits into nowhere" is measurable: remember the target's hit points when
 * the swing is ordered and look again a few ticks later. If the number never moved, the
 * blow went into empty floor: the monster had already stepped off the facing tile.
 */
/** @brief How often each tile was entered on the current floor, to notice circling. */
/**
 * @brief Pending floor change, carried out on foot.
 *
 * The bot does not call StartNewLvl() to travel any more: an order marks the goal,
 * Tick() walks the hero to the staircase and the engine fires its own trigger.
 */
/**
 * @brief The frontier tile the crawl is currently heading for.
 *
 * Picking the nearest unvisited tile on every single tick looked like random
 * walking: the nearest tile changes with each step, so the hero turned back
 * halfway through a room and crossed ground it had already covered. One goal is
 * held until it is reached, and only then is the next nearest frontier taken.
 */
/** Loot that cannot be reached (behind a wall, under a counter) must not freeze the bot. */
/**
 * @brief Tile of the pile the bot gave up on.
 *
 * Item slots are recycled the moment a pile is taken, so an index alone can point at a
 * different item a tick later. The position keeps the "leave this pile alone" decision
 * attached to the pile itself.
 */
/**
 * @brief Ticks during which no pickup is attempted because the pack cannot take one.
 *
 * A pile the pack has no room for stays on the floor, and a per-pile ignore was not enough:
 * with two such piles on one floor the bot forgot the first when it gave up on the second
 * and re-tried them in a loop ("no room in the pack" twice a second). The condition is the
 * pack, not the pile, so the whole pickup step waits.
 */
/** @brief True while loot is being left behind for lack of pack space: earns a town trip. */
/** Door that keeps being operated without opening, and the tile to avoid for a while. */
/** Container the bot could not reach, and how long to leave it alone. */
/** @brief Same object operated repeatedly without it reacting (a rack/body with no handler). */
/** @brief Deaths survived in this run (the endless bot gets back up and keeps going). */
/** @brief Full descents from level 16 back to level 1. */
/** @brief Set once the demo summary is written; the bot stops touching the player. */
/** Number of ticks a pending action has stayed unresolved without moving the player. */
/** @brief Animation the engine never finishes (stalled chop, walk into a corner), and for how long. */
/** @brief Adjacent monster whose attacks never land, and the hit points the fight started with. */
/** Ticks of standing still inside one animation before the bot breaks it off. */
/** Ticks of hammering one adjacent monster without a single hit point lost. */
/**
 * @brief Ticks without any experience before the floor is written off.
 *
 * Experience only comes from kills: a couple of minutes of a flat counter is the loop the
 * player sees (circling, fighting nothing that dies, a stuck shop errand). At the bot's pace
 * this is roughly two minutes.
 */

// ===== Strategy learning =====
/** @brief Tiles the bot has already walked over on the current level. */

// ===== Exploration =====



/**
 * @brief Frontier the bot has already failed to route to on this floor.
 *
 * Without this the nearest unvisited tile keeps being the same unreachable pocket
 * (a sealed room, a door with no key): every tick the search hands it out again,
 * the route fails again and the hero wanders off in a new direction. Marking the
 * failure keeps the floor crawl moving forward.
 */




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


// ===== Signals and tracing =====

// ===== Movement =====




/**
 * @brief Door state value used by the engine (objects.cpp DOOR_CLOSED).
 *
 * A door's _oSolidFlag never changes: every door is "solid" in the object table even
 * while it stands open. The state lives in _oVar4, and only a closed door is worth an
 * operate order. Pressing "operate" on an open door closes it again, which is how the
 * bot ended up toggling a doorway shut against a monster and then reporting that the
 * door would not open.
 */

/** @brief The index of the shut door on @p position, -1 when there is none. */
// ===== Objects and doors =====







/** @brief Door operated a moment ago: operating it again would close it. */
/** @brief Tile of that door: the hero walks into it instead of re-planning around it. */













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






/** @brief Walk up to a chest or a sarcophagus and open it, like a player clicking on it. */

/** @brief Monsters that are a threat right now: awake and hunting, or close enough to bite. */

// ===== Combat helpers =====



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



// ===== Normal mode: a real game with saves, town trips and shops =====

/** @brief Longest town visit; a shop with nothing to offer releases the bot even if it stayed quiet. */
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
/** @brief The supervisor's rolling copy of the last good save, used when slot 9 is stripped. */
/** @brief Clean save written while the hero still wears the gear, for the restore path. */
/** @brief Ticks between automatic saves (about a minute of play at 20 fps). */
/** @brief Deaths in a row before the hero drops the save and starts over. */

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
/** @brief Set when the hero actually leaves the dungeon for town (not on the first descent). */
/** @brief Whether the floor was already finished when the town trip started. */
/** @brief Deaths in a row since the last descent. */
/** @brief Level the last death happened on (-1 = none). */
/**
 * @brief Floor the bot farms after two deaths on one level, and the hero level that ends it.
 *
 * The third death on the same checkpoint makes the launcher start a new game, which throws
 * the character away. Farming the floor above (a town round trip respawns it) until a
 * level-up is the cheap way to make the next dive survivable.
 */
/** @brief Consecutive "no progress" breakouts without any gain. */
/** @brief Tick the current town visit started on. */
/** @brief Tick of the last autosave. */


/// Tick of the last belt potion drunk in the field, so the hero does not gulp the whole belt.




/** @brief Write the save file the bot reloads after a death. */

/** @brief True when neither hand holds anything; defined below. */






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




/** @brief Frames between two keystrokes: the counter has to appear and scroll like a real one. */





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
 * @brief Value of the worn piece the candidate would replace.
 *
 * For rings and hands the *weaker* of the two spots is the one an upgrade replaces, so
 * that is the value to beat: a second ring only has to beat the worse ring, not the better.
 * @return -1 when the item has nowhere to go as things stand.
 */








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
constexpr int RestockGold = 250;        // below this the counters cannot help, so the trip is pointless















/** @brief Walk to the closest item lying on the floor and pick it up.
 *
 * Without this the hero never owns anything to sell, so the whole town economy
 * (potions, upgrades) has no gold behind it.
 */
/** @brief Reach, in tiles, the sweep is willing to walk for loot. */

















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

/** @brief How long the bot keeps trying to reach the stairs before it forces the level change. */

/** @brief Absolute cap on one walk order, even while progress keeps refreshing the clock. */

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





} // namespace

namespace bot {

/** @brief True when DEVX_BOT asks for a real game (hero, saves, town trips) instead of the demo. */
bool NormalMode()
{
	static const bool normal = []() {
		const char *mode = std::getenv("DEVX_BOT");
		return mode != nullptr && std::strncmp(mode, "normal", 6) == 0;
	}();
	return normal;
}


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


/** @brief Start one step in @p dir: the engine animates it from player.walkpath. */
void BeginStep(Player &player, Direction dir, Point goal)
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


/** @brief True when the tile may be entered only after its barrel is smashed. */
bool IsBarrelBlocker(Point position)
{
	int index = -1;
	return GetBarrelIndex(position, index);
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



// ===== Tick phases =====





/** @brief First tick of a run: load the learned strategy and write the opening checkpoint. */
















bool IsNormalMode()
{
	return NormalMode();
}

} // namespace bot

} // namespace devilution
