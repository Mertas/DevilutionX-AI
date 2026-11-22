/**
 * @file bot/trace.h
 *
 * Bot tracing: the game runs under the GUI subsystem, so the bot reports to a file instead of
 * the console. Everything the bot says goes through these three functions.
 */
#pragma once

#include <string_view>

#include "engine/point.hpp"

namespace devilution::bot {

/** @brief Bot is opt-in: launched with DEVX_BOT in the environment. */
bool IsEnabled();

/** @brief Append a line to the trace file (DEVX_BOT_TRACE), no-op when it is not set. */
void Trace(const char *message);

/** @brief Trace with printf formatting, same file as Trace(). */
void TraceFmt(const char *format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

/** @brief Stamp the order the bot just gave, and trace a change of it. */
void NoteOrder(const char *kind, Point at = Point { -1, -1 });

/** @brief Tick of the last order the bot issued (used to let a step finish). */
extern int lastOrderIssuedTick;

/** @brief Tick() call counter at the last order (monotonic even when the game tick stands still). */
extern int lastOrderIssuedHeartbeat;

/** @brief Refresh the one-line "what the bot is doing" text shown in the panel info field. */
void UpdateStatusText();

/** @brief That line, empty until the bot has given its first order. */
std::string_view CurrentStatusText();

/** @brief Replace the line with a fixed message (manual control, paused). */
void SetStatusText(std::string_view text);

/** @brief Show @p text for @p holdTicks ticks (a summary; the live action takes over after). */
void SetStatusHold(std::string_view text, int holdTicks);

/** @brief What the current order is about (a monster, an item, an object), shown after the verb. */
void SetOrderDetail(std::string_view detail);

} // namespace devilution::bot
