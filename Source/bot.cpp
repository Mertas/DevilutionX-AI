#include "bot.h"
#include "bot/move.h"

// ==============================================================================
// The bot itself used to live in this file (7k+ lines). It was split into the
// Source/bot/* modules -- see Source/bot/README.md for the map. What remains
// here is the engine-facing surface declared in bot.h.
//
// Note: the shops wrap StoreAutoPlace/PlayerCanAfford in an anonymous namespace
// (stores.cpp), so they have no external linkage; the bot's shop module trades
// against the vendor tables directly instead (see Source/bot/shops.cpp).
// ==============================================================================

namespace devilution {

namespace bot {

bool IsNormalMode()
{
	return NormalMode();
}

} // namespace bot

} // namespace devilution
