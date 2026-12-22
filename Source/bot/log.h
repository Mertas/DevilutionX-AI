/**
 * @file bot/log.h
 *
 * The in-game log: the trace file is for the developer, this keeps the last few hundred
 * lines in memory so the player can read them (and copy them) from the game window.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace devilution::bot {

/** @brief Remember one line for the in-game log panel (probe/heartbeat noise is dropped). */
void RecordEvent(std::string_view line);

/**
 * @brief Monotonic counter bumped on every kept line.
 *
 * Views that render derived data from the log (the panel's wrapped lines) key
 * their cache on this instead of rebuilding on every frame.
 */
size_t LogVersion();

/** @brief The last @p count kept lines, oldest first. */
std::vector<std::string> RecentEvents(size_t count);

/** @brief Every kept line, joined with newlines (what the Copy button puts on the clipboard). */
std::string AllEventsText();

} // namespace devilution::bot
