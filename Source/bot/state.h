/**
 * @file bot/state.h
 *
 * The bot's shared state. It starts small on purpose: one global at a time moves here, so a
 * module can be split off without rewriting the whole bot.
 */
#pragma once

#include <array>

#include "engine/direction.hpp"
#include "engine/point.hpp"

namespace devilution::bot {

/** @brief Game ticks since the bot started; the clock every other timer is measured in. */
/** @brief Deepest floor in Hellfire; plain Diablo stops at 16 (see BotMaxLevel() in settings). */
constexpr int MaxDungeonLevel = 24;
/** @brief Strategies the bot learns between. */
constexpr int ArmCount = 3;
/** @brief Ticks in one learning epoch. */
constexpr int EpochTicks = 600;

/** @brief Scrolls of town portal the bot keeps for the trip home. */
constexpr int PortalScrollsWanted = 2;

/** @brief Purse the bot tops up from the stash before a town visit. */
constexpr int StashWithdrawTarget = 2500;

/** @brief Gold the purse keeps back so the next trip can pay for potions and repairs. */
constexpr int StashGoldReserve = 1500;

/**
 * @brief The three passes over a floor, in the order the player asked for them.
 *
 * Clear: kill every monster the hero can walk to and reveal the floor (barrels that stand on
 * the route are smashed by the router on the way). Loot: every item on the ground, every
 * chest, bookcase, sarcophagus and barrel. Quests: the floor's quest work. Done: the stairs.
 */
enum class FloorPhase : int {
	Clear = 0,
	Loot = 1,
	Quests = 2,
	Done = 3,
};

const char *FloorPhaseName(FloorPhase phase);
extern FloorPhase floorPhase;
extern int lastQuestOrderTick;   ///< last tick a quest errand actually issued an order
extern int floorPhaseSince;
extern int floorPhaseLevel;
void ResetFloorPhase(const char *why);
void SetFloorPhase(FloorPhase phase, const char *why);

// The caps below keep a pass from becoming a way of life. A pass that runs into its cap hands the
// floor to the next one, so a single unreachable corner can never trap the hero on one level.
constexpr int ClearPhaseLimit = 24000;   ///< hunt ticks before the loot pass takes what it can
constexpr int LootPhaseLimit = 12000;    ///< loot ticks before the quests get their turn
constexpr int QuestPhaseLimit = 8000;    ///< quest ticks before the stairs win
constexpr int DefenseRadius = 6;         ///< in loot/quests a farther monster is not chased

/** @brief Set when equipping a better piece put the old one in the pack: sell it next trip. */
extern bool gearSaleWanted;

/** @brief The pack is full: loot no longer fits and a town trip is due. */
extern bool packFull;

/** @brief Directions in the order the walkpath codes use. */
extern const std::array<Direction, 8> AllDirections;

/** @brief A walk order was given this tick; the stuck watchdogs read it. */
extern bool wantsMove;

constexpr int ShopVisitLimit = 3000;
constexpr int ShopRetryDelay = 1200;
constexpr int ShopKeyDelay = 4;

/** @brief Loot and chests wait while a monster stands this close: fight first, collect after. */
constexpr int LootSafeRadius = 3;

/**
 * @brief In the clear pass a pile this close is taken right away, before the sweep moves on.
 *
 * The bow kills from up to eight tiles, so the drop of a fight the hero just won can land that
 * far away; the reach has to cover it or the pack stays shut while the hero walks off to an
 * unexplored corner and leaves the corpse's loot behind.
 */
constexpr int ClearLootReach = 10;

/** @brief Ticks a pickup that is already under way keeps the tick (only a melee monster breaks it). */
constexpr int PickupCommitTicks = 90;

/**
 * @brief Upper bound on how long one mission owns the decision.
 *
 * The mission normally ends when its goal is finished (the monster dies, the pile is picked up);
 * this is only the safety cap for a goal that turns out to be unreachable. It must be generous -
 * a few seconds was not enough for a walk across a room.
 */
constexpr int MissionTicks = 900;

/** @brief Ticks after any order during which the bot does not re-decide (unless a monster is adjacent). */
constexpr int OrderHoldTicks = 6;

/** @brief Ticks after a fight during which the floor sweep issues no object or loot orders.
 *
 * Long enough that the sweep does not flip-flop orders with an ongoing fight, short enough
 * that the hero does not idle after every kill: the mission lock and the chase test already
 * carry the anti-flip-flop duty this hold used to do alone at 45. */
constexpr int CombatSweepHoldTicks = 12;

/** @brief How long one kind of sweep work (loot or furniture) is kept before re-choosing. */
constexpr int SweepFocusTicks = 150;

// Potion and mana stock goals are live Gameplay options now (Settings -> Gameplay,
// core ones also in the ESC Bot Settings menu): BotPotionStock() / BotManaStock()
// in bot/settings.h, defaults 15 and 10 as before.

/** @brief From this character level the bot rushes down instead of sweeping. */
constexpr int RushLevel = 15;
/** @brief The floor the rush stops at: from here on the floors are swept normally again. */
constexpr int RushStopLevel = 4;
/** @brief In a rush only work this close to the hero is worth stopping for. */
constexpr int RushLocalRadius = 4;

/** @brief Furniture this close is finished before the rest of the floor is searched. */
constexpr int LocalWorkRadius = 12;

/**
 * @brief The loot pass owns the whole floor.
 *
 * This is not a radius, it is "as far as the walk can go": on a big level the far corner is
 * 1000-1200 steps away by corridor, and the old 200 silently wrote that half of the floor off
 * ("far=25" for every container left, then "looted" and down the stairs).
 */
constexpr int LootReachAll = 3000;

/** @brief Ticks the loot queue may spend on one target without getting closer before dropping it. */
constexpr int LootStuckTicks = 600;
/** @brief How long a dropped loot target stays written off. */
constexpr int LootIgnoreTicks = 3000;

/** @brief How long a monster that hit the hero stays the priority target. */
constexpr int AttackerMemory = 900;

constexpr int IdentifyCost = 100;
// The gold reserve kept back while shopping is BotGoldReserve() in bot/settings.h (default 250).

// The upgrade gear-score margin is BotUpgradeMargin() in bot/settings.h (default 15).

/** @brief The bot was started from the in-game panel instead of the DEVX_BOT variable. */
extern bool runtimeBotActive;
/** @brief The player pressed "Stop bot" in the panel: the bot stands down until started again. */
extern bool runtimeBotStopped;

/** @brief A death asked for a fresh world with the same hero (the launcher loop restarts). */
bool ConsumeGameRestart();
void RequestGameRestart();

/** @brief A death asked for a new game with the same hero (the hero dialog answers itself). */
bool ConsumeAutoNewGame();
void RequestAutoNewGame();

/** @brief True while a new game was requested and not yet answered by the hero dialog. */
bool AutoNewGamePending();

/** @brief Forget the previous run's orders and flags (set when a new game is built). */
bool ConsumeStateReset();
void RequestStateReset();
/** @brief ...and it wants a real game (hero, saves, town), like DEVX_BOT=normal. */
extern bool runtimeNormalMode;

/** @brief Start the bot on the game that is already running (the panel's Start button). */
void StartRuntimeBot();

extern bool wantTown;
extern bool wantDescend;

/**
 * @brief A one-shot order given from the floor HUD.
 *
 * NextLevel: walk down one floor and hand the hero back to the floor plan. Town: leave for town
 * (the portal scroll if the belt has one, otherwise the stairs up and the walk home).
 */
enum class ManualOrder { None, NextLevel, Town };

/** @brief The standing order from the floor HUD, if any. It is not a mode: it lasts one floor. */
extern ManualOrder manualOrder;
/** @brief Floor the order was given on; arriving on another floor counts as done. */
extern int manualOrderLevel;

extern int townStartTick;
/** @brief Deepest floor reached this run: the town trip returns here. */
extern int savedLevel;

/** @brief Orders that actually did something; the stuck watchdogs read it. */
extern int usefulActions;

// The run's target depth is BotTargetLevel() in bot/settings.h (default 16,
// Diablo's lair; DEVX_BOT_GOAL seeds the option once at startup).

extern bool goalReached;

constexpr int StairHardLimit = 9000;

extern int stairIssuedTick;

extern int stepsTaken;

extern int stepsRefused;

extern int heartbeat;
/** @brief Tile jumps landed without a walk animation (the "the bot teleports" report). */
extern int teleports;

extern int attacksMade;

/** @brief Attack spells actually cast: attacksMade counts orders of any kind, this counts shots. */
extern int spellsCast;

extern int descents;

/** @brief Monsters the hero has killed since the bot started; the run's headline number. */
/** @brief Supervisor economy: the watching player's essence purse (see bot/supervisor.h). */
extern int essence;

/** @brief Kills since the last hero death; every 25th pays a streak bonus. */
extern int killStreak;

/** @brief Second winds bought this hero, spent or standing. */
extern int secondWinds;

/** @brief Rage bargain: while ticks < rageUntilTick the hero hunts monsters only. */
extern int rageUntilTick;

/** @brief Magnet bargain: kills left whose loot is vacuumed en route, and the expiry tick. */
extern int magnetKillsLeft;
extern int magnetUntilTick;

/** @brief A bought second wind waiting for the next death. */
extern bool secondWindArmed;

/** @brief The boss fight the supervisor has bet on, if any, and the stake riding on it. */
extern bool fightTracked;
extern int fightMonsterId;
extern int fightStake;
extern int fightStartTick;
extern int fightLevel;

/** @brief The descend count and level last paid the clean-floor bonus (paid once each). */
extern int cleanFloorPaidDescents;
extern int cleanFloorPaidLevel;

extern int kills;

/** @brief Times the router gave up on a goal; a stuck counter for the floor hud. */
extern int noRoutes;

extern int levelTicks;

extern int quietTicks;

extern int lastCoveredTiles;

extern Point orderAt;

extern int swingsLanded;

extern int swingsIntoAir;

extern bool demoFinished;

extern const char *orderKind;

extern const char *lastOrderWhy;

extern int sweptTripLevel;

extern int stairOrderTick;

extern int stairBestDist;

extern Point stairGoal;

constexpr int NewLvlGrace = 600;

extern bool skipSweepAfterTown;
/** @brief Level tick after which the "back from town, head for the stairs" shortcut expires. */
extern int skipSweepUntil;
/** @brief How long the shortcut outranks the sweep after a town trip (about ten seconds). */
constexpr int SkipSweepTicks = 600;

extern bool townLeaveSwept;

constexpr int StairGiveUpTicks = 1200;

extern bool wentToTown;

extern int stallNewLvlHeartbeat;

extern int deathStreak;

extern int deathLevel;

extern int levelStartTick;

extern int lastCombatTick;

extern int lastLevel;

extern int lastPlayerLevel;

extern int stairsGuard;

extern int lastSaveTick;

extern int stallTicks;

extern int attackedMonster;

extern const char *townReason;

extern int loopMonster;

extern int loopMonsterHits;

extern int noProgressCount;

extern int lastCoverTick;

extern Point progressAnchor;

extern int progressAnchorTick;

extern int progressCover;

extern int progressAttacks;

extern int progressUseful;

extern Point lastPosition;

extern int swingTarget;
/** @brief Target of the last bow order and when it was given (one order per shot). */
extern int shootTarget;
extern int shootTick;
/** @brief Tick of the last sidestep taken to line up a shot (kept apart so she does not dance). */
extern int shootSpotTick;
/** @brief The last arrow: its monster's blood, the tick, the flight time and the two ends of the line. */
extern int shotHitsBefore;
extern int shotAtTick;
extern int shotFlightTicks;
extern Point shotFrom;
extern Point shotAimTile;

extern Point lastLoopPosition;

extern int circlingUntilTick;

extern Point stillPosition;

extern int stillSinceTick;

extern int descentHeldSince;

extern bool holdReported;

extern int sweptSince;

// The sweep chase radius is BotAttackRadius() in bot/settings.h (default 40).

/**
 * @brief Monsters left on the floor at which the clear pass turns into a hunt to the last body.
 *
 * A floor this empty used to be handed straight to the loot pass: the hero walked off to the
 * chests with a straggler still breathing, and the arena hall never opened because its portal
 * waits for the last corpse. The last few are a job while the router can still reach them.
 */
constexpr int FewMonstersLeft = 10;

constexpr int AttackLoopTicks = 240;

extern int loopSince;

/** @brief Tile the loop guard last saw the target on (a moving target resets the timer). */
extern Point loopMonsterTile;

extern int swingHitsBefore;

/** @brief Tile the monster stood on when the swing was ordered (a moving target is not a miss). */
extern Point swingTile;

extern int swingAtTick;

extern int chaseTarget;

constexpr int ConfineTicks = 1000;

extern int airWatchBase;

extern int airWatchTick;

extern std::array<Point, 5> bounceTrail;

extern int bounceTrailCount;

extern int bounceHits;

extern Point walkStuckPosition;

extern int walkStuckTicks;

constexpr int WalkStuckLimit = 40;

extern int animFrozenFrame;

extern int animFrozenCounter;

extern int animFrozenSinceTick;

extern Point circlingPosition;

constexpr uint16_t VisitLimit = 40;

constexpr int CircleBreakTicks = 300;

extern int laps;

extern int actionGuardTicks;

extern Point actionGuardPosition;

extern int pmodeGuardTicks;

extern Point pmodeGuardPosition;

constexpr int PModeGuardTicks = 480;

constexpr int XpStallTicks = 6000;

constexpr int StillLimit = 400;

constexpr int StallLimit = 40;

constexpr int ChaseProgressTicks = 600;

extern int chaseProgressMonster;

extern int chaseBestDistance;

extern int chaseProgressTick;

constexpr int SaveInterval = 1200;

extern int grindFloor;

extern int grindHeroLevel;

constexpr int HealRetryTicks = 3000;

constexpr int RestockRetryTicks = 6000;

constexpr int LevelLimit = 12000;

/**
 * @brief How long loot on the floor may hold the stairs.
 *
 * A floor is left only when it has nothing left to collect, but a chest the hero cannot reach
 * or a pile the pack keeps writing off must never seal a floor forever: past this many ticks
 * the descent goes through and the trace says how much was still lying there.
 */
constexpr int LootHoldLimit = 30000;

constexpr int DescentHoldLimit = 900;

/** @brief Ticks a "floor swept" verdict must hold before the stairs are taken. */
constexpr int SweepConfirmTicks = 90;

constexpr int ExploreStallTicks = 4000;
constexpr int ClearStallTicks = 1500;    ///< Clear pass ticks with nothing to kill and no new ground before the loot pass

extern int lastPotionTick;

constexpr int ThreatInterruptRadius = 8;

constexpr int DeathsBeforeNewGame = 3;

extern int lootStuckSince;
extern bool lootHopelessReported;

/** @brief Ticks loot may stay unreachable before the floor counts as swept. */
constexpr int LootGiveUpTicks = 1800;

extern int ticks;

/** @brief Deaths this run: the strategy score is punished for them. */
extern int deaths;

} // namespace devilution::bot
