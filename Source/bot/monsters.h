/**
 * @file bot/monsters.h
 *
 * Who to fight and who to walk past. The ignore tables are the bot's memory of a fight that
 * goes nowhere; they live in bot.cpp's state and are reached through these four calls.
 */
#pragma once

#include <array>

#include "monster.h"

namespace devilution::bot {

/** @brief Per-monster "leave it alone" clock. */
extern std::array<int, MaxMonsters> monsterIgnoreUntil;
/** @brief Monsters whose blows never land (inside a wall, wrong facing). */
extern std::array<int, MaxMonsters> monsterUnhittableUntil;
/** @brief Monsters the engine currently keeps on the active level. */
extern std::array<bool, MaxMonsters> activeMonsterFlag;

bool IsMonsterUnhittable(int i);
void MarkUnhittable(int i, int untilTick);
bool IsMonsterIgnored(int i);
void IgnoreMonster(int i, int untilTick);

} // namespace devilution::bot
