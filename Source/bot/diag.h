/**
 * @file bot/diag.h
 *
 * The trace lines and the automap dump: what the bot thinks, written where a human can read it.
 */
#pragma once

#include <string>

#include "player.h"

namespace devilution::bot {

/** @brief Everything a diagnosis needs, as multi-line "key: value" text (the Copy button). */
std::string DiagnosticsReport();

void DumpAutomap(const Player &player);
void TraceHeartbeat(const Player &player);
void TracePerception(const Player &player);
void TraceWork(const Player &player);
void TraceState(const Player &player, int monsterIndex);
void FinishDemo(const char *reason);

} // namespace devilution::bot
