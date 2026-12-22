/**
 * @file bot/watchdog.cpp
 *
 * Implementation of the watchdogs and the per-tick upkeep.
 */
#include "bot/watchdog.h"

#include <algorithm>

#include "bot/combat.h"
#include <cstring>

#include "bot/doors.h"
#include "bot/explore.h"
#include "bot/explore.h"
#include "bot/items.h"
#include "bot/level.h"
#include "bot/loot.h"
#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/objects.h"
#include "bot/pickup.h"
#include "bot/shops.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "player.h"
#include "utils/log.hpp"

namespace devilution::bot {

namespace {
/** @brief Ticks a first step may sit in the walkpath without the engine starting it. */
constexpr int PathStartLimit = 8;
Point pathStuckTile { -1, -1 };
int pathStuckStep = -1;
int pathStuckTicks = 0;
} // namespace

/** @brief Count the stalls: refused steps, doubled tiles, chases that stop closing.
 *  * Each one leaves the hero pacing while every order looks successful. */
void UpdateMovementWatchdogs(Player *player, Point self)
{
	// Notice when the player stops making progress (blocked step, unreachable monster).
	if (self != lastPosition) {
		lastMovedDir = GetDirection(lastPosition, self);
		lastPosition = self;
		stallTicks = 0;

		// Two-tile ping-pong (the classic doorway dance): remember the last tiles and break
		// the loop as soon as the pattern repeats, instead of waiting for the 40-visit
		// circling counter.
		for (int i = 4; i > 0; i--)
			bounceTrail[i] = bounceTrail[i - 1];
		bounceTrail[0] = self;
		if (bounceTrailCount < static_cast<int>(bounceTrail.size()))
			bounceTrailCount++;
		if (bounceTrailCount >= 5 && bounceTrail[0] == bounceTrail[2] && bounceTrail[1] == bounceTrail[3]) {
			if (++bounceHits >= 2) {
				bounceHits = 0;
				TraceFmt("bot: bouncing between (%d,%d) and (%d,%d), breaking the loop", bounceTrail[1].x, bounceTrail[1].y, bounceTrail[0].x, bounceTrail[0].y);
				if (exploreGoal.x >= 0) {
					MarkBlocked(exploreGoal);
					exploreGoal = { -1, -1 };
				}
				circlingPosition = self;
				circlingUntilTick = ticks + 360;
				wanderDir = Direction::NoDirection;
				// The monster the chase was aimed at is what led the hero here: let it go
				// for a while instead of walking straight back into the same dance.
				if (attackedMonster >= 0) {
					IgnoreMonster(attackedMonster, ticks + 1800);
					attackedMonster = -1;
				}
				chaseTarget = -1;
				BeginWallFollow();
				player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			}
		} else {
			bounceHits = 0;
		}
	} else if (wantsMove) {
		stallTicks++;
	}
	wantsMove = false;
	// A walk to the stairs is not a stall. The hero may stand for a moment while the route
	// around a wall is planned, and wiping that route every forty ticks is exactly what kept
	// her pong-ponging in a pocket while the steps never got closer (the trace showed
	// "stalled, ignoring current monster" over and over at one tile). The errand has its own
	// give-up clock, so the watchdog steps aside while one is pending.
	const bool errandPending = wantTown || wantDescend || (stairIssuedTick > 0 && ticks - stairIssuedTick < 1200);
	if (stallTicks >= StallLimit && !errandPending) {
		stallTicks = 0;
		wanderDir = Direction::NoDirection;
		if (attackedMonster >= 0) {
			IgnoreMonster(attackedMonster, ticks + 600);
			attackedMonster = -1;
		}
		player->Stop();
		Trace("bot: stalled, ignoring current monster");
	} else if (stallTicks >= StallLimit) {
		stallTicks = 0;         // the errand is in charge: do not carry a stale verdict
	}

	// A route the engine never starts. The hero stands in PM_STAND with a first step in the
	// walkpath, and the engine's CheckNewPath keeps that step queued while its own
	// PosOkPlayer() refuses the tile (the engine log shows dMonster on it). Re-planning the
	// same target rebuilds the same first step, so the hero stands there until a watchdog
	// wipes the route - and then stands again. Mark the tile the engine will not enter as
	// blocked, so the next route walks around it, and drop the dead step.
	if (player->_pmode == PM_STAND && player->walkpath[0] != WALK_NONE) {
		if (self != pathStuckTile || player->walkpath[0] != pathStuckStep) {
			pathStuckTile = self;
			pathStuckStep = player->walkpath[0];
			pathStuckTicks = 0;
		} else if (++pathStuckTicks > PathStartLimit) {
			pathStuckTicks = 0;
			const Direction first = DirectionForWalkCode(player->walkpath[0]);
			const Point next = self + first;
			if (first != Direction::NoDirection && InDungeonBounds(next)) {
				// Timed, not permanent: usually a monster walked into the step, and the tile is
				// fine a moment later. A permanent block made the bot wall itself into a corner.
				MarkBlockedFor(next, 1800);
				TraceFmt("bot: the engine never started step %d at (%d,%d), marking (%d,%d) blocked",
				    static_cast<int>(player->walkpath[0]), self.x, self.y, next.x, next.y);
			}
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
		}
	} else {
		pathStuckTicks = 0;
	}

	// The hero is walking but the tile never changes: the step is refused because something
	// occupies the next tile (a monster that moved in after the route was laid, a barrel, a
	// doorway). The engine keeps replaying the walk animation, the stale route stays in the
	// walkpath and the chase branch below returns early ("already chasing that monster"), so
	// nothing ever re-plans. Attacking or casting on the spot is excluded: standing still
	// mid-swing is normal, and so is waiting for a store window - and so is a bowman between
	// two draws. The mode test alone could not see that one: the draw leaves PM_RATTACK on
	// every release and the hero stands at PM_STAND for the ticks in between, so a hero in a
	// firefight counted as a hero whose step was refused, and the window that follows it walked
	// him off the fight. Ten ticks of untouched combat is the line: a real refusal has no blows
	// in it.
	const bool hadGoal = chaseTarget >= 0 || player->walkpath[0] != WALK_NONE;
	if (self != walkStuckPosition) {
		walkStuckPosition = self;
		walkStuckTicks = 0;
	} else if (hadGoal && player->_pmode <= PM_WALK_SIDEWAYS && ActiveStore == TalkID::None && ticks - lastCombatTick > 10) {
		++walkStuckTicks;
		// A countdown instead of a silent gap. The stall builds for forty ticks and the log used
		// to show none of them: a run that ended in "step refused" could not say whether the hero
		// was pinned on the first tick or walked twenty and then stopped. Every tenth tick now
		// names the tile, the walk code, the chase and the age of the last blow.
		if (walkStuckTicks % 10 == 0)
			TraceFmt("bot: standing on (%d,%d) for %d/%d ticks: pmode=%d walk0=%d dir=%d chase=%d attacked=%d lastCombat=%d ago, order=%s at (%d,%d) why=%s",
			    self.x, self.y, walkStuckTicks, WalkStuckLimit, static_cast<int>(player->_pmode),
			    static_cast<int>(player->walkpath[0]), static_cast<int>(player->_pdir), chaseTarget, attackedMonster,
			    ticks - lastCombatTick, orderKind, orderAt.x, orderAt.y, lastOrderWhy);
		if (walkStuckTicks > WalkStuckLimit) {
			// Before anything is reset: the report has to show the state that was refused, not
			// the cleaned-up one. "Step refused" on its own reads the same whether a wall, a
			// monster body or a shut door was in the way.
			TraceFmt("bot: step refused after %d ticks on (%d,%d): dropping the errand, writing the tile ahead off for 900 ticks and walking around",
			    walkStuckTicks, self.x, self.y);
			TraceAround(self, "refusal");
			// The reason the next orders carry: every line after this one should say why the
			// hero is walking around instead of towards a goal. "why=start" here read as if the
			// bot had no reason at all.
			lastOrderWhy = "step refused";
			walkStuckTicks = 0;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			attackedMonster = -1;
			chaseTarget = -1;
			stillSinceTick = ticks;
			// Dropping only the route was not enough: the pickup/object errand re-planned the
			// same rejected step on the next tick and the hero stood there for minutes. Give
			// the errand up for a while, remember the blocked tile and crawl around it.
			if (orderAt.x >= 0) {
				containerIgnored = orderAt;
				containerIgnoreUntil = ticks + 900;
			}
			pickupNoRoomUntil = ticks + 300;
			pickupTarget = -1;
			exploreGoal = { -1, -1 };
			const Point ahead = self + player->_pdir;
			// Timed, like every other write-off in this file. Permanent was a trap: the facing
			// tile is only a guess at the refused step (the walkpath is already wiped above), and
			// a few unlucky guesses around a doorway closed the only route to the rest of the
			// floor for the whole run - the bot then read its own map as "no way there".
			if (InDungeonBounds(ahead))
				MarkBlockedFor(ahead, 900);
			BeginWallFollow();
			circlingPosition = self;
			circlingUntilTick = ticks + 300;
		}
	} else {
		walkStuckTicks = 0;
	}

	// A chase that is not closing. Two routes of equal length round a corner or a doorway
	// flip their first step on every re-plan, so the hero paces while each order looks
	// successful. When the distance to the chased monster has not improved for a while,
	// leave it alone and let the next tick pick another target or another errand.
	if (attackedMonster != chaseProgressMonster) {
		chaseProgressMonster = attackedMonster;
		chaseBestDistance = 1 << 20;
		chaseProgressTick = ticks;
	}
	if (attackedMonster >= 0) {
		const int distance = self.WalkingDistance(Monsters[attackedMonster].position.tile);
		if (distance <= 1) {
			// Adjacent: there is nothing left to close. The timer used to expire here and ignore the
			// very monster that was chewing on the hero, and a surrounded hero (every neighbouring
			// tile taken) then had no route anywhere - the "stuck in the pack, never attacks" case.
			// The swing loop guard above already covers blows that really never land.
			chaseBestDistance = distance;
			chaseProgressTick = ticks;
		} else if (distance < chaseBestDistance) {
			chaseBestDistance = distance;
			chaseProgressTick = ticks;
		} else if (ticks - chaseProgressTick > ChaseProgressTicks) {
			// A monster behind a shut door is not unreachable - the door is in the way. The chase
			// walked up to the door and paced in front of it ("walks in front of the door and does
			// not open it"), so the door is opened before the monster is given up.
			Point door {};
			Point doorStand {};
			// "On the way" is the test, not "next to the monster": a door three tiles from the
			// target can sit twenty tiles from the hero, and the doorway between them is the one
			// that has to be opened. A closed door that is closer to the monster than the hero is
			// exactly a door on the route.
			const int heroDistance = self.WalkingDistance(Monsters[attackedMonster].position.tile);
			if (FindClosedDoor(*player, door, doorStand)
			    && door.WalkingDistance(Monsters[attackedMonster].position.tile) < heroDistance
			    && PathTo(*player, doorStand, false)) {
				TraceFmt("bot: monster %d is behind the door at (%d,%d), opening it", attackedMonster, door.x, door.y);
				NoteOrder("door", doorStand);
				chaseProgressTick = ticks;
				return;
			}
			TraceFmt("bot: chase on monster %d is not closing (distance %d), leaving it alone", attackedMonster, distance);
			if (attackedMonster >= 0)
			IgnoreMonster(attackedMonster, ticks + 1800);
			attackedMonster = -1;
			chaseTarget = -1;
			chaseProgressMonster = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			BeginWallFollow();
		}
	}

}

/** @brief Break the loops the per-action counters cannot see: a stale action, a trap area, a
 *  * burst of air swings, an animation the engine never finishes. */
void UpdateStuckWatchdogs(Player *player, Point self)
{
	static Point frozenTile {};
	static int frozenSince = 0;
	if (currlevel > 0) {
		if (self != frozenTile) {
			frozenTile = self;
			frozenSince = ticks;
		} else if (ticks - frozenSince > 300) {
			frozenSince = ticks;
			const int near = ThreatWithin(*player, 2);
			if (near >= 0 && !IsBusy(*player)) {
				if (!StepAway(*player, Monsters[near].position.tile))
					BeginWallFollow();
				TraceFmt("bot: frozen on (%d,%d) with monster %d near, stepping away", self.x, self.y, near);
			}
		}
		// Standing still with nothing to fight: the bot's own blocked map may have grown around the
		// hero (failed routes, written-off tiles) until every direction looked like a wall. Clearing it
		// and taking one free step is the cure - a stall in a corridor must never be permanent.
		if (ticks - frozenSince > 45 && ticks - lastCombatTick > 45 && !IsBusy(*player) && ThreatWithin(*player, 2) < 0) {
			// The sweep sector the bot is walking to may be the reason nothing happens (no route,
			// a cancelled walk): drop it together with the blocked map so a fresh one is chosen.
			if (sweepSector.x >= 0)
				MarkSweepSectorDone(sweepSector);
			exploreGoal = { -1, -1 };
			std::fill(blockedMap.begin(), blockedMap.end(), 0);
			// WanderStep() returns true when it merely re-issued a door errand, and a door that cannot
			// be walked to is exactly the loop this watchdog is here to break ("no step" printed over
			// and over with the hero in the same tile). Take one real step instead.
			bool stepped = false;
			for (const Direction dir : AllDirections) {
				if (!CanStep(*player, dir))
					continue;
				player->walkpath[0] = static_cast<int8_t>(dir);
				player->walkpath[1] = WALK_NONE;
				stepped = true;
				break;
			}
			if (!stepped) {
				// Every direction is refused by the engine: forget the door the crawl keeps aiming at
				// so the next decision is a different one, and say what the block looks like.
				Point door {};
				Point stand {};
				if (FindClosedDoor(*player, door, stand)) {
					doorIgnored = door;
					doorIgnoreUntil = ticks + 900;
				}
				TraceFmt("bot: no step for %d ticks on (%d,%d) and every direction is refused, forgetting the door", ticks - frozenSince, self.x, self.y);
			} else {
				TraceFmt("bot: no step for %d ticks, cleared the blocked map and stepped out of (%d,%d)", ticks - frozenSince, self.x, self.y);
			}
			frozenSince = ticks;
		}
	}
	// A quest errand that never gets closer is a trap for the whole floor: the trace was "act quest at
	// (39,86)" ordered for thousands of ticks while the hero paced between (66,53) and (66,54) and the
	// breakout re-ran the same errand every time. Write the tile off for a while once the distance stops
	// improving, so the sweep does something else and the floor can be finished.
	if (std::strcmp(orderKind, "quest") == 0 && orderAt.x >= 0) {
		static Point questTarget { -1, -1 };
		static int questBestDistance = 1 << 20;
		static int questSince = 0;
		const int questDistance = self.WalkingDistance(orderAt);
		if (questTarget != orderAt || questDistance < questBestDistance) {
			questTarget = orderAt;
			questBestDistance = questDistance;
			questSince = ticks;
		} else if (ticks - questSince > 1200) {
			TraceFmt("bot: the quest errand to (%d,%d) is not getting closer from (%d,%d), leaving it for now", orderAt.x, orderAt.y, self.x, self.y);
			MarkBlockedFor(orderAt, 6000);
			questTarget = { -1, -1 };
			questBestDistance = 1 << 20;
			questSince = ticks;
		}
	}
	// Nothing attacked for a long while while a monster stands in reach: fight it.
	if (currlevel > 0 && ticks - lastCombatTick > 240) {
		const int near = ThreatWithin(*player, 1);
		if (near >= 0 && !IsBusy(*player)) {
			const Direction dir = GetDirection(player->position.tile, Monsters[near].position.tile);
			if (dir != Direction::NoDirection) {
				monsterIgnoreUntil.fill(0);
				monsterUnhittableUntil.fill(0);
				attackedMonster = near;
				chaseTarget = -1;
				player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
				// Same order the ordinary attack path uses: the engine turns and swings.
				player->destAction = ACTION_ATTACKMON;
				player->destParam1 = near;
				attacksMade++;
				lastCombatTick = ticks;
				TraceFmt("bot: forced a swing at monster %d after %d ticks without combat", near, ticks - lastCombatTick);
			}
		}
	}
	// A pending action the engine never resolves keeps IsBusy() true forever, so the
	// bot stops thinking altogether. Clear it once it stops producing movement.
	if (player->destAction != ACTION_NONE) {
		if (self != actionGuardPosition) {
			actionGuardPosition = self;
			actionGuardTicks = 0;
		} else if (++actionGuardTicks > 60) {
			actionGuardTicks = 0;
			player->Stop();
			Trace("bot: stale action cleared");
		}
	} else {
		actionGuardTicks = 0;
		actionGuardPosition = self;
	}

	// "Not getting anywhere" watchdog: coverage, blows and useful actions are the only
	// progress this floor makes. When none of the three moves for ConfineTicks while the
	// hero stays inside a small area, the spot is a trap and the floor timer is too slow to
	// rescue it. Ignore every nearby monster, drop the chase and crawl out along a wall.
	if (ticks % 50 == 0) {
		const int cover = VisitedTiles();
		if (progressAnchor.x < 0) {
			// Distance does not reset the anchor: pacing over a wide area without a single
			// new tile, blow or action is exactly the "walking in circles" the watchdog is
			// for. Only real progress (coverage, blows, useful actions) below resets it.
			progressAnchor = self;
			progressAnchorTick = ticks;
			progressCover = cover;
			progressAttacks = attacksMade;
			progressUseful = usefulActions;
		}
		if (cover > progressCover || attacksMade != progressAttacks || usefulActions != progressUseful) {
			progressCover = cover;
			progressAttacks = attacksMade;
			progressUseful = usefulActions;
			progressAnchorTick = ticks;
			noProgressCount = 0;
		}
		if (currlevel > 0 && !goalReached && ticks - progressAnchorTick > ConfineTicks) {
			int ignoredNear = 0;
			for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
				const Monster &monster = Monsters[i];
				if (!activeMonsterFlag[i] || IsMonsterDead(monster))
					continue;
				const int distance = self.WalkingDistance(monster.position.tile);
				// Only far monsters are written off. This used to ignore everything past two
				// tiles for 3000 ticks, so after one breakout the hero walked past the very
				// monsters that would have ended the stall - the user saw it going by mobs
				// without attacking, with a dozen of them on the ignore list. Fighting is
				// progress: attacks reset the anchor that got us here.
				if (distance <= 6 || distance > 16)
					continue;
				IgnoreMonster(i, ticks + 900);
				ignoredNear++;
			}
			TraceFmt("bot: no progress for %d ticks (cov %d, attacks %d, actions %d), breaking out of the area (%d nearby monsters ignored)",
			    ticks - progressAnchorTick, cover, attacksMade, usefulActions, ignoredNear);
			attackedMonster = -1;
			chaseTarget = -1;
			chaseProgressMonster = -1;
			swingTarget = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			exploreGoal = { -1, -1 };
			BeginWallFollow();
			circlingPosition = self;
			circlingUntilTick = ticks + 600;
			progressAnchor = self;
			progressAnchorTick = ticks;
			progressCover = cover;
			progressAttacks = attacksMade;
			progressUseful = usefulActions;
			// One wall-crawl may still find a way out. Three breakouts in a row with no
			// single new tile, blow or action in between means this part of the floor is a
			// trap: leave it for the stairs instead of circling until the hard cap.
			noProgressCount++;
			if (noProgressCount >= 3) {
				noProgressCount = 0;
				// Only start the stair errand once: re-stamping stairIssuedTick on every
				// breakout restarted StairHardLimit, so the "stairs unreachable, forcing the
				// level change" fallback could never expire and the hero paced for ever.
				// Arena: the way down is the cleared hall, never a staircase. A stair order
				// set here shut the floor-wide hunt off (errandPending -> reach 1) while the
				// last twelve monsters still stood in the far corner: the hero paced tiles
				// it had already covered, the hall could never be cleared, and the order
				// itself could never be carried out - Descend() refuses the arena stairs,
				// since a hall has none until the last corpse. Break out, hunt instead.
				if (gbArenaMode) {
					TraceFmt("arena: no progress three times with %d monster(s) left, hunting the hall instead of the stairs", LiveLevelMonsterCount());
				} else if (!wantDescend) {
					Trace("bot: no progress three times in a row, leaving this area for the stairs");
					wantDescend = true;
					wantTown = false;
					stairOrderTick = ticks;
					stairIssuedTick = ticks;
					stairBestDist = 1 << 20;
					stairGoal = Point { -1, -1 };
				}
			}
		}
	}

