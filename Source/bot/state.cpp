/**
 * @file bot/state.cpp
 *
 * Definitions of the shared state.
 */
#include "bot/shops.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"

namespace devilution::bot {

bool runtimeBotActive = false;   // "Start bot" clicked in game
bool runtimeBotStopped = false;  // "Stop bot" clicked in game

namespace {
bool gameRestartWanted = false;
bool autoNewGameWanted = false;
bool stateResetWanted = false;
} // namespace
bool runtimeNormalMode = false;

bool wantTown = false;
bool wantDescend = false;
ManualOrder manualOrder = ManualOrder::None;
int manualOrderLevel = -1;
int townStartTick = 0;
int savedLevel = 1;

int usefulActions = 0;

bool goalReached = false;

int stairIssuedTick = 0;    // tick the walk order was given: hard safety cap

int stepsTaken = 0;

int stepsRefused = 0;

int heartbeat = 0;
int teleports = 0;

int attacksMade = 0;
int spellsCast = 0;

int descents = 0;
int essence = BotSupervisorEssenceStart;
int killStreak;
int secondWinds;
int rageUntilTick;
int magnetKillsLeft;
int magnetUntilTick;
bool secondWindArmed;
bool fightTracked;
int fightMonsterId;
int fightStake;
int fightStartTick;
int fightLevel;
int cleanFloorPaidDescents = -1;
int cleanFloorPaidLevel = -1;
int kills = 0;
int noRoutes = 0;

int levelTicks = 0;

int quietTicks = 0;

int lastCoveredTiles = -1;   // highest cov seen on this floor

Point orderAt = { -1, -1 };

int swingsLanded = 0;

int swingsIntoAir = 0;

bool demoFinished = false;

const char *orderKind = "idle";

const char *lastOrderWhy = "start";

int sweptTripLevel = -1;

int stairOrderTick = 0;

int stairBestDist = 1 << 20;

Point stairGoal {};

bool skipSweepAfterTown = false;
int skipSweepUntil = 0;

bool townLeaveSwept = false;

bool wentToTown = false;

int stallNewLvlHeartbeat = 0;

int deathStreak = 0;

int deathLevel = -1;

int levelStartTick = 0;

int lastCombatTick = 0;

int lastLevel = -1;

int lastPlayerLevel = -1;

int stairsGuard = 0;

int lastSaveTick = 0;

int stallTicks = 0;

int attackedMonster = -1;

const char *townReason = "";

int loopMonster = -1;

int loopMonsterHits = 0;

int noProgressCount = 0;

int lastCoverTick = 0;       // when cov last grew: the floor timer only cuts a floor that stopped growing

Point progressAnchor { -1, -1 };

int progressAnchorTick = 0;

int progressCover = -1;

int progressAttacks = 0;

int progressUseful = 0;

Point lastPosition {};

int swingTarget = -1;
int shootTarget = -1;   // target of the last bow order
int shootTick = 0;      // when that order was given
int shootSpotTick = 0;  // when she last stepped aside for a clean shot
int shotHitsBefore = 0; // monster hit points when the last arrow was loosed
int shotAtTick = 0;     // when that arrow was loosed
int shotFlightTicks = 0;// how long the bot expected it to fly
Point shotFrom {-1, -1};
Point shotAimTile {-1, -1};

Point lastLoopPosition {-1, -1};

int circlingUntilTick = 0;

Point stillPosition = { -1, -1 };

int stillSinceTick = 0;

int descentHeldSince = -1;

bool holdReported = false;

int sweptSince = -1;

int loopSince = 0;

Point loopMonsterTile {};

int swingHitsBefore = 0;

Point swingTile {};

int swingAtTick = 0;

int chaseTarget = -1;

int airWatchBase = 0;

int airWatchTick = 0;

std::array<Point, 5> bounceTrail {};

int bounceTrailCount = 0;

int bounceHits = 0;

Point walkStuckPosition = { -1, -1 };

int walkStuckTicks = 0;

int animFrozenFrame = -1;

int animFrozenCounter = -1;

int animFrozenSinceTick = 0;

Point circlingPosition {-1, -1};

int laps = 0;

int actionGuardTicks = 0;

Point actionGuardPosition;

int pmodeGuardTicks = 0;

Point pmodeGuardPosition {};

int chaseProgressMonster = -1;

int chaseBestDistance = 1 << 20;

int chaseProgressTick = 0;

int grindFloor = 0;

int grindHeroLevel = 0;

int lastPotionTick = -100000;

int lootStuckSince = -1;
bool lootHopelessReported = false;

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
bool townManaDone = false;
bool townUpgradeDone = false;
bool townHealDone = false;
bool townIdentifyDone = false;
bool townSellMiscDone = false;
bool townRepairDone = false;
bool townStashDone = false;
int shopRetryTick = 0;
int healFailedTick = -1;
int restockFailedTick = -1;


bool ConsumeGameRestart()
{
	const bool wanted = gameRestartWanted;
	gameRestartWanted = false;
	return wanted;
}

void RequestGameRestart()
{
	gameRestartWanted = true;
}


bool ConsumeAutoNewGame()
{
	const bool wanted = autoNewGameWanted;
	autoNewGameWanted = false;
	return wanted;
}

void RequestAutoNewGame()
{
	autoNewGameWanted = true;
}


bool ConsumeStateReset()
{
	const bool wanted = stateResetWanted;
	stateResetWanted = false;
	return wanted;
}

void RequestStateReset()
{
	stateResetWanted = true;
}


bool AutoNewGamePending()
{
	return autoNewGameWanted;
}

// ===== Floor phases =====
//
// The floor is worked in three passes, and every pass has its own idea of "done". The old bot
// had one mixed sweep: a coin in reach cancelled a chase, a chest took the tick from a route,
// and the quest errand fought the loot for the same tick. The player sees that as a hero who
// runs back and forth and never finishes anything.

FloorPhase floorPhase = FloorPhase::Clear;
int floorPhaseSince = 0;
int lastQuestOrderTick = 0;
int floorPhaseLevel = -1;

const char *FloorPhaseName(FloorPhase phase)
{
	switch (phase) {
	case FloorPhase::Clear:
		return "clear";
	case FloorPhase::Loot:
		return "loot";
	case FloorPhase::Quests:
		return "quests";
	case FloorPhase::Done:
		return "done";
	}
	return "?";
}

void ResetFloorPhase(const char *why)
{
	floorPhase = FloorPhase::Clear;
	floorPhaseSince = ticks;
	lastQuestOrderTick = ticks;
	floorPhaseLevel = currlevel;
	TraceFmt("bot: floor phase -> clear (%s)", why);
}

void SetFloorPhase(FloorPhase phase, const char *why)
{
	if (floorPhase == phase)
		return;
	// The finished phase's duration is the number that says where a floor's time went:
	// clear/loot/quests shares, straight off the trace.
	TraceFmt("bot: floor phase %s -> %s (%s, %d ticks)", FloorPhaseName(floorPhase), FloorPhaseName(phase), why, ticks - floorPhaseSince);
	if (phase == FloorPhase::Quests)
		lastQuestOrderTick = ticks;   // the stall clock starts when the pass does
	floorPhase = phase;
	floorPhaseSince = ticks;
	floorPhaseLevel = currlevel;
}

} // namespace devilution::bot
