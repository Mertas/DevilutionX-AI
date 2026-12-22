/**
 * @file bot/combat.h
 *
 * Who is around and who is worth breaking a walk for. The answers come from the monster
 * tables; the fighting itself still lives in bot.cpp.
 */
#pragma once

#include "engine/point.hpp"
#include "monsters.h"
#include "player.h"

namespace devilution::bot {

/** @brief Monsters still alive and hittable on this floor. */
/** @brief How far an archer shoots before she has to move closer. */
constexpr int RangedAttackRange = 7;

/** @brief Longest shot worth trying down a clean line. The missile itself has no such limit. */
constexpr int RangedMaxRange = 18;

/**
 * @brief The lowest chance to hit an archer will spend a draw on, in percent.
 *
 * MonsterMHit() subtracts dist*dist/2 from the arrow roll, so the chance collapses fast with range:
 * a Rogue with a good bow still drops to the 5% floor at about ten tiles, and every arrow sent that
 * far is wasted. The archer closes to where the roll is worth taking instead.
 */
constexpr int MinShotChance = 30;

/**
 * @brief How close a monster may come before the archer looses at any roll at all, in tiles.
 *
 * MinShotChance is a rule about wasted arrows, not a reason to walk into the pack: inside this
 * range the walk no longer buys enough of a roll to be worth the hit points it costs, so she
 * stands her ground and shoots.
 */
constexpr int KeepAwayDistance = 4;

/** @brief True when the hero's left hand holds a bow (declared here for ChooseTarget). */
bool HasBow(const Player &player);

/** @brief Log the tiles an arrow meets on the way: walls, and the objects with their missile flag. */
void TraceArrowLine(Point from, Point to);

/**
 * @brief Distance penalty for a target in another room.
 *
 * Large enough that any monster in the hero's own room wins, small enough that an empty room
 * still lets the bot go after the next one.
 */
constexpr int OtherRoomPenalty = 40;

/**
 * @brief Distance penalty for a monster in another room while the Clear pass hunts the floor.
 *
 * Small enough that the rest of the floor is fair game (the hero walks to the next room instead
 * of circling its own), large enough that anything still standing here comes first.
 */
constexpr int HuntOtherRoomPenalty = 8;

int LiveMonsterCount();

/** @brief Living monsters on the loaded map only (another level's monsters and the hero's golem excluded). */
int LiveLevelMonsterCount();

/** @brief A live unique or boss on the loaded map: a straggler the clear pass must not skip. */
bool LiveLevelUniqueMonsterAlive();

/** @brief Monsters near the hero that count as a chase. */
int NearbyMonsters(const Player &player, int radius);

/** @brief Closest living monster within @p radius tiles, or -1. */
int ThreatWithin(const Player &player, int radius);

int ChooseTarget(Player *player, Point self, bool escapeRun, bool swept, int &targetDistance);
/** @brief Forget sticky targets, hunt anchors and door commitments (a new game reuses monster indices). */
void ResetCombatMemory();
bool AttackOrApproach(Player *player, Point self, int target, int targetDistance);

/**
 * @brief What one arrow loosed from a tile would do to a monster.
 *
 * The same flight test the shooting code uses decides both "loose now" and "is this a target
 * while walking", so a walk is never paused for a shot that the draw would then refuse.
 */
struct ArrowShot {
	bool canShoot = false;
	bool blocked = false;
	bool reached = false;
	Point aimTile {};
	int flightTicks = 0;
	int chance = 0;
};

/** @brief Plan the shot at @p monster made from @p self: aim tile, flight and the roll. */
ArrowShot PlanArrowShot(const Player &player, const Monster &monster, Point self);

/**
 * @brief The nearest monster a clean, worthwhile arrow reaches from @p self, or -1.
 *
 * Asked while the hero walks to loot, a quest or the stairs: a bow in hand makes every monster
 * inside RangedMaxRange that the flight test accepts a reason to stop, not only the ones the
 * melee chooser already called close. @p distance is filled with its walking distance.
 */
int ShootableMonster(const Player &player, Point self, int radius, int &distance);

/** @brief Nearest live, reachable monster within @p radius, or -1 (walk interrupt). */
bool MayFightForbiddenUnique(const Player &player);
int ApproachableMonster(const Player &player, int radius);
bool CanMeleeAttack(const Player &player, Point target);
bool FleeStep(Player &player);
bool StepOffOwnTile(Player *player, Point self);

/** @brief Whether the hero's spellbook can open a town portal right now (mana included). */
bool MageCanCastTownPortal(const Player &player);
/** @brief Casts the book's town portal under the hero; the caller walks him in. */
bool MageCastTownPortal(Player &player);

/** @brief True when the pool cannot pay for a single attack spell the book knows. */
bool MageOutOfMana(const Player &player);

} // namespace devilution::bot
