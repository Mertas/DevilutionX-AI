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
using bot::upStairKnown;
using bot::downStairKnown;
using bot::upStairMemory;
using bot::downStairMemory;
using bot::FloodWaypoint;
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





} // namespace

namespace bot {
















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





// ===== Tick phases =====





/** @brief First tick of a run: load the learned strategy and write the opening checkpoint. */
















bool IsNormalMode()
{
	return NormalMode();
}

} // namespace bot

} // namespace devilution
