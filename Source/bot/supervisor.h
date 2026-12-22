#pragma once

#include <string_view>

namespace devilution {
struct Monster;
} // namespace devilution

namespace devilution::bot {

/** @brief Reset the supervisor economy for a fresh hero (called when the run tally resets). */
void ResetSupervisorEconomy(int startingEssence);

/** @brief Current payout multiplier: grows by one every three floors descended. */
int SupervisorStanding();

/** @brief True while the rage bargain holds the floor passes on Clear. */
bool SupervisorRageActive();

/** @brief True while the magnet bargain still covers the hero's kills. */
bool SupervisorMagnetActive();

/** @brief The tracked boss's name, empty when no bet is riding. */
std::string_view SupervisorFightName();

/** @brief Buy (or, for the second wind, stand down) a bargain; false when unaffordable.
 * Index: 0 magnet, 1 rage, 2 second wind - matches the hud buttons. */
bool TrySupervisorBargain(int which);

/** @brief Kill funnel (M_StartKill): essence for the kill, streaks, magnet burn-down, bet settle. */
void OnSupervisorKill(const Monster &monster);

/** @brief Damage funnel (ApplyMonsterDamage): opens the bet when a unique is first wounded. */
void OnSupervisorDamage(const Monster &monster, int damage);

/** @brief Hero death (HandleDeath): the bet is lost, the streak breaks, the fine lands. */
void OnSupervisorDeath();

/** @brief A floor finished with nothing alive within reach pays its bonus once. */
void OnSupervisorCleanFloor();

/** @brief Per-tick watchdog: settles a bet whose boss died, fled, or outlasted the fight. */
void UpdateSupervisor();

} // namespace devilution::bot
