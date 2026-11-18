/**
 * @file bot/trace.cpp
 *
 * Implementation of the bot trace file.
 */
#include "bot/trace.h"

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

} // namespace devilution::bot
