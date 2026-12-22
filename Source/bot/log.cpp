/**
 * @file bot/log.cpp
 *
 * Implementation of the in-game event log.
 */
#include "bot/log.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace devilution::bot {

namespace {
constexpr size_t LogCapacity = 300;
std::array<std::string, LogCapacity> logLines;
size_t logHead = 0;     // next slot to write
size_t logCount = 0;
size_t logVersion = 0;  // bumped per kept line (see LogVersion)
} // namespace

void RecordEvent(std::string_view line)
{
	if (line.empty())
		return;
	// The trace file carries machine diagnostics every 150 ticks; they would push everything
	// else out of a 300-line log within a minute.
	if (line.find("bot: probe") != std::string_view::npos || line.find("bot: hb=") != std::string_view::npos)
		return;
	logLines[logHead] = std::string(line);
	logHead = (logHead + 1) % LogCapacity;
	if (logCount < LogCapacity)
		logCount++;
	logVersion++;
}

size_t LogVersion()
{
	return logVersion;
}

std::vector<std::string> RecentEvents(size_t count)
{
	count = std::min(count, logCount);
	std::vector<std::string> out;
	out.reserve(count);
	const size_t first = (logHead + LogCapacity - count) % LogCapacity;
	for (size_t i = 0; i < count; i++)
		out.push_back(logLines[(first + i) % LogCapacity]);
	return out;
}

std::string AllEventsText()
{
	std::string text;
	for (const std::string &line : RecentEvents(LogCapacity)) {
		text += line;
		text += '\n';
	}
	return text;
}

} // namespace devilution::bot
