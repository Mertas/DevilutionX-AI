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


namespace {

/** @brief Short human phrase for an order kind, as shown in the panel info field. */
const char *ActionPhrase(std::string_view kind)
{
	if (kind == "pickup")
		return "looting";
	if (kind == "object")
		return "opening a container";
	if (kind == "door")
		return "opening a door";
	if (kind == "attack")
		return "fighting";
	if (kind == "chase" || kind == "chase-same" || kind == "chase-raw")
		return "chasing a monster";
	if (kind == "stairs")
		return "walking to the stairs";
	if (kind == "quest")
		return "walking to the quest";
	if (kind == "talk")
		return "talking to someone";
	if (kind == "sector")
		return "sweeping the next area";
	if (kind == "wander")
		return "exploring";
	if (kind == "potion")
		return "drinking a potion";
	if (kind == "heal-scroll")
		return "reading a healing scroll";
	if (kind == "read")
		return "reading a book";
	if (kind == "flee")
		return "retreating";
	return "thinking";
}

char statusText[160] = "";

} // namespace

std::string_view CurrentStatusText()
{
	return statusText;
}

void SetStatusText(std::string_view text)
{
	std::snprintf(statusText, sizeof(statusText), "%.*s", static_cast<int>(text.size()), text.data());
}

void UpdateStatusText()
{
	if (orderKind == nullptr)
		return;
	if (orderAt.x >= 0 && orderAt.y >= 0) {
		std::snprintf(statusText, sizeof(statusText), "bot: %s (%d, %d)", ActionPhrase(orderKind), orderAt.x, orderAt.y);
	} else {
		std::snprintf(statusText, sizeof(statusText), "bot: %s", ActionPhrase(orderKind));
	}
}

} // namespace devilution::bot
