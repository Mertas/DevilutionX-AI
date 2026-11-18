/**
 * @file bot/doors.h
 *
 * Doors: finding the shut ones, opening them, and the bookkeeping that stops the bot from
 * toggling the same door shut again.
 */
#pragma once

#include "engine/point.hpp"
#include "monster.h"
#include "player.h"

namespace devilution::bot {

/** @brief A unique that must not be disturbed before the hero is level 10 (Butcher, Leoric). */
bool IsForbiddenUnique(const Monster &monster);

/** @brief Object index of the door on this tile, false when there is none. */
bool GetDoorIndex(Point position, int &objectIndex);

/** @brief Nearest shut door together with a free tile to stand on while opening it. */
bool FindClosedDoor(const Player &player, Point &door, Point &standOn);

/** @brief Order the hero to operate the door; an already open door is refused. */
bool OperateDoor(Player &player, Point position, int objectIndex);

/** @brief Engine door state value for a shut door (objects.cpp DOOR_CLOSED). */
constexpr int8_t DoorClosed = 0;

extern int lastDoorIndex;
extern int doorAttempts;
extern Point doorIgnored;
extern int doorIgnoreUntil;
extern int lastOpenedDoorIndex;
extern int lastOpenedDoorTick;
extern Point lastOpenedDoorTile;

} // namespace devilution::bot