	// Air-swing watchdog: a burst of misses means the whole nearby pack is unhittable right
	// now (moving, cornered, overlapping). Standing in it and swinging at nothing is worse
	// than taking a few hits to leave: ban the pack and walk away for a while.
	if (ticks % 50 == 0) {
		if (swingsIntoAir - airWatchBase >= 8 && ticks - airWatchTick < 1500) {
			int banned = 0;
			for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
				const Monster &monster = Monsters[i];
				if (!activeMonsterFlag[i] || IsMonsterDead(monster))
					continue;
				const int distance = self.WalkingDistance(monster.position.tile);
				// Never ban the pack in melee range: with every adjacent monster "unhittable",
				// the hero stops fighting and just stands in the crowd. Banning the distant
				// ones is enough to stop the air-swing loop and walk away.
				if (distance <= 2 || distance > 12)
					continue;
				monsterUnhittableUntil[i] = ticks + 3000;
				IgnoreMonster(i, ticks + 3000);
				banned++;
			}
			TraceFmt("bot: %d swings into air in %d ticks, leaving the fight (%d nearby monsters ignored)", swingsIntoAir - airWatchBase, ticks - airWatchTick, banned);
			attackedMonster = -1;
			chaseTarget = -1;
			swingTarget = -1;
			loopMonster = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			BeginWallFollow();
			circlingPosition = self;
			circlingUntilTick = ticks + 400;
			airWatchBase = swingsIntoAir;
			airWatchTick = ticks;
		} else if (ticks - airWatchTick > 1500) {
			airWatchBase = swingsIntoAir;
			airWatchTick = ticks;
		}
	}

	// Hard confine watchdog: a hero that has not left one small patch of floor for a long
	// time is trapped, whatever the counters say. Every per-action counter can look healthy
	// while the hero paces between the same few tiles, so this one only looks at distance:
	// the floor is left for the stairs instead of circling until the hard cap.
	{
		static Point confineAnchor { -1, -1 };
		static int confineSince = 0;
		const int dx = std::abs(self.x - confineAnchor.x);
		const int dy = std::abs(self.y - confineAnchor.y);
		if (confineAnchor.x < 0 || dx + dy > 6) {
			confineAnchor = self;
			confineSince = ticks;
		} else if (currlevel > 0 && !wantTown && !wantDescend && ticks - confineSince > 4000) {
			Trace("bot: confined to one small area, heading for the stairs");
			confineAnchor = { -1, -1 };
			wantDescend = true;
			wantTown = false;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			return;
		}
	}
	// Kill watchdog: a hero that is not fighting anything is the loop the player sees. The
	// floor is written off and left for the stairs; a fresh floor brings new monsters.
	// Experience was the old signal and it lies for an over-levelled hero: the engine scales
	// the gain by monsterLevel - playerLevel, so level 16 killing level-2 monsters every few
	// seconds gains exactly zero xp and every floor looked stalled. The live monster count is
	// honest - it falls on every kill and jumps when a new floor is generated.
	{
		static uint32_t lastExperience = 0;
		static int lastLiveMonsters = -1;
		static int experienceSince = 0;
		const int liveMonsters = LiveMonsterCount();
		if (player->_pExperience != lastExperience || liveMonsters != lastLiveMonsters) {
			lastExperience = player->_pExperience;
			lastLiveMonsters = liveMonsters;
			experienceSince = ticks;
		} else if (currlevel > 0 && !wantTown && !wantDescend && ticks - experienceSince > XpStallTicks) {
			TraceFmt("bot: no kill for %d ticks (%u xp, %d monsters alive), writing off this floor", ticks - experienceSince, static_cast<unsigned>(lastExperience), liveMonsters);
			experienceSince = ticks;
			MarkBlockedRegion(self);
			attackedMonster = -1;
			chaseTarget = -1;
			swingTarget = -1;
			loopMonster = -1;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			// Flat experience has two causes: monsters this floor still has (the bot is walking
			// past them) or a floor with nothing left to kill. Hunt in the first case, take the
			// stairs in the second.
			if (LiveMonsterCount() >= 5) {
				monsterIgnoreUntil.fill(0);
				monsterUnhittableUntil.fill(0);
				wantDescend = false;
				wantTown = false;
				Trace("bot: monsters remain on this floor, hunting instead of walking past them");
			} else {
				wantDescend = true;
				wantTown = false;
				Trace("bot: no monsters left on this floor, taking the stairs");
			}
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			return;
		}
	}
	// The same for an animation the engine never finishes: with an empty walkpath and
	// no pending action, a stalled chop keeps _pmode != PM_STAND forever, IsBusy() eats
	// every decision and the hero stands rooted for the rest of the run.
	if (player->_pmode != PM_STAND && self == pmodeGuardPosition) {
		if (++pmodeGuardTicks > PModeGuardTicks) {
			pmodeGuardTicks = 0;
			loopMonster = -1;
			player->_pmode = PM_STAND;
			NewPlrAnim(*player, player_graphic::Stand, player->_pdir);
			player->Stop();
			player->destAction = ACTION_NONE;
			Trace("bot: stuck animation cleared");
		}
	} else {
		pmodeGuardTicks = 0;
		pmodeGuardPosition = self;
	}

}

