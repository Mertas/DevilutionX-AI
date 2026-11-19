/**
 * @file bot/monsters.cpp
 *
 * Implementation of the fight bookkeeping.
 */
#include "bot/monsters.h"

#include "bot/state.h"

namespace devilution::bot {

/** @brief Per-monster "leave it alone" clock; several nearby monsters can be ignored at once. */
std::array<int, MaxMonsters> monsterIgnoreUntil {};
/** @brief Monsters whose blows never land (inside a wall, wrong facing): do not fight them at all. */
std::array<int, MaxMonsters> monsterUnhittableUntil {};
/**
 * @brief Monsters the engine currently keeps on the active level.
 *
 * The Monsters[] array also holds entries that are no longer active (saved corpses, monsters
 * removed from the level): the renderer and DoAttack ignore them, but they still look alive
 * to a loop that only checks isInvalid. Those entries are the "swings at empty space" and
 * the "corpse" the bot attacked after a save was loaded.
 */
std::array<bool, MaxMonsters> activeMonsterFlag {};
bool IsMonsterUnhittable(int i)
{
	return i >= 0 && i < static_cast<int>(MaxMonsters) && ticks < monsterUnhittableUntil[i];
}


void MarkUnhittable(int i, int untilTick)
{
	if (i >= 0 && i < static_cast<int>(MaxMonsters))
		monsterUnhittableUntil[i] = untilTick;
}
bool IsMonsterIgnored(int i)
{
	return i >= 0 && i < static_cast<int>(MaxMonsters) && ticks < monsterIgnoreUntil[i];
}
void IgnoreMonster(int i, int untilTick)
{
	if (i >= 0 && i < static_cast<int>(MaxMonsters))
		monsterIgnoreUntil[i] = untilTick;
}

} // namespace devilution::bot
