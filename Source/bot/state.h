/**
 * @file bot/state.h
 *
 * The bot's shared state. It starts small on purpose: one global at a time moves here, so a
 * module can be split off without rewriting the whole bot.
 */
#pragma once

#include <array>

#include "engine/direction.hpp"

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

constexpr int IdentifyCost = 100;
constexpr int GoldReserve = 250;

extern bool wantTown;
extern bool wantDescend;
extern int townStartTick;
/** @brief Deepest floor reached this run: the town trip returns here. */
extern int savedLevel;

/** @brief Orders that actually did something; the stuck watchdogs read it. */
extern int usefulActions;

constexpr int TargetDungeonLevel = 10;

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

extern int ticks;

/** @brief Deaths this run: the strategy score is punished for them. */
extern int deaths;

} // namespace devilution::bot