/** @brief Break the walks that never arrive: circling over one tile, rooted steps, frozen animations. */
void BreakStuckAnimations(Player *player, Point self)
{
	// Every errand has a stand point it wants, and a stand point the engine cannot reach
	// turns the walk orders into a ping-pong between two tiles: the bot reports steady
	// progress while it has actually been circling for thousands of ticks. Counting the
	// visits to each tile notices that, and the loop is broken by walking away.
	if (self != lastLoopPosition) {
		lastLoopPosition = self;
		const size_t spot = static_cast<size_t>(self.x + self.y * MAXDUNX);
		if (tileVisits[spot] < UINT16_MAX)
			tileVisits[spot]++;
		if (tileVisits[spot] == VisitLimit) {
			char line[96];
			std::snprintf(line, sizeof(line), "bot: circling around (%d,%d), breaking the loop", self.x, self.y);
			Trace(line);
			circlingPosition = self;
			circlingUntilTick = ticks + CircleBreakTicks;
			wanderDir = Direction::NoDirection;
			if (attackedMonster >= 0) {
				IgnoreMonster(attackedMonster, ticks + 600);
				attackedMonster = -1;
			}
			BeginWallFollow();
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
		}
	}
	levelTicks = ticks - levelStartTick;
	quietTicks = ticks - lastCombatTick;
	// The engine accepts the walk order and the hero still does not leave the tile: either
	// the first step of the route is blocked by something that never attacks, or the tile
	// itself refuses to let go. Planned steps keep growing, so every progress counter looks
	// healthy while the bot stands still for thousands of ticks.
	if (self != stillPosition) {
		stillPosition = self;
		stillSinceTick = ticks;
	} else if (!IsBusy(*player) && player->walkpath[0] != WALK_NONE && ticks - stillSinceTick > StillLimit) {
		char line[96];
		std::snprintf(line, sizeof(line), "bot: rooted at (%d,%d) for %d ticks, breaking free", self.x, self.y, ticks - stillSinceTick);
		Trace(line);
		// The route's first step is the clue: the router keeps handing back a step the engine
		// will not take (a diagonal squeezing between two solid corners, a tile something parks
		// on), so every re-plan died on this one tile. Jot that step down as blocked for a while
		// - the A* then walks around it - and drop the patch the hero was walking to, or the plan
		// that follows leads straight back into the same corner.
		const Direction firstStep = DirectionForWalkCode(player->walkpath[0]);
		player->Stop();
		std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
		stairOrderTick = ticks;
		stillSinceTick = ticks;
		if (sweepDest.x >= 0)
			sweepDest = { -1, -1 };
		bool freed = false;
		if (firstStep != Direction::NoDirection) {
			const Point refused = self + firstStep;
			MarkBlockedFor(refused, 900);
			TraceFmt("bot: the walk to (%d,%d) never started, marked it blocked and turned away from it", refused.x, refused.y);
			// Step away from the refused step. The old call, StepAway(*player, self), measured
			// every neighbour against the hero's own tile (distance zero), so no neighbour was
			// ever further away and it declined every time - the wander below did the moving.
			freed = StepAway(*player, refused);
		}
		if (!freed && player->_pdir != Direction::NoDirection)
			freed = StepAway(*player, self + player->_pdir);
		if (!freed) {
			// Boxed in: the neighbours are monsters the bot has written off, so shoving past
			// them fails and it stands there for ever. Fight whatever is in reach instead.
			monsterIgnoreUntil.fill(0);
			monsterUnhittableUntil.fill(0);
			const int blocker = ThreatWithin(*player, 1);
			if (blocker >= 0) {
				const Direction dir = GetDirection(player->position.tile, Monsters[blocker].position.tile);
				if (dir != Direction::NoDirection) {
					attackedMonster = blocker;
					player->destAction = ACTION_ATTACKMON;
					player->destParam1 = blocker;
					attacksMade++;
					lastCombatTick = ticks;
					NoteOrder("break-free attack", Monsters[blocker].position.tile);
					TraceFmt("bot: boxed in by monster %d at (%d,%d), fighting it", blocker, Monsters[blocker].position.tile.x, Monsters[blocker].position.tile.y);
					return;
				}
			}
			WanderStep(*player);
		}
	}
	// The engine can also freeze in the middle of a step: the walk animation reaches its
	// last frame and never lands the tile because something moved onto it (a monster that
	// stands there without attacking, a door that closed). Every counter the bot keeps
	// reads movement, so the hero stands in one spot for tens of thousands of ticks while
	// the level timer runs out. A frozen animation is unmistakable, so break that one too.
	{
		const int frame = player->AnimInfo.currentFrame;
		const int counter = player->AnimInfo.tickCounterOfCurrentFrame;
		if (frame == animFrozenFrame && counter == animFrozenCounter) {
			if (animFrozenSinceTick != 0 && ticks - animFrozenSinceTick > StillLimit) {
				char line[96];
				std::snprintf(line, sizeof(line), "bot: walk frozen at (%d,%d) for %d ticks, breaking free", self.x, self.y, ticks - animFrozenSinceTick);
				Trace(line);
				player->Stop();
				std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
				stillSinceTick = ticks;
				animFrozenSinceTick = 0;
				if (!StepAway(*player, self))
					WanderStep(*player);
			}
		} else {
			animFrozenFrame = frame;
			animFrozenCounter = counter;
			animFrozenSinceTick = ticks;
		}
	}

}

