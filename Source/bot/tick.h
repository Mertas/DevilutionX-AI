/**
 * @file bot/tick.h
 *
 * The tick pipeline: what the bot does on one game tick, in order.
 */
#pragma once

#include "engine/point.hpp"
#include "player.h"

namespace devilution::bot {

bool MaybeGoTown(Player *player, bool lowHealth, bool swept, bool floorDone);
void Tick();
void OnFirstTick(Player *player);
bool HandleDeath(Player *player);
bool RunTestHooks(Player *player);

} // namespace devilution::bot
