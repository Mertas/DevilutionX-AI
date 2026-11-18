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
int LiveMonsterCount();

/** @brief Monsters near the hero that count as a chase. */
int NearbyMonsters(const Player &player, int radius);

/** @brief Closest living monster within @p radius tiles, or -1. */
int ThreatWithin(const Player &player, int radius);

} // namespace devilution::bot