/** @brief Judge the swing ordered a few ticks ago: did the monster it was aimed at lose blood? */
namespace {
/** @brief Wide swings on one monster before it is written off. */
constexpr int WideSwingLimit = 6;
/** @brief Monster the wide swings are counted against. */
int airTarget = -1;
int airCount = 0;
} // namespace

void UpdateSwingVerdict()
{
	// Resolve the previous swing: did the monster it was aimed at actually lose blood?
	if (swingTarget >= 0) {
		const Monster &swung = Monsters[swingTarget];
		if (swung.hitPoints < swingHitsBefore) {
			swingsLanded++;
			airTarget = -1;
			airCount = 0;
			swingTarget = -1;
		} else if (swung.isInvalid) {
			swingTarget = -1; // it died to something else: no verdict
		} else if (swung.hitPoints > swingHitsBefore) {
			swingTarget = -1; // it healed, the sample is spoiled
		} else if (swung.position.tile != swingTile) {
			// The monster stepped off the tile the blow was aimed at: a moving target is not a
			// wide swing, and counting it as one wrote off healthy monsters after six blows.
			swingTarget = -1;
		} else if (ticks - swingAtTick > 40) {
			// A full swing animation later the monster is untouched: the blow went wide.
			// A monster that eats wide blow after wide blow is behind a railing or a diagonal
			// the hero cannot reach from where it stands; writing it off for a while is what
			// stops the "swings at nothing for ever" loop.
			swingsIntoAir++;
			const int wideTarget = swingTarget;
			if (wideTarget == airTarget) {
				airCount++;
			} else {
				airTarget = wideTarget;
				airCount = 1;
			}
			if (airCount >= WideSwingLimit) {
				MarkUnhittable(wideTarget, ticks + 1800);
				TraceFmt("bot: monster %d never took a blow, written off for a while", wideTarget);
				airCount = 0;
				airTarget = -1;
			}
			TraceFmt("bot: swing at monster %d never landed", wideTarget);
			swingTarget = -1;
		}
	}
}

