/**
 * @file bot/stash.h
 *
 * The shared stash: uniques and unreadable books go in, gold comes out. The stash is the one
 * place where things are kept for good, so every rule here is about not losing them.
 */
#pragma once

#include "player.h"

namespace devilution::bot {

/** @brief True when the pack carries a unique, an unreadable book, or more gold than the purse needs. */
bool HasStashableItem(const Player &player);

/** @brief True when the piece beats the worn item of a slot that holds a unique: stash food. */
bool BeatsWornUnique(const Player &player, const Item &item);

/** @brief Dev probe: DEVX_GIVE_GEAR=1 wears uniques and puts plain pieces in the pack, then prints the policy. */
void DevxGiveGearFromEnv(Player &player);

/** @brief Free one stash cell by taking the cheapest book out; the pack carries it to the smith. */
bool MakeStashRoom(Player &player);

/** @brief Move uniques, unreadable books and excess gold into the stash. */
void DepositToStash(Player &player);

/** @brief Take gold back out of the stash, so town errands are funded again. */
void WithdrawGoldFromStash(Player &player, int amount);

} // namespace devilution::bot
