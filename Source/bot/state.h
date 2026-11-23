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
/** @brief Deepest Diablo level; below it the dungeon wraps back to the top. */
constexpr int MaxDungeonLevel = 16;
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

/** @brief Ticks after a fight during which the floor sweep issues no object or loot orders. */
constexpr int CombatSweepHoldTicks = 45;

/** @brief How long one kind of sweep work (loot or furniture) is kept before re-choosing. */
constexpr int SweepFocusTicks = 150;

/** @brief Healing potions the town visit stocks up to (belt and pack together). */
constexpr int PotionStockGoal = 15;

/** @brief From this character level the bot rushes down instead of sweeping. */
constexpr int RushLevel = 15;
/** @brief The floor the rush stops at: from here on the floors are swept normally again. */
constexpr int RushStopLevel = 4;
/** @brief In a rush only work this close to the hero is worth stopping for. */
constexpr int RushLocalRadius = 4;

/** @brief Furniture this close is finished before the rest of the floor is searched. */
constexpr int LocalWorkRadius = 12;

/** @brief How long a monster that hit the hero stays the priority target. */
constexpr int AttackerMemory = 900;

constexpr int IdentifyCost = 100;
constexpr int GoldReserve = 250;

/** @brief Gear-score gain a shop piece must show before it is worth a purchase. */
constexpr int UpgradeMargin = 15;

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
extern int townStartTick;
/** @brief Deepest floor reached this run: the town trip returns here. */
extern int savedLevel;

/** @brief Orders that actually did something; the stuck watchdogs read it. */
extern int usefulActions;

/** @brief Deepest floor the run aims for; DEVX_BOT_GOAL overrides it (default 16, Diablo's lair). */
extern int TargetDungeonLevel;

extern bool goalReached;

constexpr int StairHardLimit = 9000;

extern int stairIssuedTick;

extern int stepsTaken;

extern int stepsRefused;

extern int heartbeat;

extern int attacksMade;

extern int descents;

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

extern Point lastLoopPosition;

extern int circlingUntilTick;

extern Point stillPosition;

extern int stillSinceTick;

extern int descentHeldSince;

extern bool holdReported;

extern int sweptSince;

constexpr int AttackRadius = 40;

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

constexpr int DescentHoldLimit = 900;

constexpr int ExploreStallTicks = 4000;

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
