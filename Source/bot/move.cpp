/**
 * @file bot/move.cpp
 *
 * Implementation of the pure movement questions.
 */
#include "bot/move.h"

#include "engine/point.hpp"
#include "levels/trigs.h"
#include "portal.h"
#include "player.h"

namespace devilution::bot {

/** @brief True while the player is busy with an animation or a pending action. */
bool IsBusy(const Player &player)
{
	return player._pmode != PM_STAND || player.destAction != ACTION_NONE;
}

/**
 * @brief True when a town portal stands on this tile of the current dungeon floor.
 *
 * The portal the bot casts is not a trigger in trigs[]: the engine spawns a TownPortal
 * missile at the cast point (SyncPortals), and stepping on it sends the hero to town. The
 * sweep then crossed its own portal, found itself in Tristram, walked all the way back down
 * and stepped on it again - an endless town trip that never fights anything.
 */
bool IsTownPortalTile(Point position)
{
	if (leveltype == DTYPE_TOWN)
		return false;               // the town portal is the way down and may be used
	for (const Portal &portal : Portals) {
		if (!portal.open)
			continue;
		if (portal.setlvl != setlevel || portal.level != currlevel)
			continue;
		if (portal.position == position)
			return true;
	}
	return false;
}

/**
 * @brief The hero's own town portal standing on this floor, or (-1,-1) when there is none.
 *
 * The portal in the dungeon is the way home (GetPortalLevel() sends the standing hero to town),
 * so the trip home heads for it before any staircase.
 */
Point TownPortalOnThisFloor()
{
	if (leveltype == DTYPE_TOWN)
		return { -1, -1 };
	for (const Portal &portal : Portals) {
		if (portal.open && !portal.setlvl && portal.level == currlevel)
			return portal.position;
	}
	return { -1, -1 };
}


} // namespace devilution::bot
