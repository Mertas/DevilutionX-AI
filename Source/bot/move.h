/**
 * @file bot/move.h
 *
 * Small, pure questions about movement: is the hero free to act, does this tile end the level,
 * where is the hero's own portal. They read engine state and the player, never the bot's plans.
 */
#pragma once

#include <array>

#include "bot/state.h"
#include "engine/point.hpp"
#include "player.h"

namespace devilution::bot {

bool IsBusy(const Player &player);

/**
 * @brief True while the hero is between two tiles: walking, and not yet on the last frame.
 *
 * The sprite is drawn from the tile he is stepping into (dPlayer marks that tile while the
 * step plays) and the offset that pushes the picture back towards his own tile is applied
 * only while a walk mode is running. Anything that leaves walk mode in the middle of a step
 * therefore draws him one tile ahead for a moment - the "the bot teleports" report - and a
 * walk planned from position.tile is one step behind the tile he is about to stand on.
 */
bool StepInFlight(const Player &player);

/**
 * @brief Land the step in flight on the next engine pass. False when the hero is standing.
 *
 * The last frame is the frame that completes a step (DoWalk() moves the tile then), so the
 * animation is jumped to it and the queued run is dropped: the hero finishes the tile he
 * committed to and stands, instead of being yanked out of the animation.
 */
bool FinishStep(Player &player);

bool IsTownPortalTile(Point position);

Point TownPortalOnThisFloor();

bool StepTowards(Player &player, Point target);

bool StairErrand(Player &player);

/** @brief Trace a 19x19 picture of the tiles around the stairs, marking what refuses the router. */
void TraceStairsProbe(Point stairs);

/**
 * @brief Report what surrounds the hero when a walk stops working: the four sides, then a 13x13 map.
 *
 * The compass line reaches the panel log; the map rows are trace-file only.
 */
void TraceAround(Point centre, const char *title);

void ForceDescend(Player &player);

/** @brief Order the walk down to the next dungeon level. */
void Descend(Player &player);

bool CanStep(const Player &player, Direction dir);

bool IsUnwantedStair(Point position);

/** @brief True when a barrel sits on this tile and blocks the walk. */
bool IsBarrelBlocker(Point position);

/** @brief True for tiles that change the dungeon level (stairs, portals). */
bool IsLevelTrigger(Point position);

/** @brief Take one step in @p dir towards @p goal, recording the order. */
void BeginStep(Player &player, Direction dir, Point goal = Point { -1, -1 });

/** @brief Take one step away from a threat; false when boxed in. */
bool StepAway(Player &player, Point threat);

/** @brief Direction -> walkpath code. */
constexpr std::array<int8_t, 8> WalkCode { WALK_S, WALK_SW, WALK_W, WALK_NW, WALK_N, WALK_NE, WALK_E, WALK_SE };

/** @brief Inverse of WalkCode: which direction a walkpath entry steps in. */
Direction DirectionForWalkCode(int8_t code);

bool IsMonsterDead(const Monster &monster);

bool WalkReachable(const Player &player, Point target);

/** @brief True when the bot plays a real game (town, shops, saves). */
bool NormalMode();

void RememberStair(bool toTown, Point stair);

bool RememberedStair(bool toTown, Point &stair);

Point TownPortalInTown();

bool PathBlockedByStair(Player &player);

bool RouteTo(Player &player, Point goal);

bool PathTo(Player &player, Point target, bool endspace);

bool ReachableTo(Player &player, Point goal);

/**
 * @brief Steps from the hero to @p tile over real ground: floor, shut doors and barrels.
 *
 * The straight-line WalkingDistance() ignores walls, so every plan built on it picked targets
 * behind them and then wrote them off when the route failed. This is the router's own geometry
 * (the engine's step rule, doors and barrels priced as one action) grown into a distance field,
 * so a caller can ask "which of these is really closest" and get an honest answer.
 * @return the cost in tenths of a step (10 straight, 14 diagonal), -1 when unreachable.
 */
int ReachDistance(Point tile);

/** @brief Like ReachDistance(), but @p tile itself may be occupied (a monster, a chest). */
int ReachDistanceNear(Point tile);

/** @brief Forget the field: a door opened, a barrel broke, the hero moved on. */
void InvalidateReachField();

Point FloodWaypoint(Player &player, Point target, int steps);

extern std::array<Point, MaxDungeonLevel + 1> downStairMemory;

extern std::array<Point, MaxDungeonLevel + 1> upStairMemory;

extern std::array<bool, MaxDungeonLevel + 1> downStairKnown;

extern std::array<bool, MaxDungeonLevel + 1> upStairKnown;

} // namespace devilution::bot
