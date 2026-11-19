/**
 * @file bot/trace.cpp
 *
 * Implementation of the bot trace file.
 */
#include "bot/trace.h"

#include <cstring>

#include "bot/state.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace devilution::bot {

bool IsEnabled()
{
	static const bool enabled = std::getenv("DEVX_BOT") != nullptr;
	return enabled;
}

void Trace(const char *message)
{
	static const char *path = std::getenv("DEVX_BOT_TRACE");
	if (path == nullptr)
		return;
	if (FILE *file = std::fopen(path, "a")) {
		std::fprintf(file, "%s\n", message);
		std::fclose(file);
	}
}

void TraceFmt(const char *format, ...)
{
	static const char *path = std::getenv("DEVX_BOT_TRACE");
	if (path == nullptr)
		return;
	char line[1024];
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	if (FILE *file = std::fopen(path, "a")) {
		std::fprintf(file, "%s\n", line);
		std::fclose(file);
	}
}

/**
 * @brief Stamp the order the bot just gave, and trace a change of it.
 *
 * A slice of the trace then shows which goal the hero was walking for, which is what a
 * ping-pong hides. A change of *kind* is always worth a line; the same kind moving from tile
 * to tile (a chase, an attack) is logged at most twice a second, because one "act chase" line
 * per step buried everything else.
 */
void NoteOrder(const char *kind, Point at)
{
	static char lastKind[32] = "";
	static Point lastAt { -1, -1 };
	static int lastActLogTick = -1000;
	if (std::strcmp(lastKind, kind) != 0 || lastAt != at) {
		if (std::strcmp(lastKind, kind) != 0 || ticks - lastActLogTick > 120) {
			TraceFmt("bot: act %s at (%d,%d) why=%s", kind, at.x, at.y, lastOrderWhy);
			lastActLogTick = ticks;
		}
		std::snprintf(lastKind, sizeof(lastKind), "%s", kind);
		lastAt = at;
	}
	orderKind = kind;
	orderAt = at;
}

} // namespace devilution::bot
