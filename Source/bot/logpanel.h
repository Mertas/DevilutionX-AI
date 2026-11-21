/**
 * @file bot/logpanel.h
 *
 * The on-screen log panel: clicking the bot status line opens a translucent column on the left
 * with the last events and a Copy button.
 */
#pragma once

#include "engine/point.hpp"
#include "engine/surface.hpp"

namespace devilution::bot {

bool IsLogPanelOpen();

/** @brief Stand the bot down (the panel's Stop button) and release the hero. */
void StopRuntimeBot();
void ToggleLogPanel();
void CloseLogPanel();

/** @brief True when the click landed on the bot status field (that opens the panel). */
bool IsInfoFieldClick(Point mouse);

/** @brief Handle a click while the panel is open (Copy button, click outside closes it). */
bool HandleLogPanelClick(Point mouse);

/** @brief Draw the panel (no-op when closed). Called from the game UI pass. */
void DrawLogPanel(const Surface &out);

} // namespace devilution::bot
