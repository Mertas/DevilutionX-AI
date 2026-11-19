/**
 * @file bot/level.cpp
 *
 * Implementation of the checkpoint save.
 */
#include "bot/level.h"

#include "levels/trigs.h"

#include "bot/explore.h"

#include <cstdio>

#include "bot/combat.h"
#include "bot/loot.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "loadsave.h"
#include "menu.h"

namespace devilution::bot {

/**
 * @brief Is this position worth reloading after a death?
 *
 * The periodic save used to happen wherever the hero stood, including the last moment before
 * a death. After dying the bot reloaded that exact surrounded spot and died again within
 * seconds - three loads, three deaths, new game. A checkpoint is only taken in town, or on a
 * floor with no monster hunting within 8 tiles and enough health to fight.
 */
bool SafeToSave(const Player &player)
{
	if (currlevel == 0)
		return true;
	if (player._pHitPoints * 2 < player._pMaxHP)
		return false;
	return ThreatWithin(player, 4) < 0;
}

void Autosave(bool force)
{
	if (!force && MyPlayer != nullptr && !SafeToSave(*MyPlayer))
		return;                         // try again on a later interval, from a safer spot
	SaveGame();
	// The death save loses the worn gear (the engine strips the body while the hero dies), so a
	// second copy is written here, while the hero is dressed and safe.
	if (MyPlayer != nullptr && !IsUnarmed(*MyPlayer) && !MyPlayer->InvBody[INVLOC_CHEST].isEmpty() && gSaveNumber != ArmedSaveSlot) {
		const uint32_t previous = gSaveNumber;
		gSaveNumber = ArmedSaveSlot;
		SaveGame();
		gSaveNumber = previous;
	}
	gbValidSaveFile = true;
	char line[96];
	std::snprintf(line, sizeof(line), "bot: saved (level %d, tick %d, slot %u)", currlevel, ticks, static_cast<unsigned>(gSaveNumber));
	Trace(line);
}

/**
 * @brief Nearest staircase that carries one of the given level-change messages.
 * @return false when this floor has no such stairs at all.
 */
bool FindStair(const Player &player, const int *messages, int count, Point &result)
{
	int bestDistance = 1 << 20;
	for (int i = 0; i < numtrigs; i++) {
		bool matches = false;
		for (int m = 0; m < count; m++) {
			if (trigs[i]._tmsg == messages[m]) {
				matches = true;
				break;
			}
		}
		if (!matches)
			continue;
		const int distance = player.position.tile.WalkingDistance(trigs[i].position);
		if (distance >= bestDistance)
			continue;
		bestDistance = distance;
		result = trigs[i].position;
	}
	return bestDistance < (1 << 20);
}

} // namespace devilution::bot
