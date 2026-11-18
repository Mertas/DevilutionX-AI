/**
 * @file bot/gear.h
 *
 * The two auto-play aids the shop visit calls while the rest of the gear code still lives in
 * bot.cpp. Declaring them here is what lets the shop module be split off first.
 */
#pragma once

#include "player.h"

namespace devilution::bot {

/** @brief Move potions from the pack onto the belt, so the hero can drink in the field. */
void StockBelt(Player &player);

/** @brief Wear the best pack pieces the hero can use, replacing worse worn ones. */
void WearBestGear(Player &player);

} // namespace devilution::bot
