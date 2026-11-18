/**
 * @file bot/trace.h
 *
 * Bot tracing: the game runs under the GUI subsystem, so the bot reports to a file instead of
 * the console. Everything the bot says goes through these three functions.
 */
#pragma once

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

} // namespace devilution::bot
