/**
 * @file bot/state.cpp
 *
 * Definitions of the shared state.
 */
#include "bot/shops.h"
#include "bot/state.h"

namespace devilution::bot {

bool wantTown = false;
bool wantDescend = false;
int townStartTick = 0;
int savedLevel = 1;

int usefulActions = 0;

bool goalReached = false;

int stairIssuedTick = 0;    // tick the walk order was given: hard safety cap

int stepsTaken = 0;

int stepsRefused = 0;

int heartbeat = 0;

int attacksMade = 0;

int descents = 0;

int levelTicks = 0;

int quietTicks = 0;

int lastCoveredTiles = -1;   // highest cov seen on this floor

Point orderAt = { -1, -1 };

int swingsLanded = 0;

int swingsIntoAir = 0;

bool demoFinished = false;

const char *orderKind = "idle";

const char *lastOrderWhy = "start";

int ticks = 0;
int deaths = 0;
bool gearSaleWanted = false;
bool packFull = false;

const std::array<Direction, 8> AllDirections { Direction::South, Direction::SouthWest, Direction::West, Direction::NorthWest,
	Direction::North, Direction::NorthEast, Direction::East, Direction::SouthEast };

bool wantsMove = false;

ShopVisit shop;
bool townSoldOut = false;
bool townPotionsDone = false;
bool townUpgradeDone = false;
bool townHealDone = false;
bool townIdentifyDone = false;
bool townSellMiscDone = false;
bool townRepairDone = false;
bool townStashDone = false;
int shopRetryTick = 0;
int healFailedTick = -1;
int restockFailedTick = -1;

} // namespace devilution::bot
