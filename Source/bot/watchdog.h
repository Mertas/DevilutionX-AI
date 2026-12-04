/**
 * @file bot/watchdog.h
 *
 * The watchdogs: they notice a hero who is stuck, frozen in a step or blind to a monster in
 * reach, and break the loop before the player has to.
 */
#pragma once

#include "engine/point.hpp"
#include "player.h"

namespace devilution::bot {

void UpdateMovementWatchdogs(Player *player, Point self);
void UpdateStuckWatchdogs(Player *player, Point self);
void BreakStuckAnimations(Player *player, Point self);
void UpdateSwingVerdict();
void UpdateShotVerdict();
void NormalModeUpkeep(Player *player);
void UpdateHeroUpkeep(Player *player, Point self);

} // namespace devilution::bot
