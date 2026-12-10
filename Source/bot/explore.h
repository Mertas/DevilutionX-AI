/**
 * @file bot/explore.h
 *
 * The memory of the floor: which tiles the hero has walked, and which ones turned out to be
 * walled off. Exploration, routing and the end-of-floor check all ask these questions.
 */
#pragma once

#include <array>
#include <cstdint>

#include "engine/point.hpp"
#include "levels/gendung.h"
#include "player.h"

namespace devilution::bot {

extern std::array<uint8_t, MAXDUNX * MAXDUNY> visitedMap;
extern std::array<uint8_t, MAXDUNX * MAXDUNY> blockedMap;
/** @brief Tick until which a tile stays out of the plans (temporary blocks). */
extern std::array<int, MAXDUNX * MAXDUNY> blockedUntil;
/** @brief How often the hero stepped on each tile: the circling detector. */
extern std::array<uint16_t, MAXDUNX * MAXDUNY> tileVisits;

bool IsVisited(Point position);
void MarkVisited(Point position);
bool IsBlocked(Point position);
void MarkBlocked(Point position);
/** @brief Keep a tile out of the plans for a while: a monster in the way is not a wall. */
void MarkBlockedFor(Point position, int duration);
void MarkBlockedRegion(Point seed);
int VisitedTiles();

/** @brief Next tile worth walking to, false when the floor has none left. */
bool FindExplorationTarget(const Player &player, Point from, Point &target);

/** @brief Step along the wall of an obstacle instead of standing still. */
bool WallFollowStep(Player &player);

/** @brief Last direction the hero actually moved in. */
extern Direction lastMovedDir;
/** @brief How long one wall-following run lasts, in ticks. */
constexpr int WallFollowRunTicks = 900;
/** @brief Directions one wall-following run has already tried. */
constexpr int WallFollowSteps = 400;
extern Direction wallHeading;
extern int wallFollowUntil;
extern int wallTrailCount;
extern std::array<uint8_t, MAXDUNX * MAXDUNY> wallTrail;

/** @brief Frontier the crawl is walking to right now. */
extern Point exploreGoal;
/** @brief Patch of floor the sector sweep is walking to right now. The tick sets it, the watchdogs drop it. */
extern Point sweepDest;
/** @brief How many goals have been tried from here. */
extern int exploreGoalTries;
/** @brief Tick the current goal was taken at. */
extern int exploreGoalSince;
/** @brief Goals one tile may offer before the crawl moves on. */
constexpr int ExploreGoalTriesLimit = 3;
/** @brief How long one frontier may hold the crawl before another is picked. */
constexpr int ExploreGoalTicks = 600;   // ticks one frontier may hold the crawl
/** @brief Direction of the current wander step. */
extern Direction wanderDir;
/** @brief Tile the last WanderStep() walked to, (-1,-1) when it merely re-issued an errand. */
extern Point wanderTarget;

/** @brief Pick the next exploration step: one frontier at a time, held until reached. */
bool DoorErrandPending();

bool WanderStep(Player &player);

/** @brief Remember which tiles the hero can see from here. */
void MarkSeenTiles();

// ===== Sector sweep =====
//
// The floor is cut into 10x10 tiles. The hero finishes one patch - monsters, loot, furniture,
// unexplored ground - before crossing the level for the next one, instead of walking from a
// chest in one corner to a coin in the other and back.

/** @brief Side of one sweep sector, in tiles. */
constexpr int SweepSectorSize = 10;
/** @brief How many sectors fit on one axis of the dungeon. */
constexpr int SweepSectorsPerAxis = (MAXDUNX + SweepSectorSize - 1) / SweepSectorSize;
/** @brief Ticks one sector may hold the sweep before it is given up as unreachable. */
constexpr int SweepSectorLimit = 2500;

/** @brief Sector a tile belongs to. */
Point SectorOf(Point tile);

/** @brief True when the sector has nothing left for the hero to do. */
bool SweepSectorDone(const Player &player, Point sector);

/** @brief Nearest sector that still has work, or (-1,-1) when the floor is finished. */
Point ChooseSweepSector(const Player &player, Point current);

/** @brief Give up on a sector (cleared, or unreachable). */
void MarkSweepSectorDone(Point sector);

/** @brief A walkable tile inside @p sector to walk to (its centre when possible). */
Point SectorWalkTarget(const Player &player, Point sector);

/** @brief Sector the sweep is working on right now. */
extern Point sweepSector;
/** @brief Tick the sector was taken. */
extern int sweepSectorSince;
/** @brief Sectors given up as unreachable on this floor. */
extern std::array<uint8_t, SweepSectorsPerAxis * SweepSectorsPerAxis> sweptSectors;

/** @brief Forget the sector memory (a new floor). */
void ResetSweepSectors();

/** @brief Start a wall-following run from the hero tile. */
void BeginWallFollow();

} // namespace devilution::bot