/** @brief Sip a potion when hurt and keep the checkpoint save fresh. */
void NormalModeUpkeep(Player *player)
{
	// Normal mode housekeeping: sip a potion when hurt and keep the save file fresh, so a
	// death costs a floor instead of the whole run.
	if (NormalMode()) {
		if (player->_pHitPoints * 3 < player->_pMaxHP)
			DrinkHealPotion(*player);
		if (ticks - lastSaveTick >= SaveInterval) {
			lastSaveTick = ticks;
			Autosave();             // safe spots only: a checkpoint in a losing fight is a death loop
		}
	}

}

/** @brief Spend the stat points a level-up granted, wear the best gear, fill the belt, mark the map. */
void UpdateHeroUpkeep(Player *player, Point self)
{
	// Announce a level-up: the points it grants are spent just below, and a trace line that
	// pairs the two makes the allocation easy to follow.
	if (player->getCharacterLevel() != lastPlayerLevel) {
		if (lastPlayerLevel >= 0) {
			TraceFmt("bot: hero level %d -> %d (hp %d/%d, %d stat point(s) to spend)",
			    lastPlayerLevel, player->getCharacterLevel(), player->_pHitPoints, player->_pMaxHP, player->_pStatPts);
			NoteMoment(std::string("Level ") + std::to_string(player->getCharacterLevel()) + " reached", UiFlags::ColorWhitegold);
		}
		lastPlayerLevel = player->getCharacterLevel();
	}
	// The farm after two deaths ends as soon as the hero is stronger.
	if (grindFloor > 0 && player->getCharacterLevel() > grindHeroLevel) {
		TraceFmt("bot: hero level %d reached, the farm stop at level %d is over", player->getCharacterLevel(), grindFloor);
		grindFloor = 0;
	}
	// Spend the points the last level-up granted before choosing gear: a stat raised here can
	// make the better weapon in the pack usable, and WearBestGear below then puts it on.
	SpendStatPoints(*player);
	// Wear the best thing in the pack. The engine's auto-equip only fills empty slots, so
	// without this step a better sword found or bought while one was already worn stayed in
	// the pack for ever: the hero fought with the old weapon and the bot kept buying the
	// same "upgrade" on every town trip.
	WearBestGear(*player);
	// Potions bought in town sit in the pack until someone drags them to the belt; do it.
	// The same beat drops empty husks an old build may have copied into the pack.
	if (ticks % 50 == 0) {
		CompactInventory(*player);
		StockBelt(*player);
	}
	MarkVisited(self);
	// Treat seen-but-unwalked floor as explored: only the black (unseen) areas stay frontiers.
	if (ticks % 20 == 0)
		MarkSeenTiles();
	if (ticks % 600 == 0) {
		// type/quality/statflag/durability/gear-score/value: the score is the same number the
		// smith's rack is judged by, so "why was that not bought" is answerable from one line.
		char body[320] = "";
		for (int slot = 0; slot < NUM_INVLOC; slot++) {
			const Item &worn = player->InvBody[slot];
			char one[40];
			if (worn.isEmpty())
				std::snprintf(one, sizeof(one), " %d:-", slot);
			else
				std::snprintf(one, sizeof(one), " %d:%d/%d/f%d/d%d/s%d/v%d", slot, static_cast<int>(worn._itype), worn._iMagical, worn._iStatFlag ? 1 : 0, worn._iDurability, GearScore(*player, worn), worn._iIvalue);
			std::strncat(body, one, sizeof(body) - std::strlen(body) - 1);
		}
		TraceFmt("bot: body%s%s", body, IsUnarmed(*player) ? " | UNARMED" : "");
	}
}


