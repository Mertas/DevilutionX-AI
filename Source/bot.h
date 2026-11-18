#pragma once

/**
 * @file bot.h
 * @brief Minimal heuristic bot for DevilutionX (demo build).
 *
 * Enabled at runtime by setting the DEVX_BOT environment variable.
 * The bot drives the player by setting the same destination-action fields
 * the mouse/network code uses, so no synthetic input events are needed and
 * the window does not have to be focused.
 */

namespace devilution {

namespace bot {

/** @brief Called once per game-loop iteration; cheap no-op when disabled. */
void Tick();

/** @brief True when DEVX_BOT runs a real game (hero, saves, town) instead of the endless demo. */
bool IsNormalMode();

} // namespace bot

} // namespace devilution
