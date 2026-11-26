/**
 * @file bot/items.h
 *
 * The hero's own gear: what to wear, what the belt holds, the scrolls and the stat points.
 */
#pragma once

#include <array>

#include "player.h"

namespace devilution::bot {

bool BeltHasRoom(const Player &player);;
bool DrinkHealPotion(Player &player);
/** True when @p item is one of the four bottles that raise an attribute. */
bool IsStatElixir(const Item &item);
/** True when drinking @p item would still raise an attribute below the engine cap. */
bool StatElixirHelps(const Player &player, const Item &item);
/** Drink the first stat elixir in the pack that is not yet wasted. */
bool DrinkStatElixir(Player &player);
bool CastScrollAt(Player &player, SpellID spell, Point target);
int CountBeltPotions(const Player &player);
void CompactInventory(Player &player);
bool WearIfBetter(Player &player, int slot);
bool RaiseAttribute(Player &player, CharacterAttribute attribute);
void SpendStatPoints(Player &player);
void StockBelt(Player &player);
void WearBestGear(Player &player);
int8_t FindScrollSlot(const Player &player, SpellID spell);

std::array<CharacterAttribute, 5> StatPlanFor(HeroClass heroClass);

bool DropSurplusPotions(Player &player);

} // namespace devilution::bot