/** @brief Arrows in a row that never touched one monster before it is written off. */
namespace {
constexpr int WideShotLimit = 3;
int airShotTarget = -1;
int airShotCount = 0;
} // namespace

void UpdateShotVerdict()
{
	if (shootTarget < 0)
		return;
	const int id = shootTarget;
	const Monster &shot = Monsters[id];
	if (shot.isInvalid || (shot.hitPoints >> 6) <= 0) {
		// It died to something else: no verdict on the arrow.
		shootTarget = -1;
		return;
	}
	if (shot.hitPoints < shotHitsBefore) {
		// The arrow found it. Until now a hit was silent - it just cleared the sample - so the
		// trace could prove every miss and none of the hits, and a run with 68 arrows and no
		// lines looked identical to a run with 68 arrows that all flew true.
		// "hits" in the tick line is a bow hero's hits too: arrows only bumped attacksMade, so
		// every archer run read attacks=848 hits=0 and looked like it never touched anything
		// while it was clearing the floor.
		swingsLanded++;
		TraceFmt("bot: arrow hit monster %d for %d hp (%d left), %d missed in a row before it",
		    id, (shotHitsBefore - shot.hitPoints) >> 6, shot.hitPoints >> 6, airShotCount);
		airShotTarget = -1;
		airShotCount = 0;
		shootTarget = -1;
		return;
	}
	if (shot.hitPoints > shotHitsBefore) {
		shootTarget = -1; // it healed, the sample is spoiled
		return;
	}
	// Wait until the arrow has had time to arrive: flight ticks plus the draw that loosed it.
	if (ticks - shotAtTick < shotFlightTicks + 20)
		return;
	shootTarget = -1;
	if (airShotTarget == id) {
		airShotCount++;
	} else {
		airShotTarget = id;
		airShotCount = 1;
	}
	TraceFmt("bot: arrow at monster %d (%d,%d) never landed, %d in a row", id, shot.position.tile.x,
	    shot.position.tile.y, airShotCount);
	if (airShotCount >= WideShotLimit) {
		// Three clean-looking shots that touch nothing mean the line is not as clean as the
		// geometry says - a railing, a grille, a monster inside a wall. Railing it here is what
		// stops the archer emptying the quiver into the fence for the rest of the floor.
		TraceArrowLine(shotFrom, shotAimTile);
		TraceFmt("bot: %d arrows never touched monster %d at (%d,%d), written off for a while",
		    airShotCount, id, shot.position.tile.x, shot.position.tile.y);
		MarkUnhittable(id, ticks + 6000);
		IgnoreMonster(id, ticks + 6000);
		airShotCount = 0;
		airShotTarget = -1;
	}
}

} // namespace devilution::bot
