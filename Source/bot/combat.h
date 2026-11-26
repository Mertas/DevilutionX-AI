/**
 * @file bot/combat.h
 *
 * Who is around and who is worth breaking a walk for. The answers come from the monster
 * tables; the fighting itself still lives in bot.cpp.
 */
#pragma once

#include "engine/point.hpp"
#include "player.h"

namespace devilution::bot {

/** @brief Monsters still alive and hittable on this floor. */
/** @brief How far an archer shoots before she has to move closer. */
constexpr int RangedAttackRange = 7;

/**
 * @brief Distance penalty for a target in another room.
 *
 * Large enough that any monster in the hero's own room wins, small enough that an empty room
 * still lets the bot go after the next one.
 */
constexpr int SameRoomPenalty = 40;

/**
 * @brief Distance penalty for a monster in another room while the Clear pass hunts the floor.
 *
 * Small enough that the rest of the floor is fair game (the hero walks to the next room instead
 * of circling its own), large enough that anything still standing here comes first.
 */
constexpr int CrossRoomPenalty = 8;

int LiveMonsterCount();

/** @brief Living monsters on the loaded map only (another level's monsters and the hero's golem excluded). */
int LiveLevelMonsterCount();

/** @brief A live unique or boss on the loaded map: a straggler the clear pass must not skip. */
bool LiveLevelUniqueMonsterAlive();

/** @brief Monsters near the hero that count as a chase. */
int NearbyMonsters(const Player &player, int radius);

/** @brief Closest living monster within @p radius tiles, or -1. */
int ThreatWithin(const Player &player, int radius);

int ChooseTarget(Player *player, Point self, bool escapeRun, bool swept, int &targetDistance);
bool AttackOrApproach(Player *player, Point self, int target, int targetDistance);

/** @brief Nearest live, reachable monster within @p radius, or -1 (walk interrupt). */
bool MayFightForbiddenUnique(const Player &player);
int ApproachableMonster(const Player &player, int radius);
bool CanMeleeAttack(const Player &player, Point target);
bool FleeStep(Player &player);
bool StepOffOwnTile(Player *player, Point self);

} // namespace devilution::bot
