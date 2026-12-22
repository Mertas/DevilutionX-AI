/**
 * @file bot/tick.cpp
 *
 * Implementation of the tick pipeline.
 */
#include "bot/tick.h"

#include "engine/random.hpp"

#include "inv.h"

#include "loadsave.h"

#include "pfile.h"

#include "bot/strategy.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bot/combat.h"
#include "bot/diag.h"
#include "bot/doors.h"
#include "minitext.h"
#include "bot/explore.h"
#include "bot/items.h"
#include "bot/level.h"
#include "bot/loot.h"
#include "bot/monsters.h"
#include "bot/supervisor.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/objects.h"
#include "bot/pickup.h"
#include "bot/rooms.h"
#include "bot/shops.h"
#include "bot/stash.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/town.h"
#include "bot/trace.h"
#include "bot/watchdog.h"
#include "diablo.h"
#include "gamemenu.h"
#include "gmenu.h"
#include "options.h"
#include "menu.h"
#include "player.h"
#include "items.h"
#include "spells.h"
#include "quests.h"
#include "utils/log.hpp"

namespace devilution::bot {

/** @brief Tick of the last "door" order, whatever branch issued it. */
static int lastDoorOrderTick = -100000;

void ResetRunState();

/** @brief Tick of the last "build a new game" request, -1 when none is pending. */
static int restartRequestedTick = -1;
/** @brief A death has loaded the checkpoint and the new game is still to be asked for. */
static bool newGameAfterLoad = false;

/** @brief Decide whether the pack or the sweep earns a walk to town, and start it. */
bool MaybeGoTown(Player *player, bool swept, bool floorDone)
{
	// A trip home does not need a finished floor: a full pack is worth the walk up even
	// mid-floor, and the visit ends by walking back down to this same floor.
	// There is no "run home because the hero is hurt" trip: a hero below half health with an
	// empty belt used to walk for town, the escape turned into a forced level change at the
	// first big hit, and one such escape walked her 9 -> 8 -> 7 -> 6. She fights with what
	// she has now; if that is not enough she dies and the death path starts a new game with
	// the same character.
	// A trip home has to earn itself: an empty belt, a pack too full to pick anything up, or
	// loot worth selling from a floor that is already swept.
	// An empty belt alone is not worth a walk home: without gold no counter can fill it, and
	// the trip itself cleared townPotionsDone, so the hero bounced town -> stairs -> town for
	// ever. The trip needs money, and a trip that came back empty-handed buys silence for a while.
	const bool restockCooldown = restockFailedTick < 0 || ticks - restockFailedTick > RestockRetryTicks;
	// An empty belt alone is no longer a ticket home: the hero used to leave an un-swept floor
	// for a restock that the town could not fill, then walk straight back down and ask again
	// (49 trips and 102 level changes in one run). The belt is filled as part of the trip that
	// ends a swept floor; a full pack still earns a walk out at any moment.
	// A walk out for pack space only earns itself when something in the pack can be sold:
	// without junk the smith has nothing to buy and the hero came back with the same pack,
	// left again on the next "no room", and bounced town <-> dungeon eight times in a row.
	// The walk home also has to pay for itself: one rusty sword worth five gold is not worth
	// crossing Tristram, while a pack with a real load of loot is. A genuinely full pack
	// still goes home at once, whatever the loot is worth.
	const int junkValue = JunkValue(*player);
	const bool hasJunk = junkValue > 0;
	// A real "no room in the pack" failure earns the walk home on its own: the hero cannot
	// take the next drop, the chest loot or a quest piece until the pack is emptied. Waiting
	// for fifty gold worth of junk left the bot standing next to a book it could not lift
	// while it kept diving, which is exactly what the player reported.
	const bool packNeedsTrip = hasJunk && (packFull || player->_pNumInv >= 32);
	// "The pack is nearly full" is about free cells, not item count: forty small items and a
	// two-by-three suit of armour are not the same thing. With fewer than a handful of free
	// cells the hero goes to town to sell, identify and stash, even when nothing has failed
	// to fit yet - that was the missing trigger behind "inventory almost full, still diving".
	const int freeCells = FreeInventoryCells(*player);
	const bool packCrowded = freeCells <= 2;
	const bool crowdedTrip = packCrowded && restockCooldown;
	const bool restock = restockCooldown && !townSoldOut && packNeedsTrip && floorDone;
	const bool worthlessFloor = !IsUnarmed(*player) && player->getCharacterLevel() >= static_cast<int>(currlevel) + 6;
	const bool sellTrip = floorDone && !townSoldOut && hasJunk && freeCells <= 8 && !worthlessFloor;
	const bool clearedTrip = swept && sweptTripLevel != currlevel && !worthlessFloor;
	// A better piece just went on: the old one is in the pack and the smith should buy it.
	// Only after the floor is finished: a mid-floor walk home reloads the level, so the whole
	// sweep starts over for the price of one old sword.
	const bool gearTrip = gearSaleWanted && hasJunk && (swept || floorDone);
	// Ogden's sign has exactly one buyer in the game, and it is not Snotspill: his talk takes
	// the banner out of the pack and closes the quest on the spot (the L4 trace handed it over
	// at the stairs, and Tristram never heard about it). The moment the banner is in the pack
	// the trip home outranks everything else - including a descend order already raised.
	const bool signTrip = currlevel > 0 && FindQuestItem(*player, IDI_BANNER) >= 0;
	if (NormalMode() && signTrip && !wantTown) {
		if (wantDescend) {
			wantDescend = false;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
		}
		if (IsBusy(*player))
			player->Stop();
		Autosave();
		townLeaveSwept = swept || floorDone;
		GoTown(*player, "Ogden's sign");
		return true;
	}
	// On the way back from town the floor was just reloaded and skipSweepAfterTown is set, so
	// floorDone is true before a single tile is seen. Selling its loot now sends the hero home
	// again, and the trip back reloads the floor again: a town <-> dungeon loop that never
	// descends. Only survival reasons may interrupt the walk to the stairs.
	if (skipSweepAfterTown && !crowdedTrip)
		return false;
	// The floor budget keeps the hero from leaving for trivial reasons in its second half, but
	// a full pack always earns the walk home: with no room he can neither loot nor fight on.
	if (levelTicks > LevelLimit / 2 && !packNeedsTrip && !crowdedTrip)
		return false;
	// A pack that refused a pickup goes home even mid-floor: the errand is not about the
	// loot already sold, it is about the pack being unable to take anything else.
	// A pack that refused a pickup goes home even mid-floor: the hero cannot take the chest
	// loot, the quest piece or the next drop until room is made. Nothing to sell is still a
	// reason to go (identify and the stash free cells too); townSoldOut stops the bounce when
	// a visit really had nothing to do.
	const bool packTrip = packFull && restockCooldown && !townSoldOut;
	if (NormalMode() && !wantTown && !wantDescend && (clearedTrip || sellTrip || restock || crowdedTrip || gearTrip || packTrip)) {
		if (IsBusy(*player))
			player->Stop();
		Autosave();
		if (clearedTrip)
			sweptTripLevel = currlevel;
		// Remember whether this trip leaves a finished floor behind: only then is skipping the
		// sweep on the way back right. A mid-floor trip (pack, hurt) must resume the sweep.
		townLeaveSwept = swept || floorDone;
		GoTown(*player, gearTrip ? "old gear to sell" : (sellTrip ? "loot to sell" : (clearedTrip ? "floor cleared" : (restock ? "needs restocking" : (packTrip ? "pack refused a pickup" : "pack nearly full")))));
		return true;
	}
	return false;
}

/**
 * @brief A monster is on this floor only when the tile map points at it.
 *
 * Monsters[] keeps the slot of every unique the hero has ever met, and the engine does not
 * clear the dead ones of a floor she has left: a level-3 trace read "13 alive" while
 * LiveLevelMonsterCount() found one - the other twelve had no dMonster marker at all. Counting
 * phantoms kept Clear open for its whole limit ("one mob on the floor, the bot paces the wall")
 * and made the straggler rule see monsters that do not exist. The tile map is the same proof
 * the engine itself uses to place a monster.
 */
static bool MonsterOnThisFloor(int index)
{
	const Monster &monster = Monsters[index];
	const auto occupied = [index](Point at) {
		if (at.x < 0 || at.x >= MAXDUNX || at.y < 0 || at.y >= MAXDUNY)
			return false;
		const int value = dMonster[at.x][at.y];
		return value == index + 1 || value == -(index + 1);
	};
	return occupied(monster.position.tile) || occupied(monster.position.future);
}

static int ReachableLiveMonsters()
{
	int count = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (!activeMonsterFlag[i] || !MonsterOnThisFloor(i))
			continue;
		const Monster &monster = Monsters[i];
		if (IsMonsterDead(monster) || CanTalkToMonst(monster) || monster.isPlayerMinion())
			continue;               // the hero's own golem is not a job
		// A unique the bot refuses to fight is not a job either: it counted here, so the hero
		// sat on the cleared floor for the whole Clear limit waiting for a Butcher he had been
		// told to leave alone, with eleven chests still shut.
		if (MyPlayer->getCharacterLevel() < 10 && IsForbiddenUnique(monster) && !MayFightForbiddenUnique(*MyPlayer))
			continue;
		if (ReachDistanceNear(monster.position.tile) < 0)
			continue;
		count++;
	}
	return count;
}

// A floor is a loot job once fewer than FewMonstersLeft monsters are left and none of them can
// be walked to at all.
static const int FewHuntStallTicks = 900;

/**
 * @brief Few monsters left and not one of them can be walked to.
 *
 * A floor with fewer than ten monsters left is a floor to loot only when the router cannot bring
 * the hero to any of them - a pocket behind a wall, a tile it refuses. A straggler twenty, forty,
 * sixty tiles off is still a job: the hero walks there and kills it. The old test asked for a
 * short errand (eighteen tiles) and gave up on anything further, which is how the hero ended a
 * hall run wandering the loot with one body at (72,72) and the portal shut.
 */
static bool StragglersOutOfSight()
{
	if (MyPlayer == nullptr)
		return false;
	int alive = 0;
	int nearest = -1;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (!activeMonsterFlag[i] || !MonsterOnThisFloor(i))
			continue;
		const Monster &monster = Monsters[i];
		if (IsMonsterDead(monster) || CanTalkToMonst(monster) || monster.isPlayerMinion())
			continue;
		if (MyPlayer->getCharacterLevel() < 10 && IsForbiddenUnique(monster) && !MayFightForbiddenUnique(*MyPlayer))
			continue;
		alive++;
		const int walk = ReachDistanceNear(monster.position.tile);
		if (walk >= 0 && (nearest < 0 || walk < nearest))
			nearest = walk;
	}
	if (alive == 0 || alive > FewMonstersLeft)
		return false;
	// Far is not gone: only a floor where no straggler can be walked to is a floor to loot.
	return nearest < 0;
}

/**
 * @brief Has the quest pass stopped making progress?
 *
 * QuestWorkLeft() can stay true for a quest whose object the hero cannot reach this
 * visit; the errands then decline every tick and the pass would burn its whole cap
 * (8000 ticks of standing around) before the stairs win. A quest order is any errand
 * actually issuing one (stamped in Tick); none for 900 ticks into the pass, past the
 * 300-tick grace, closes it: the work is left for the next visit, the floor is not.
 */
static bool QuestPhaseStalled()
{
	// A fight in progress is progress too: the errands decline while a monster is in reach
	// (they would fight the same tick), and killing the guards is what unlocks the talk.
	return floorPhase == FloorPhase::Quests && ticks - floorPhaseSince > 300 && ticks - lastQuestOrderTick > 900
	    && ticks - lastCombatTick > 900;
}

/**
 * @brief Advance the floor's pass when the current one has nothing left.
 *
 * The order is the request: clear the floor of monsters and of the fog first, then take every
 * item and every container, and only then walk the quest. Each pass also has a cap, so a floor
 * with one unreachable corner still ends. Inside a side area (the Chamber of Bone and friends)
 * the pass is frozen: that area is walked by the set-level code of the tick, and switching the
 * phase there would send the hero back up before the chamber is done.
 */
static void UpdateFloorPhase()
{
	if (setlevel || MyPlayer == nullptr)
		return;
	if (floorPhaseLevel != currlevel) {
		ResetFloorPhase(currlevel == 0 ? "town" : "new floor");
		return;
	}
	const int elapsed = ticks - floorPhaseSince;
	// Monsters sealed off when a pass ended come out later: the sign chamber's wall opens, a
	// door is smashed, a room behind the pack is entered. The L4 trace ended Clear with 26
	// monsters alive, then the chamber opened, 22 of them became reachable - and the floor was
	// already in "done", where nothing is fought. A real pack (more than ten, the same line the
	// clear pass uses) sends the floor back to Clear once. Once per level only: a floor whose
	// cap keeps expiring with the same unreachable pack must not ping-pong between passes.
	static int recalledLevel = -1;
	if (floorPhase != FloorPhase::Clear && recalledLevel != currlevel
	    && ReachableLiveMonsters() > FewMonstersLeft) {
		recalledLevel = currlevel;
		SetFloorPhase(FloorPhase::Clear, "monsters came out");
		return;
	}
	// Arena: the hall has no stairs until the last corpse (Descend() refuses them), so a pass
	// advance there is a self-deadlock - the loot sweep cuts its targets at the defence radius
	// and never touches the twelve monsters asleep across the hall, while the kill pass is the
	// only thing that opens the way out. The recall above is one-shot and was spent on the way
	// in, long before the clear cap expired; the hall needs the rule itself.
	if (gbArenaMode && currlevel > 0 && ReachableLiveMonsters() > 0) {
		if (floorPhase != FloorPhase::Clear)
			SetFloorPhase(FloorPhase::Clear, "arena kill list");
		return;
	}
	// A rage bargain holds the pass on Clear: the hero hunts and fights, loot and errands wait
	// until it runs out. Bought in town it simply does nothing there (currlevel == 0 keeps off).
	if (currlevel > 0 && SupervisorRageActive()) {
		if (floorPhase != FloorPhase::Clear)
			SetFloorPhase(FloorPhase::Clear, "supervisor rage");
		return;
	}
	switch (floorPhase) {
	case FloorPhase::Clear:
		// The count is the engine's: LiveLevelMonsterCount() only sees monsters standing on the
		// loaded map, while a raw pass over activeMonsterFlag also sees the floor the hero came
		// from - a live floor read "13 alive" with one imp left on it, and the hero paced an
		// empty level until the clear limit ran out. Ten monsters or fewer used to be a floor to
		// loot the moment the count dropped, which is what left the hero picking chests with one
		// body alive forty tiles off and the hall portal shut. Only stragglers nobody can walk
		// to are left for the next visit; the rest are hunted to the last corpse.
		if (currlevel > 0 && LiveLevelMonsterCount() <= FewMonstersLeft && !LiveLevelUniqueMonsterAlive()
		    && StragglersOutOfSight()) {
			SetFloorPhase(FloorPhase::Loot, "few left");
			break;
		}
		if (ReachableLiveMonsters() > 0 && elapsed < ClearPhaseLimit)
			return;
		if (elapsed < ClearPhaseLimit) {
			// Ten stragglers or fewer that the router cannot bring the hero to are not worth the
			// rest of the clear limit: take the loot pass. They stay on the map and are dealt
			// with on the next visit - pacing an empty room for a monster nobody can find is
			// how a floor ends up half-looted.
			if (ticks - lastCoverTick > FewHuntStallTicks && StragglersOutOfSight() && !LiveLevelUniqueMonsterAlive()) {
				SetFloorPhase(FloorPhase::Loot, "few left");
				break;
			}
			// Nothing left to kill and the map has stopped growing: the frontier the search
			// still offers is one the hero cannot reach (a pocket behind a wall, a tile the
			// pathfinder refuses). Sitting in Clear for the rest of the limit parks the hero in
			// an empty room - p10 spent 7600 ticks there with the coverage frozen at 3012.
			// Nothing to kill and nothing to explore ends Clear right here. The coverage stall
			// timer used to be the only key, and any four fresh tiles (a barrel smashed beside
			// the hero) reset it: a floor with a dozen monsters behind a wall the router cannot
			// enter paced along the wall for thousands of ticks with sixty piles in plain sight.
			Point frontier {};
			const bool hasFrontier = FindExplorationTarget(*MyPlayer, MyPlayer->position.tile, frontier);
			if (ReachableLiveMonsters() == 0 && elapsed > ClearStallTicks / 5
			    && (!hasFrontier || ticks - lastCoverTick > ClearStallTicks)) {
				// Say which of the two it was: "no frontier" is a map the search refuses,
				// "nothing to explore" is a map that is walked out.
				SetFloorPhase(FloorPhase::Loot, hasFrontier ? "no frontier" : "nothing to explore");
				break;
			}
			if (hasFrontier)
				return;         // the map still has somewhere to go
		}
		SetFloorPhase(FloorPhase::Loot, ReachableLiveMonsters() > 0 ? "clear cap" : "cleared");
		break;
	case FloorPhase::Loot:
		if (elapsed >= LootPhaseLimit) {
			// The cap used to end the pass no matter what the floor looked like: the hero went
			// down the stairs with gold, chests and barrels still waiting behind. A floor is
			// left when the floor is empty, so the cap only applies to an empty one.
			if (!LootWorkLeft(*MyPlayer)) {
				SetFloorPhase(FloorPhase::Quests, "loot cap");
				break;
			}
			if (levelTicks >= LootHoldLimit) {
				Trace("bot: loot has held the floor past the hold limit, moving on with loot still on it");
				SetFloorPhase(FloorPhase::Quests, "loot hold over");
				break;
			}
			if (ticks % 600 == 0)
				TraceFmt("bot: loot pass over the cap (%d ticks) with work still on the floor, keeping at it", elapsed);
			return;
		}
		if (LootWorkLeft(*MyPlayer))
			return;
		// Loot is done but the floor is not: a reachable straggler is still a job. The pass
		// stays and the combat exemption below lets the fight own the tick (the loot queue
		// has nothing left to protect), so the floor ends truly clear instead of with the
		// last few bodies standing over the emptied rooms.
		if (ReachableLiveMonsters() > 0)
			return;
		// Nothing the queue wants is left. Dump the audit right here, not on a tick that may
		// never come: this is the exact moment the floor was declared clean with chests and
		// piles still on it.
		TraceLootAudit(*MyPlayer);
		SetFloorPhase(FloorPhase::Quests, "looted");
		break;
	case FloorPhase::Quests: {
		// Loot that showed up after the loot pass (a pack killed on the way to the quest, a
		// pile the hero walked past) sends the hero back: the floor is not done while it has
		// something to collect on it.
		if (LootWorkLeft(*MyPlayer)) {
			SetFloorPhase(FloorPhase::Loot, "loot left");
			break;
		}
		const bool questsLeft = QuestWorkLeft();
		const bool stalled = QuestPhaseStalled();
		if (questsLeft && !stalled && elapsed < QuestPhaseLimit)
			return;
		// Quest work is done (or stalled past helping): reachable monsters are still a
		// job, and the combat exemption lets the fight own the tick while they remain.
		// The cap still ends the pass outright, so a floor that cannot be finished
		// cannot be held by this either.
		if (ReachableLiveMonsters() > 0 && elapsed < QuestPhaseLimit)
			return;
		if (!questsLeft)
			TraceFmt("bot: quests closed as done on level %d: banner qactive=%d qvar1=%d qlvl=%d avail=%d setlevel=%d",
		    currlevel, static_cast<int>(Quests[Q_LTBANNER]._qactive), static_cast<int>(Quests[Q_LTBANNER]._qvar1),
		    static_cast<int>(Quests[Q_LTBANNER]._qlevel), Quests[Q_LTBANNER].IsAvailable() ? 1 : 0, setlevel ? 1 : 0);
		SetFloorPhase(FloorPhase::Done, stalled ? "quest stall" : questsLeft ? "quest cap" : "no quests");
		break;
	}
	case FloorPhase::Done:
		// The last pass is not a licence to walk past a shut chest: loot that showed up after
		// the passes (a chest the hero was standing on, a pile behind the last kill) sends the
		// hero back to the loot pass instead of holding her at the stairs with it in sight.
		if (LootWorkLeft(*MyPlayer)) {
			SetFloorPhase(FloorPhase::Loot, "loot left late");
			break;
		}
		break;
	}
}

/**
 * @brief One tick of the bot: the whole decision pipeline, once per game frame.
 *
 * The phases run in a fixed order and the first one that takes an order ends the tick with an
 * early return. Read it top to bottom as a checklist: safety nets, bookkeeping, town, combat,
 * then the floor sweep.
 *
 * A pending destAction is never cleared here just because the hero stands: the engine
 * processes the action in game_loop (CheckNewPath) after this tick, and clearing it ate the
 * orders issued while a step was finishing (the hero "searched" the same chest forever).
 * UpdateStuckWatchdogs() clears only orders that really hang.
 */
void Tick()
{
	// Heartbeat before every guard. When the bot looks frozen the trace used to go completely silent,
	// and from the outside a paused game, a pending action and a dead hero look identical. This line
	// is written no matter which guard stops the tick, so the reason is always on record.
	// Counted before every guard below, so "no heartbeat at all" means bot::Tick() is not called
	// (the engine is not in its loop), not that some guard returned early.
	heartbeat++;
	UpdateSupervisor();
	if (heartbeat % 300 == 0 && MyPlayer != nullptr) {
		TraceFmt("bot: heartbeat tick=%d enabled=%d paused=%d menu=%d pmode=%d dest=%d hp=%d order=%s%s",
		    ticks, IsEnabled() ? 1 : 0, PauseMode, (!gbIsMultiplayer && gmenu_is_active()) ? 1 : 0,
		    static_cast<int>(MyPlayer->_pmode), static_cast<int>(MyPlayer->destAction),
		    static_cast<int>(MyPlayer->_pHitPoints >> 6), orderKind, MyPlayerIsDead ? " dead=1" : "");
	}
	// PROBE: the movement state, so a hero that stands still can be explained from the trace.
	// The two direction masks are the bot's own step test and the engine's PlrDirOK() over the
	// eight directions (S,SW,W,NW,N,NE,E,SE): when they disagree the bot orders a step the
	// engine refuses, and when both say yes but the hero does not move, the walk itself is not
	// running. anim reports the logic animation frame so a stalled walk is visible too.
	if (ticks % 150 == 0 && MyPlayer != nullptr) {
		const Player &hero = *MyPlayer;
		char canMask[9] = {};
		char engMask[9] = {};
		for (int d = 0; d < 8; d++) {
			const Direction dir = static_cast<Direction>(d);
			canMask[d] = CanStep(hero, dir) ? '1' : '0';
			engMask[d] = PlrDirOK(hero, dir) ? '1' : '0';
		}
		TraceFmt("bot: probe tick=%d tile=(%d,%d) fut=(%d,%d) tmp=(%d,%d) pmode=%d act=%d walk=%d,%d,%d,%d pdir=%d order=%s at=(%d,%d) why=%s can=%s eng=%s anim=%d/%d",
		    ticks, hero.position.tile.x, hero.position.tile.y, hero.position.future.x, hero.position.future.y,
		    hero.position.temp.x, hero.position.temp.y,
		    static_cast<int>(hero._pmode), static_cast<int>(hero.destAction),
		    static_cast<int>(hero.walkpath[0]), static_cast<int>(hero.walkpath[1]),
		    static_cast<int>(hero.walkpath[2]), static_cast<int>(hero.walkpath[3]),
		    static_cast<int>(hero._pdir), orderKind, orderAt.x, orderAt.y, lastOrderWhy, canMask, engMask,
		    hero.AnimInfo.currentFrame, hero.AnimInfo.numberOfFrames);
	}

	// Quest texts (Ogden, the books of the Chamber of Bone, the story books) are modal screens:
	// the game waits for a key that the bot never presses. They are dismissed before the bot
	// state is checked: a text left on screen when the bot was stopped is modal for the *player*
	// too - the cursor stopped highlighting monsters and loot and clicks did nothing.
	if (qtextflag) {
		qtextflag = false;
		Trace("bot: closed the quest text");
	}

	if (!IsEnabled())
		return;
	// A launch that asked for the bot (DEVX_BOT) wins over a stale "Auto-play" off in
	// the ini, and DEVX_BOT_GOAL seeds the target level once (see bot/settings.cpp).
	SeedBotOptionsFromEnv();
	// Why does a travelling hero stand still? Every early exit that can stop the tick while a town
	// trip is pending says so, once every 300 ticks: the log then names the exact branch instead of
	// leaving a silent gap ("it just stands in front of the portal").
	const auto noteEarlyExit = [](const char *why) {
		if (wantTown && ticks % 60 == 0 && MyPlayer != nullptr) {
			TraceFmt("bot: tick stops (%s) with wantTown, destAction=%d pmode=%d busy=%d", why,
			    static_cast<int>(MyPlayer->destAction), static_cast<int>(MyPlayer->_pmode), IsBusy(*MyPlayer) ? 1 : 0);
		}
	};
	if (ConsumeStateReset())
		ResetRunState();
	// A new game was requested and the engine has not built it yet. This check sits before every
	// other guard (pause, menu, manual control): the screenshot of the failure was the in-game menu
	// open over a dead hero, where the pause guard swallowed the tick for ever and the game simply
	// sat there. While the request is pending it is repeated until the world really changes.
	if (restartRequestedTick >= 0) {
		if (ticks - restartRequestedTick > 90) {
			Trace("bot: the new game did not start, repeating the engine New Game");
			gamemenu_off();
			gbRunGameResult = true;
			gamemenu_new_game();
			restartRequestedTick = ticks;
		}
		return;
	}
	// One step at a time. Every decision branch used to be free to replace the order of the previous
	// tick, so two goals a few tiles apart made the hero alternate between them for thousands of ticks
	// without moving ("chase" and "object", "chase" and "pickup"). While a step is running and the
	// order is younger than OrderHoldTicks, the bot simply lets it play.
	// One decision per OrderHoldTicks, whatever the previous order was: every ping-pong in the logs
	// (chest vs door, chase vs pickup, sector vs wander) is the same thing - two branches trading the
	// tick and each replacement cancelling the order of the previous one. Holding the decision for a
	// few ticks after ANY order lets the hero actually move, and the cost is a reaction delay of a
	// fraction of a second. A monster at arm's length still breaks the hold: that has to be answered
	// immediately.
	// Counted in Tick() calls, not in game ticks: the game tick only advances AFTER this check, so
	// holding on "ticks - lastOrderIssuedTick" deadlocked the bot - the hold never expired because the
	// counter it was waiting on could not move. That was the "bot stands still" with the heartbeat
	// counting up and tick stuck at the same number.
	if (MyPlayer != nullptr && heartbeat - lastOrderIssuedHeartbeat < OrderHoldTicks && ApproachableMonster(*MyPlayer, 1) < 0)
		return;
	// A death has to be handled BEFORE the pause guard: the engine opens its own death menu on the
	// same frame (MyPlayerIsDead, gamemenu_on), the guard below then returns for ever and the bot
	// simply stayed dead - "the bot just died and nothing happened". HandleDeath() closes that menu
	// itself (gamemenu_load_game() calls gamemenu_off()) and reloads the last save.
	// Zero hit points count as death too: the engine clears MyPlayerIsDead and PM_DEATH when it
	// shows its own death menu, and then nothing of ours ran any more while the menu sat on screen.
	if (MyPlayer != nullptr && (MyPlayerIsDead || MyPlayer->_pmode == PM_DEATH || MyPlayer->_pHitPoints <= 0)) {
		if (HandleDeath(MyPlayer))
			return;
	}
	// A paused game runs no world ticks: the hero cannot move, no monster moves and no action
	// is consumed. The bot used to keep thinking through the pause anyway, so the movement
	// watchdogs counted the pause as "no progress" and covered the map with blocked tiles - a
	// walkable spot the hero stood on while the player was reading the screen came back as a
	// wall, and the route after the pause went the other way. Nothing happens until resume.
	// Paused: the ESC game menu sets PauseMode in single player, but a menu opened on top of
	// the game (and the multiplayer pause path) leaves the world frozen with PauseMode 0, so
	// the menu is checked as well. Nothing ticks while the player is reading the screen.
	if (PauseMode != 0 || (!gbIsMultiplayer && gmenu_is_active())) {
		noteEarlyExit("paused");
		return;
	}
	Player *player = MyPlayer;
	if (player == nullptr)
		return;
	// ESC -> Options -> Gameplay -> "Auto-play (bot)" hands the hero to the player: while it is
	// off the bot issues no orders at all. On the first tick after the switch it also clears
	// what it had already issued, so a half-issued walk does not carry the hero along.
	static bool manualControl = false;
	if (!*GetOptions().Gameplay.botAuto) {
		if (!manualControl) {
			manualControl = true;
			player->Stop();
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			player->destAction = ACTION_NONE;
			Trace("bot: auto-play switched off, manual control");
		}
		SetStatusText("bot: manual control (auto-play off)");
		noteEarlyExit("manual control");
		return;
	}
	if (manualControl) {
		manualControl = false;
		Trace("bot: auto-play switched on, taking the hero back");
	}
	// A town portal has just been ordered: let the cast play out. Combat and sweep orders used to
	// overwrite ACTION_SPELL on the next tick, so the scroll was never spent, no portal appeared and
	// the hero walked to the stairs instead - the pack still counted the scroll afterwards.
	// A town portal has just been ordered: let the cast play out. The engine turns ACTION_SPELL
	// into PM_SPELL on the first frame, so the pending action alone is not enough - a walk order
	// issued while the animation runs cancels it, the scroll is never spent and no portal appears
	// (the pack kept counting the scroll, and the hero walked to the stairs instead).
	// The queued-spell field is not a reliable "cast in progress" flag (it keeps the last spell), so
	// the guard is the pending action, the cast animation, or a short window set when the order was
	// given - never the spell id alone, which froze the bot for good after one cast.
	if (wantTown && (player->destAction == ACTION_SPELL || player->_pmode == PM_SPELL)) {
		noteEarlyExit("portal cast");
		return;
	}
	// The panel info field shows what the previous tick decided, then the slate is wiped for
	// the new decision (the player asked to see the bot's current action on screen).
	UpdateStatusText();
	// Remember what the previous tick ordered before the slate is wiped: a door order comes from four
	// different places (the explorer, the chase, the adjacent-door fight rule, the watchdog), and the
	// sweep must yield to all of them, not only to the explorer's own errand.
	if (std::strcmp(orderKind, "door") == 0)
		lastDoorOrderTick = ticks;
	// Traced before the wipe: after it every heartbeat read "order=idle at (-1,-1)" even while the
	// hero was walking somewhere, and that line is what made the bot look planless in the log.
	TraceHeartbeat(*player);
	// The tick line belongs here, above the wipe and above every branch that returns early.
	// It used to sit far below, past the stairs errand, the shops, the unstick window and the
	// errand hold, so a run that spent its life in those branches printed three tick lines in
	// two thousand ticks - and the three it printed were the ones that read "order=idle".
	// The guard: a branch that returns before ticks++ would reprint the same tick every pass.
	static int lastStateTick = -1;
	if (ticks % 100 == 0 && ticks != lastStateTick) {
		lastStateTick = ticks;
		TraceState(*player, attackedMonster);
	}
	orderKind = "idle";
	orderAt = { -1, -1 };
	// Periodic perception and plan dumps. They are the "what does it see / what does it
	// think" lines that make a stuck run diagnosable afterwards.
	if (ticks % 100 == 0)
		TracePerception(*player);
	if (ticks % 300 == 0)
		TraceWork(*player);
	if (RunTestHooks(player))
		return;
	if (HandleDeath(player))
		return;

	// A level change parks the hero in PM_NEWLVL with _pLevel already aimed at the new
	// floor. If the engine never services the request the hero stays "not on the active
	// level" for good: tick stops, every counter freezes and the screen keeps showing an
	// empty black room. Watchdog it on the heartbeat, which keeps counting regardless.
	if (CheckPendingLevelChange(player))
		return;

	stallNewLvlHeartbeat = 0;

	ticks++;
	// Snapshot the engine's active-monster list once per tick: stale entries (saved corpses,
	// removed monsters) must not be targeted, counted as alive or chased.
	activeMonsterFlag.fill(false);
	for (size_t activeIndex = 0; activeIndex < ActiveMonsterCount; activeIndex++)
		activeMonsterFlag[ActiveMonsters[activeIndex]] = true;
	if (ticks % 600 == 0)
		DumpAutomap(*player);
	// Keep the Butcher's and Leoric's tiles out of the route until the hero is level 10.
	if (ticks % 100 == 0 && player->getCharacterLevel() < 10) {
		for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
			if (!activeMonsterFlag[i] || IsMonsterDead(Monsters[i]) || !IsForbiddenUnique(Monsters[i]))
				continue;
			MarkBlocked(Monsters[i].position.tile);
		}
	}
	UpdateSwingVerdict();
	UpdateShotVerdict();
	OnFirstTick(player);

	const Point self = player->position.tile;
	UpdateMovementWatchdogs(player, self);
	UpdateStuckWatchdogs(player, self);
	HandleLevelChange(player, self);
	UpdateHeroUpkeep(player, self);
	BreakStuckAnimations(player, self);
	NormalModeUpkeep(player);
	if (gbArenaMode && leveltype != DTYPE_TOWN) {
		// Arena: the stairs down open when the hall is empty, but the walk to them waits for the
		// loot sweep and for the town trip that loot has earned: cast a scroll of town portal,
		// sell and restock, step back through it, and only then go down.
		// In town this block must stay out of the way: ArenaPortalTarget is a hall tile, and
		// ordering a walk to it from Tristram re-routed every shop errand to a spot that does
		// not exist there - the hero shuttled between the pad and Adria until the clock ran out.
		const Point arenaPortal = ArenaPortalTarget();
		// The walk to the staircase waits for the loot sweep, but a pile the pack cannot take
		// is not loot: nothing more can be picked up, and the loot trip home is a trap - it
		// puts the hero back into a hall rebuilt from the level file while the same piles still
		// lie on the floor. In the reporting run the pack sat at fourteen pieces and five
		// scattered cells, LootLeft() said "still loot" for every pile under six cells, and the
		// hero wandered sector after sector with the portal open behind her. LootLeft() now
		// answers with the pack in hand, so this is the normal exit; the crowded-pack and
		// stuck-loot clauses stay as valves for what the grid cannot see.
		const bool lootLeftNow = LootLeft(*player);
		const bool lootDone = !lootLeftNow || FreeInventoryCells(*player) <= 2 || (lootStuckSince >= 0 && ticks - lootStuckSince > LootGiveUpTicks);
		if (arenaPortal.x >= 0 && !wantTown && lootDone && !IsBusy(*player) && player->position.tile != arenaPortal && PathTo(*player, arenaPortal, false)) {
			lastOrderWhy = "arena portal";
			// Once per portal, not once per tick: the walk re-orders PathTo every frame and the
			// trace filled with the same line an entire hall long.
			static Point reportedPortal { -1, -1 };
			static int reportedPortalTick = -100000;
			if (arenaPortal != reportedPortal || ticks - reportedPortalTick > 300) {
				reportedPortal = arenaPortal;
				reportedPortalTick = ticks;
				TraceFmt("bot: arena portal is open at (%d,%d), walking in (cells %d, takeable loot left %d)",
				    arenaPortal.x, arenaPortal.y, FreeInventoryCells(*player), lootLeftNow ? 1 : 0);
			}
			return;
		}
		// A reason must not outlive the plan it explains: with no portal on the floor the branch
		// above is dead, yet the panel kept reading "why=arena portal" while the hero wandered
		// somewhere else entirely - the exact kind of stale text this diagnostics field exists
		// to prevent. A closed portal is not a plan, so the reason goes back to the plain one.
		if (std::strcmp(lastOrderWhy, "arena portal") == 0 && arenaPortal.x < 0)
			lastOrderWhy = "clearing the hall";
	}
	// Get off the stair tile immediately: standing on it re-arms the level trigger,
	// so the engine ping-pongs the player between two floors.
	if (stairsGuard > 0) {
		// The tile the hero arrived on: stepping back onto it trips the stair again,
		// and the arena bounces the hero between halls instead of fighting the next one.
		static Point guardOrigin { -1, -1 };
		if (stairsGuard == 90) {
			guardOrigin = self;
			TraceFmt("bot: stairs guard begins at (%d,%d), tick %d", self.x, self.y, ticks);
		}
		stairsGuard--;
		// The guard exists to walk the hero off the stair tile, not to stand under the
		// welcome party: whatever already spawned around the landing is shot first, or
		// the first seconds on a new floor are free hits.
		int guardDistance = 1;
		int guardTarget = ChooseTarget(player, self, false, false, guardDistance);
		if (guardTarget < 0 || guardDistance > DefenseRadius) {
			int guardShot = 0;
			const int shot = ShootableMonster(*player, self, RangedMaxRange, guardShot);
			if (shot >= 0) {
				guardTarget = shot;
				guardDistance = guardShot;
			}
		}
		if (guardTarget >= 0 && AttackOrApproach(player, self, guardTarget, guardDistance)) {
			TraceFmt("bot: stairs guard attacks monster %d from %d tiles (tick %d, %d guard ticks left)", guardTarget, guardDistance, ticks, stairsGuard);
			return;
		}
		if (!IsBusy(*player) && !StepAway(*player, guardOrigin))
			WanderStep(*player);
		if (stairsGuard == 0)
			guardOrigin = { -1, -1 };
		return;
	}

	// A looping bot has to leave the spot before it can think straight: every errand would
	// just walk it back to the same two tiles. Follow the wall out of the trap.
	if (ticks < circlingUntilTick) {
		// The wall-follow exists to break a loop, not to bare the back to the pack. This branch
		// returns before any combat, so a monster that walks up during the window used to get
		// every one of those ticks for free - the hero scrapes along a wall while the pack eats
		// him. Fight first, then keep unsticking: a shot from where she stands costs no step,
		// and a body already in reach is the most urgent errand on the floor.
		int circleDistance = 1;
		int circleTarget = ChooseTarget(player, self, false, false, circleDistance);
		if (circleTarget < 0 || circleDistance > DefenseRadius) {
			int circleShot = 0;
			const int shot = ShootableMonster(*player, self, RangedMaxRange, circleShot);
			if (shot >= 0) {
				circleTarget = shot;
				circleDistance = circleShot;
			}
		}
		if (circleTarget >= 0 && AttackOrApproach(player, self, circleTarget, circleDistance)) {
			NoteOrder("shoot", Monsters[circleTarget].position.tile);
			return;
		}
		if (!IsBusy(*player) && !WallFollowStep(*player) && !StepAway(*player, circlingPosition))
			WanderStep(*player);
		// The steps above move the hero sideways, not towards any target the panel could print,
		// so the order names the tile the crawl is escaping: "unstick at (61,64)" says where the
		// trap was, while a bare "unstick" left the panel showing at=(-1,-1).
		NoteOrder("unstick", circlingPosition.x >= 0 ? circlingPosition : self);
		return;
	}

	// A high-level hero does not sweep the shallow floors any more: from level 15 the bot rushes
	// down (doing only what lies on the way) until it reaches RushStopLevel, where the normal
	// sweeping resumes. Work that happens to lie on the way is still done - the walk pauses for
	// a pile, a chest or a barrel within a few tiles - but nothing is chased across the level.
	// Not inside a set level: the engine reuses currlevel there (the Chamber of Bone reports the
	// number 2), so the rush logic read the chamber as "floor 2", demanded a way down and spent
	// the tick on "no way down stairs on level 2" instead of clearing the chamber.
	// Rush is retired by the player's decision: the clear pass kills every monster on the
	// floor, deep or shallow. The flag stays so the rush-only branches below keep compiling,
	// but nothing turns it on again.
	const bool rush = false;
	if (rush && !wantDescend && !IsBusy(*player)) {
		wantDescend = true;
		stairOrderTick = ticks;
		stairIssuedTick = ticks;
		stairBestDist = 1 << 20;
		stairGoal = Point { -1, -1 };
		TraceFmt("bot: hero is level %d on floor %d, rushing down to floor %d", player->getCharacterLevel(), currlevel, RushStopLevel);
	}
	// A rush is a hunting pass too: it may run down the stairs, it does not stop for loot.
	const bool lootPhaseNow = floorPhase == FloorPhase::Loot || floorPhase == FloorPhase::Quests;
	// "Back from town, straight to the stairs" is a head start, never a permanent state. It used
	// to hold until the next level change; on a floor that came back unfinished the loot gate
	// refused the stairs and this shortcut refused the sweep, so the hero stood rooted among 54
	// items while the watchdog kept "breaking it free". It now expires on its own.
	if (skipSweepAfterTown && ticks > skipSweepUntil) {
		skipSweepAfterTown = false;
		Trace("bot: the walk back from town is over, resuming the floor");
	}
	bool rushLocalWork = false;
	if (rush && lootPhaseNow && !IsBusy(*player)) {
		Point lootAt {};
		Point objectAt {};
		Point standOn {};
		rushLocalWork = (ApproachableMonster(*player, LootInterruptRadius()) < 0 && ticks >= pickupNoRoomUntil && FindBestLoot(*player, lootAt, RushLocalRadius))
		    || FindLootableObject(*player, RushLocalRadius, objectAt, standOn) || FindBarrelToSmash(*player, RushLocalRadius, lootAt);
	}
	// A pending walk to the stairs is serviced before any clearing logic: otherwise the
	// order would sit unnoticed while the bot keeps fighting or saving. One line a second
	// while the trip is pending: it used to print every tick, which alone filled the panel.
	if (wantTown && ticks % 60 == 0)
		TraceFmt("bot: pipeline at the stair errand tick=%d (destAction=%d pmode=%d busy=%d hp=%d)", ticks,
		    static_cast<int>(player->destAction), static_cast<int>(player->_pmode), IsBusy(*player) ? 1 : 0, player->_pHitPoints >> 6);
	if (!rushLocalWork && StairErrand(*player)) {
		NoteOrder("stairs");
		return;
	}

	// Endless clearing: once nothing on the level is still alive the bot takes the stairs
	// down; the timers are only a fallback for levels it cannot finish (stragglers behind
	// walls, unreachable pockets).
	int liveMonsters = 0;
	for (const Monster &monster : Monsters) {
		if (!IsMonsterDead(monster))
			liveMonsters++;
	}
	// Field healing: a belt potion is worth more than a two-level walk back to town.
	// Without this the hero ran to Pepin from the second floor every time she dropped
	// under half health, climbed back down, and was hurt again a minute later.
	if (NormalMode() && CountBeltPotions(*player) > 0 && player->_pHitPoints * 100 < player->_pMaxHP * BotHealPercent()
	    && ticks - lastPotionTick > 120) {
		if (DrinkHealPotion(*player)) {
			lastPotionTick = ticks;
			NoteOrder("potion");
			return;
		}
	}
	// A quiet floor is not a finished floor: as long as a frontier or a shut door is
	// left, the bot keeps walking instead of running to town and straight back down.
	// Full-floor scans are expensive: HasWorkLeft() walks every door, container and barrel,
	// LootLeft() runs a BFS over the whole level, and UpdateFloorPhase() repeats both in its
	// Loot pass. Run several times per tick they cost tens of milliseconds - the bot played at
	// a third of the frame rate. A ten-tick snapshot is fresh enough for a decision that only
	// gates the staircase.
	struct WorkSnapshot {
		bool hasWork = false;
		bool lootLeft = false;
		bool usefulObjects = false;
	};
	static WorkSnapshot workSnapshot;
	static Point workSnapshotTile { -1, -1 };
	static int workSnapshotAt = -1;
	const Point workTile = player->position.tile;
	if (workSnapshotAt < 0 || ticks - workSnapshotAt >= 10 || workTile.x != workSnapshotTile.x || workTile.y != workSnapshotTile.y) {
		workSnapshot = WorkSnapshot {};
		workSnapshot.hasWork = HasWorkLeft(*player);
		workSnapshot.lootLeft = LootLeft(*player);
		Point cachedObject {};
		Point cachedStand {};
		Point cachedBarrel {};
		workSnapshot.usefulObjects = FindLootableObject(*player, LootReachAll, cachedObject, cachedStand)
		    || FindBarrelToSmash(*player, LootReachAll, cachedBarrel);
		workSnapshotTile = workTile;
		workSnapshotAt = ticks;
	}
	const bool moreToExplore = workSnapshot.hasWork;
	// Never take the stairs while something is still on the hero's heels: monsters used to
	// chase her all the way down the steps. The level counts as finished only when nothing
	// alive is within reach of the staircase dash.
	const int chasers = NearbyMonsters(*player, 12);
	// A monster that never closes in must not pin the hero to the floor for the whole run:
	// sleepers behind a wall sit inside this radius forever, and the bot used to shuffle one
	// tile on and off the staircase waiting for them to arrive.
	if (chasers > 0) {
		if (descentHeldSince < 0)
			descentHeldSince = ticks;
	} else {
		descentHeldSince = -1;
	}
	const bool holdExpired = descentHeldSince >= 0 && ticks - descentHeldSince > DescentHoldLimit;
	if (holdExpired && !holdReported) {
		holdReported = true;
		TraceFmt("bot: %d monsters never made contact for %d ticks, taking the stairs anyway", chasers, DescentHoldLimit);
	}
	if (chasers == 0)
		holdReported = false;
	// A floor is finished only when it is truly swept: nothing left to walk to and nothing
	// left to pick up. A quiet timer or a low health bar used to stand in for coverage, so the
	// hero dove to the next level with two thirds of the map unseen and loot in the rooms.
	// Loot the hero cannot reach - an item in a pocket behind a door the bot wrote off, a pile
	// in a walled-off corner - must not hold the floor for ever: the bot used to stand on a
	// fully explored level, unable to path to the last item, and never take the stairs.
	if (!moreToExplore && workSnapshot.lootLeft) {
		if (lootStuckSince < 0)
			lootStuckSince = ticks;
	} else {
		lootStuckSince = -1;
	}
	const bool lootHopeless = lootStuckSince >= 0 && ticks - lootStuckSince > LootGiveUpTicks;
	if (lootHopeless && !lootHopelessReported) {
		lootHopelessReported = true;
		TraceFmt("bot: loot left for %d ticks without a way to it, calling the floor swept", LootGiveUpTicks);
	}
	const bool sweptNow = !moreToExplore && (!workSnapshot.lootLeft || lootHopeless);
	if (sweptNow && sweptSince < 0)
		sweptSince = ticks;
	else if (!sweptNow)
		sweptSince = -1;
	// One quiet tick must not end the floor: on the first ticks of a new level the reach field
	// is not built yet, every scan reports "nothing left" and the hero walked straight back to
	// the stairs. The verdict has to hold for a moment before it is believed.
	const bool swept = sweptNow && sweptSince >= 0 && ticks - sweptSince >= SweepConfirmTicks;
	// Clearing the monsters is not the same as finishing the floor: the hero used to dive
	// the moment the last one fell, with rooms unseen and loot still lying in them. The
	// stairs wait for the sweep; only a floor that has stopped yielding new tiles may be
	// abandoned, and a monster that keeps its distance may delay the stairs but never
	// abbreviate the floor.
	// The floor timer is a stuck-detector, not a schedule: as long as the hero keeps opening
	// new tiles the sweep is still going somewhere. A floor that has yielded nothing new for
	// ExploreStallTicks is stuck, and waiting for the old LevelLimit on top of that left the
	// bot circling a dead floor for another twenty thousand ticks before taking the stairs.
	const int coveredTiles = VisitedTiles();
	if (coveredTiles > lastCoveredTiles) {
		lastCoveredTiles = coveredTiles;
		lastCoverTick = ticks;
	}
	if (ticks % 10 == 0 || floorPhaseLevel != currlevel)
		UpdateFloorPhase();

	const bool exploreStalled = ticks - lastCoverTick > ExploreStallTicks;
	if (levelTicks > LevelLimit && !swept && !exploreStalled && ticks % 3000 == 0)
		TraceFmt("bot: floor over the clock (%d ticks) but still growing, keeping the sweep at %d tiles", levelTicks, coveredTiles);
	// Known, reachable work (a chest, a bookcase, a barrel) is never abandoned on the stall
	// timer: the timer only covers ground the bot cannot find. Without this the sweep walked
	// across already-known ground towards a chest, saw "no new tiles", and dived past it.
	const bool usefulObjectsLeft = workSnapshot.usefulObjects;
	// Loot on the floor outranks every timer. HasWorkLeft() does not count loose piles, so a
	// floor whose furniture was finished and whose map was walked announced "almost done" and
	// took the stairs with gold and gear lying in plain sight. The pack is asked directly.
	// The one exception is a floor that has long outlived its budget: whatever the pack keeps
	// answering, a hero who cannot finish a floor must still be able to leave it.
	const bool questPending = QuestWorkLeft();
	const bool lootPending = LootWorkLeft(*player) && levelTicks < LootHoldLimit;
	// An order to go down (the panel's button, a stall valve, the end of a quest errand) ends the
	// floor's schedule: the player asked for "the quest, then below", not for the loot timers and
	// the hunters to keep the hero upstairs. The floor's own quests still go first - only the
	// packaging around them (loot piles, a distant hunter, the pass caps) is dropped.
	const bool orderedDown = wantDescend && !questPending;
	// Loose piles hold the floor only inside the loot pass, which has its own cap. After the
	// passes the quest pass owns the schedule, and a pack that still answers "loot" for the rest
	// of the run held floor 4 on the stairs for three thousand ticks.
	const bool lootHolds = lootPending && floorPhase == FloorPhase::Loot && !orderedDown;
	// A hard cap per floor. The sweep can legitimately take a while, but one floor spent
	// 1.5 million ticks (eight hours) on a pack it could not finish - the floor timer only
	// looked at "coverage stopped growing", and a few far barrels kept the fallback off.
	// After this many ticks the way down matters more than the last barrel.
	const bool floorOverdue = levelTicks > LevelLimit;
	if (floorOverdue && ticks % 600 == 0)
		TraceFmt("bot: floor over the hard cap (%d ticks), taking the stairs with %d monsters and %d useful objects left", levelTicks, liveMonsters, usefulObjectsLeft ? 1 : 0);
	// "Almost done": every container, sarcophagus, bookcase, barrel and shut door on the
	// floor is finished and nothing is hunting nearby - only distant monsters and a few
	// unreachable loose items remain. Searching the last dark corner for them is the
	// end-of-floor circling the player sees; after a short grace the way down matters more.
	const bool almostDone = !usefulObjectsLeft && !lootHolds && chasers == 0 && levelTicks > 8000;
	if (almostDone && floorOverdue == false && ticks % 600 == 0)
		TraceFmt("bot: floor practically done (no containers/barrels left, no hunters), taking the stairs after %d ticks", levelTicks);
	// Every monster is worth killing: they drop gold and gear even when the kill gives no
	// experience at all (a high-level hero on a shallow floor).
	const bool tooShallow = false;
	if (tooShallow && ticks % 600 == 0)
		TraceFmt("bot: level %d is far below the hero (level %d), kills are worth nothing here; taking the stairs", currlevel, player->getCharacterLevel());
	// The passes own the schedule now. almostDone and swept are still the valves they always were,
	// but a floor with quest work left does not end on them: that is the whole point of the third
	// pass (before it, a chest twenty tiles away could postpone the sign quest for a whole run).
	// The passes own the floor. The legacy valves (swept sweep, no chasers, almost done) end
	// a floor only after the schedule has run: with them active during Clear/Loot the bot went
	// straight from "clear -> loot (cleared)" to the stairs and never picked anything up, and
	// a floor that was "almost done" skipped the quest pass entirely. The pass caps
	// (ClearPhaseLimit/LootPhaseLimit/QuestPhaseLimit) are what bounds each pass now.
	const bool passPending = floorPhase == FloorPhase::Clear || floorPhase == FloorPhase::Loot;
	const bool legacyDone = (skipSweepAfterTown || chasers == 0 || holdExpired)
	    && (skipSweepAfterTown || swept || (exploreStalled && levelTicks > 12000));
	// An order under the hero's belt outranks the schedule: the floor ends as soon as its quests
	// are done, whatever the passes and the loot piles still want.
	const bool floorDone = floorPhase == FloorPhase::Done
	    || orderedDown
	    || (!passPending && !questPending && !lootHolds && (floorOverdue || almostDone || legacyDone));
	if (lootHolds && ticks % 600 == 0)
		TraceFmt("bot: descent held, loot still on the floor (%s)", floorPhase == FloorPhase::Loot ? "loot pass" : "after the passes");
	if (orderedDown && !floorDone && ticks % 300 == 0)
		Trace("bot: the order to go down outranks the floor schedule");
	if (skipSweepAfterTown && !floorDone && ticks % 600 == 0)
		Trace("bot: back from town, skipping the sweep and heading for the stairs");
	if (swept && !floorDone && ticks % 1800 == 0)
		TraceFmt("bot: floor swept, %d monsters still alive", liveMonsters);
	if (!floorDone && chasers > 0 && ticks % 600 == 0)
		TraceFmt("bot: descent held, %d monsters still hunting nearby", chasers);
	if (ServeTown(player))
		return;

	if (MaybeGoTown(player, swept, floorDone))
		return;
	if (floorDone) {
		// A finished floor is still a dungeon. On the L4 stairs the phase said "done" with
		// twenty-two monsters standing on the hero: FinishFloor only raised the descend flag,
		// StairErrand broke on the melee threat and the tick returned - the hero idled in the
		// pack, took the hits and never swung once. A monster the hero can reach and fight
		// holds the floor open, and the ordinary combat path below takes it.
		const bool runningHome = wantTown && player->_pHitPoints * 2 < player->_pMaxHP && CountBeltPotions(*player) == 0;
		// With the descent already ordered only a monster in reach keeps the hero on the floor:
		// the old DefenseRadius test sent her back across the level after a pack while the
		// order was to go down ("бот не должен гоняться за мобами"). The combat path below
		// still kills whatever stands in the way, and StairErrand holds the stairs guard.
		const int guardRadius = wantDescend ? 1 : DefenseRadius;
		if (runningHome || orderedDown || skipSweepAfterTown || ReachableLiveMonsters() == 0
		    || ApproachableMonster(*player, guardRadius) < 0) {
			if (ReachableLiveMonsters() == 0)
				OnSupervisorCleanFloor();
			FinishFloor(player, almostDone);
			return;
		}
	}

	// A hurt hero with no potions who is already on the way home does not stop to fight a
	// crowd: standing in the middle of a pack at 40% health is how the level-2 run died.
	// The same goes for the walk back down after a town trip, or for a floor over the cap:
	// the stairs are the goal, and fighting the freshly respawned pack on the way is what
	// produced the "swings into air" right after the second dungeon entry.
	const bool hurtEscape = wantTown && player->_pHitPoints * 2 < player->_pMaxHP && CountBeltPotions(*player) == 0;
	const bool stairEscape = wantDescend && (skipSweepAfterTown || levelTicks > LevelLimit);
	const bool escapeRun = hurtEscape || stairEscape;

	if (IsBusy(*player)) {
		if (escapeRun)
			return;                 // the run home is not interrupted by the pack
		// The route is still playing out, but the hero keeps her eyes open: a monster within
		// reach breaks the walk and the combat code below takes over. Mid-swing or mid-menu
		// the tick is left alone, otherwise every blow would be cancelled by its own check.
		if (player->_pmode > PM_WALK_SIDEWAYS)
			return;
		const int threat = ApproachableMonster(*player, ThreatInterruptRadius);
		// A chase is a walk towards a monster on purpose. Cancelling it every tick cancelled
		// the very step that closed the distance: with a monster four tiles away the hero
		// stuttered between two neighbouring tiles for thousands of ticks, never reaching it
		// and never swinging, while the trace counted a fresh chase order every tick. Only
		// walks that are *not* aimed at the threat are worth interrupting.
		if (threat < 0 || threat == attackedMonster)
			return;
		player->Stop();
		std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
	}
	// Forget a chase whose monster is gone, so a recycled monster slot cannot be mistaken
	// for "the walk we are already making" by the interrupt test above.
	if (attackedMonster >= 0 && (IsMonsterDead(Monsters[attackedMonster]) || !activeMonsterFlag[attackedMonster]))
		attackedMonster = -1;

	// Learning epoch boundary: score the strategy just used and switch if another looks better.
	if (!IsBusy(*player) && ticks - epochStartTick >= EpochTicks)
		ScoreEpoch(*player, "timer");
	// No strategy takes the stairs early: a floor is left only once it is swept (floorDone).
	// The arms differ in how boldly they fight and how often they think, not in how soon they
	// abandon a level.

	// Books teach spell levels and are dead weight otherwise: read them in the field too,
	// not only on the town stop. Only when nothing is close enough to interrupt.
	if (!IsBusy(*player) && ThreatWithin(*player, 6) < 0 && ReadBook(*player)) {
		NoteOrder("read");
		return;
	}
	// A stat elixir is one point of attribute in a bottle; the door is open while nothing is
	// swinging. Books teach spell levels, elixirs raise the attributes themselves.
	if (!IsBusy(*player) && ThreatWithin(*player, 6) < 0 && DrinkStatElixir(*player)) {
		NoteOrder("elixir");
		return;
	}
	// The mage's pact: healing flasks are not stocked, so the shield must be up. Cast it
	// before anything else in the dungeon; the engine keeps it until the mana runs dry.
	// A retry gap of thirty ticks keeps a cancelled cast from eating every frame in melee.
	static int lastShieldTick = -100000;
	const int shieldLevel = player->GetSpellLevel(SpellID::ManaShield);
	if (NormalMode() && currlevel > 0 && shieldLevel > 0 && !UsesHealthPotions(*player)
	    && !player->pManaShield
	    && !IsBusy(*player) && ticks - lastShieldTick > 30) {
		const int shieldCost = GetManaAmount(*player, SpellID::ManaShield);
		if (shieldCost > 0 && player->_pMana >= shieldCost) {
			std::fill_n(player->walkpath, MaxPathLength, WALK_NONE);
			player->queuedSpell.spellId = SpellID::ManaShield;
			player->queuedSpell.spellType = SpellType::Spell;
			player->queuedSpell.spellFrom = 0;
			player->queuedSpell.spellLevel = shieldLevel;
			player->destAction = ACTION_SPELL;
			player->destParam1 = player->position.tile.x;
			player->destParam2 = player->position.tile.y;
			player->destParam3 = shieldLevel;
			lastShieldTick = ticks;
			TraceFmt("bot: mana shield up (mana %d, cost %d)", player->_pMana >> 6, shieldCost >> 6);
			NoteOrder("mana-shield");
			return;
		}
	}
	// The mage never trades blows, so a pool that cannot pay for one known shot and no blue
	// flask in the pack is the end of the fight - with or without a monster in sight. The
	// retreat used to hang off the attack branch (combat.cpp, "out of mana"), which needs a
	// target: the trace showed him standing on floor 13 with mana 0, belt 0, order=idle,
	// neither shooting nor leaving while the monsters took him apart.
	if (NormalMode() && currlevel > 0 && !wantTown && MageOutOfMana(*player)) {
		if (CountManaPotions(*player) > 0) {
			// A flask is a shot: drinking it, like dragging it up from the pack first, needs
			// no target at all.
			if (DrinkManaPotion(*player)) {
				NoteOrder("mana-flask");
				return;
			}
		} else if (!gbArenaMode || CountPortalScrolls(*player) > 0 || TownPortalOnThisFloor().x >= 0
		    || MageCanCastTownPortal(*player)) {
			TraceFmt("bot: the mage is dry (mana %d/%d) with no blue flask - heading home", player->_pMana >> 6, player->_pMaxMana >> 6);
			GoTown(*player, "out of mana");
			NoteOrder("portal");
			return;
		}
	}
	// A healing scroll is a potion in paper form: use one when the belt has run out.
	if (player->_pHitPoints * 3 < player->_pMaxHP && CountBeltPotions(*player) == 0
	    && ticks - lastPotionTick > 120 && CastScrollAt(*player, SpellID::Healing, player->position.tile)) {
		lastPotionTick = ticks;
		NoteOrder("heal-scroll");
		return;
	}

	// Sip a healing potion before the next swing, not after: the combat branch below returns
	// early, so the housekeeping sip further down never ran while a monster was in range and
	// the hero fought all the way to zero at three percent health.
	if (NormalMode() && player->_pHitPoints * 3 < player->_pMaxHP) {
		if (DrinkHealPotion(*player))
			return;
	}
	// Nothing left in the belt and the hero is nearly dead: there is one real way out and it
	// costs a scroll of town portal. A cast begun in melee is cancelled by the next blow, so she
	// steps out of reach first, then reads the scroll and walks into her own portal (the stair
	// errand treats that portal as the way home). Without a scroll there is no escape left and
	// the hero fights to the end: running in circles bought nothing and only delayed the death.
	static int panicSince = -1;
	static int lastPanicCast = -100000;
	if (NormalMode() && currlevel > 0 && player->_pHitPoints * 4 < player->_pMaxHP
	    && CountBeltPotions(*player) == 0 && CountPortalScrolls(*player) > 0) {
		if (panicSince < 0)
			panicSince = ticks;
		// Forty ticks is the whole grace the retreat gets: a scroll in the pack is worth nothing
		// once the hero is dead, so the cast goes off even if the pack is still at her back.
		if (panicSince >= 0 && ApproachableMonster(*player, 3) >= 0 && ticks - panicSince < 40 && FleeStep(*player)) {
			NoteOrder("flee");
			return;
		}
		if (!wantTown) {
			TraceFmt("bot: hp %d/%d with no potions left - reading the scroll of town portal", player->_pHitPoints, player->_pMaxHP);
			GoTown(*player, "no potions left");
			lastPanicCast = ticks;
			NoteOrder("portal");
			return;
		}
		// The cast was interrupted before the portal appeared: read another scroll, but only once
		// the animation window is over - and only while the pack has nothing to hit her over.
		if (currlevel >= 2 && ticks - lastPanicCast > 120 && TownPortalOnThisFloor().x < 0
		    && player->destAction != ACTION_SPELL && player->_pmode != PM_SPELL) {
			if (OpenTownPortal(*player)) {
				lastPanicCast = ticks;
				Trace("bot: opening a panic town portal");
				NoteOrder("portal");
				return;
			}
		}
	} else if (!wantTown) {
		panicSince = -1;
	}

	// A door the bot already ordered open is left to the engine. CheckNewPath() runs the
	// action as soon as the hero is in PM_STAND, and a combat step ordered in between simply
	// replaced it - the door never opened while the bot counted three failed attempts and
	// then wrote the door off ("this door will not open, taking another route"). Give the
	// action a moment to play out; the fight takes over again if it does not.
	static int operatePendingTarget = -1;
	static int operatePendingSince = 0;
	if (player->destAction == ACTION_OPERATE && player->destParam1 >= 0 && player->destParam1 < MAXOBJECTS
	    && Objects[player->destParam1].isDoor() && Objects[player->destParam1]._oVar4 == DoorClosed) {
		if (operatePendingTarget != player->destParam1) {
			operatePendingTarget = player->destParam1;
			operatePendingSince = ticks;
		}
		if (ticks - operatePendingSince < 60) {
			NoteOrder("door", Objects[player->destParam1].position);
			return;
		}
	} else {
		operatePendingTarget = -1;
	}

	// A closed door right next to the hero, with a fight going on: open it. A monster behind
	// that door is the only reason the chase is here, and the route search kept ending on the
	// door tile while the hero paced in front of it (the trace read chase, chase-same, chase,
	// chase-same at the same two tiles).
	if (player->getCharacterLevel() >= 10 && !IsBusy(*player) && player->destAction != ACTION_OPERATE && ThreatWithin(*player, 8) >= 0) {
		for (const Direction dir : AllDirections) {
			const Point next = self + dir;
			int doorIndex = -1;
			if (!GetDoorIndex(next, doorIndex) || doorIndex < 0)
				continue;
			if (OperateDoor(*player, next, doorIndex)) {
				NoteOrder("door", next);
				return;
			}
			break;
		}
	}

	int targetDistance = 1;
	int target = ChooseTarget(player, self, escapeRun, swept, targetDistance);
	// The gate protects the pass's own work (loot piles in the way, a quest walk in
	// progress). Once that work is exhausted - no loot left, no quest left or the quest
	// pass stalled - a far monster is nobody's interruption: the fight owns the tick and
	// the last bodies die in the pass that emptied the floor, not on the next visit.
	const bool phaseWorkLeft = floorPhase == FloorPhase::Loot ? LootWorkLeft(*player)
	    : floorPhase == FloorPhase::Quests ? (QuestWorkLeft() && !QuestPhaseStalled())
	    : false;
	if (floorPhase != FloorPhase::Clear && phaseWorkLeft && target >= 0 && targetDistance > DefenseRadius) {
		// The hero is looting or running an errand: a far monster is the next pass's job, and
		// chasing it now is exactly the back-and-forth the passes exist to stop. ChooseTarget has
		// already armed the chase, so clearing target alone would leave chasePending in charge.
		target = -1;
		chaseTarget = -1;
		targetDistance = 1;
	}
	// The sticky target must obey the ignore list: a monster that was written off (it swings
	// back through a railing, it never makes contact) used to stay the chosen target, so the
	// hero ordered the same hopeless attack for thousands of ticks and never moved on.
	// A monster in melee range is the exception: the ignore list is a walking decision, and
	// dropping an adjacent target sent the hero off to loot chests while the thing next to it
	// kept swinging ("does not kill the monster right beside it").
	if (target >= 0 && (IsMonsterIgnored(target) || IsMonsterUnhittable(target))
	    && Monsters[target].position.tile.WalkingDistance(self) > 1)
		target = -1;
	if (StepOffOwnTile(player, self))
		return;
	// Badly hurt: back off instead of trading blows - but only while the threat is not
	// already in melee. Running from an adjacent monster just takes hits without answering
	// them; the old rule turned "low health and surrounded" into standing still and dying.
	if (player->_pHitPoints * 3 < player->_pMaxHP && target >= 0 && targetDistance > 1) {
		if (StepAway(*player, Monsters[target].position.tile))
			return;
	}

	// Quest talk first: Snotspill is an ordinary monster to ChooseTarget(), so the combat order
	// (ACTION_ATTACK, aimed at a tile) beat the errand's ACTION_ATTACKMON to the engine on every
	// other tick and the hero simply attacked him - the sign quest never advanced and the stairs
	// down behind the sealed wall stayed unreachable. The errand only acts while the quest needs
	// the talk, otherwise this is a no-op.
	// The quest waits while the floor still has something to do. The player asked for that after the
	// Chamber of Bone entrance turned out to be unreachable from where the hero stood: the errand was
	// re-issued every other tick ("act quest at (72,39)" / "act pickup"), and the loot and the monsters
	// of the floor were left alone while the route to the entrance kept failing.
	// The errands are the third pass. "Busy" is no longer a local probe of loot and monsters: a
	// pile twenty tiles away used to look like company and the errand fired anyway, which is how
	// the quests kept interrupting the clear. The pass itself says whether the floor is done with
	// its own work, and the Chamber of Bone gate below reads the same flag.
	// A pedestal quest book is one step away once the hero stands beside it, and reading it is what
	// starts the floor's quest: the errands below are the third pass and stayed shut while loot was
	// left on the floor, so the hero walked up to an unread book and left it alone. Beside the book
	// the order goes out in any pass; the walk to it waits for the clear pass to end.
	if ((target < 0 || targetDistance > 1) && QuestBookErrand(*player, floorPhase != FloorPhase::Clear))
		return;

	const bool floorBusy = floorPhase != FloorPhase::Quests;
	// The way down can be shut by a quest instead of by monsters: the tavern sign sits inside the
	// set piece that only opens when its errand is done, so the clear pass could never finish that
	// floor by descending. While the stairs are sealed the errand runs early. Two graph walks on
	// every tick is not affordable, so the answer is cached for a second.
	static auto wayDownSealed = [](const Player &player) {
		static int checkedTick = -1000;
		static bool sealed = false;
		if (ticks - checkedTick < 60)
			return sealed;
		checkedTick = ticks;
		static const int downMessages[] = { WM_DIABNEXTLVL };
		Point down {};
		sealed = !FindStair(player, downMessages, 1, down) || !WalkReachable(player, down);
		return sealed;
	};
	if ((!floorBusy || wayDownSealed(*player)) && QuestFloorErrand(*player, self)) {
		lastQuestOrderTick = ticks;
		return;
	}

	// One mission at a time. The fight and the pickup branches used to take turns every single
	// tick - "act chase at (23,61)" / "act pickup at (29,54)" for hundreds of ticks - and each
	// new order cleared the step the previous one had started, so the hero stood still between
	// two goals two tiles apart. Whichever branch acts first now owns the next MissionTicks.
	static int mission = 0;                 // 0 none, 1 fight, 2 loot
	static int missionUntil = 0;
	if (ticks >= missionUntil)
		mission = 0;
	if (mission == 1 && target < 0 && chaseTarget < 0)
		mission = 0;
	if (mission == 2 && pickupTarget < 0)
		mission = 0;
	if (mission != 2 && AttackOrApproach(player, self, target, targetDistance)) {
		if (mission == 0) {
			mission = 1;
			missionUntil = ticks + MissionTicks;
		}
		return;
	}
	if (mission == 1) {
		// The fight could not act this tick (the target died, moved out of reach, or the errand
		// asked for something else): drop the lock instead of holding the tick with nothing to do.
		mission = 0;
	}

	// A one-shot order from the floor HUD outranks the floor plan for one floor: go straight down
	// (or home), fight only what stands in the way, and hand the hero back to the plan on arrival.
	if (manualOrder != ManualOrder::None) {
		// A trip home for Ogden's sign is part of a descend order, not a break from it: the
		// level change would otherwise cancel the order on entering town and the hero would go
		// back to sweeping the floor instead of descending once the sign is delivered.
		const bool signTripInTown = currlevel == 0 && manualOrder == ManualOrder::NextLevel
		    && Quests[Q_LTBANNER].IsAvailable() && Quests[Q_LTBANNER]._qactive != QUEST_DONE;
		if (manualOrderLevel >= 0 && currlevel != manualOrderLevel && !signTripInTown) {
			manualOrder = ManualOrder::None;
			manualOrderLevel = -1;
			TraceFmt("bot: order carried out, back to the floor plan");
		} else if (manualOrder == ManualOrder::NextLevel) {
			if (setlevel != 0) {
				// A side area has no down stairs: the way to the next floor runs back out to the
				// floor it was entered from. The order stays on until that floor changes.
				wantDescend = false;
				static const int returnMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
				Point back {};
				if (FindStair(*player, returnMessages, 2, back)) {
					if (self.WalkingDistance(back) <= 1) {
						const Direction dir = GetDirection(self, back);
						if (dir != Direction::NoDirection) {
							BeginStep(*player, dir);
							NoteOrder("order", back);
							return;
						}
					}
					if (PathTo(*player, back, false)) {
						NoteOrder("order", back);
						return;
					}
				}
			} else if (currlevel == 0) {
				// In town for the sign: only the town plan can deliver it. The order keeps
				// waiting and resumes once the hero is back on the floor it was given on.
			} else {
				// The way down can be sealed behind the sign quest: on level 4 the stairs sit in
				// a chamber whose wall opens only after Snotspill is spoken to, and the sign has
				// to reach Ogden before the floor can be left behind. While the stairs cannot be
				// walked to, that errand goes first; the order stays and the descent resumes.
				static const int downMessages[] = { WM_DIABNEXTLVL };
				Point stairsDown {};
				const bool stairsFound = FindStair(*player, downMessages, 1, stairsDown);
				const bool stairsBlocked = !stairsFound || !WalkReachable(*player, stairsDown);
				if (stairsBlocked && stairsFound) {
					// A refused route says nothing about the reason, and the reason decides the
					// answer: a wall has to be opened, a crowd has to be fought. The picture of
					// the tiles around the stairs is traced every five seconds of the stall.
					static int lastProbe = 0;
					static bool probed = false;
					if (!probed || ticks < lastProbe || ticks - lastProbe >= 300) {
						probed = true;
						lastProbe = ticks;
						TraceStairsProbe(stairsDown);
					}
				}
				// The sign has to be in the pack before the order counts as done, and the chest
				// holding it stands in that same chamber: the errand runs while the stairs are
				// sealed, and also once they are open but the banner has not been picked up.
				// Without the second half the hero walks out of the opened wall and straight
				// downstairs, and the trip to Ogden - the whole point of the order - never happens.
				const bool signPending = FindQuestItem(*player, IDI_BANNER) < 0;
				if ((stairsBlocked || signPending) && Quests[Q_LTBANNER].IsAvailable()
				    && Quests[Q_LTBANNER]._qactive != QUEST_DONE) {
					// The order says to hit only what hits first or blocks the way: something at
					// arm's length goes down before the walk to Snotspill, or the talk never runs.
					const int inTheWay = ThreatWithin(*player, 1);
					if (inTheWay >= 0 && AttackOrApproach(player, self, inTheWay, 1)) {
						if (ticks % 120 == 0)
							TraceFmt("bot: monster %d is in the way of the sign errand, clearing it", inTheWay);
						return;
					}
					if (QuestFloorErrand(*player, self, true, true)) {
						if (ticks % 120 == 0)
							TraceFmt("bot: the sign errand comes before the stairs");
						return;
					}
				}
				if (wantTown) {
					wantTown = false;
					TraceFmt("bot: the order down cancels the walk home");
				}
				if (!wantDescend) {
					TraceFmt("bot: order from the hud: down to the next floor");
					Descend(*player);
				}
				if (StairErrand(*player))
					return;
			}
		} else if (!wantTown) {
			TraceFmt("bot: order from the hud: back to town");
			GoTown(*player, "order from the hud");
			return;
		}
	}

	// A set level (Chamber of Bone and the other side areas) is left by its own way back: the
	// engine keeps the floor it was entered from, and there are no down stairs inside.
	static int setLevelSince = -1;
	if (setlevel) {
		// Inside a set level the chamber counts as visited, whatever route got the hero here.
		if (setlvlnum == SL_BONECHAMB)
			MarkChamberVisited();
		// There is no way down inside a side area: a stale descend order from the floor that was
		// entered from (or from the rush logic) must not make the bot run into the walls.
		wantDescend = false;
		// Only the Chamber of Bone itself counts as the chamber visit (above): standing in any
		// other side area must not seal it for the rest of the run.
		// Read the chamber first (the books are the quest), then walk out; a long stay is a
		// fallback so a chamber with nothing to do cannot pin the hero there.
		if (setLevelSince < 0)
			setLevelSince = ticks;
		const bool chamberDone = !Quests[Q_SCHAMB].IsAvailable()
		    || Quests[Q_SCHAMB]._qactive == QUEST_DONE || Quests[Q_SCHAMB]._qactive == QUEST_NOTAVAIL;
		// Leave only when the chamber is really done: its quest is closed AND every monster on the
		// level is dead. ThreatWithin() was the wrong test - it ignores monsters that are not
		// hunting beyond four tiles, so the room looked "quiet" with half of it still alive and
		// the hero walked out after three kills. LiveMonsterCount() counts the whole level, which
		// inside a set level is exactly this chamber.
		const int liveMonsters = LiveLevelMonsterCount();
		const bool cleared = liveMonsters == 0;
		// Nothing left to collect either: every wanted item on the floor picked up, every chest,
		// sarcophagus, book and lever used. The player asked for the chamber to be emptied, not just
		// fought through.
		Point lootLeft {};
		Point objectLeft {};
		Point objectStand {};
		const bool lootOnFloor = FindBestLoot(*player, lootLeft, LootReachAll);
		const bool objectsOnFloor = FindLootableObject(*player, LootReachAll, objectLeft, objectStand);
		const bool cleaned = cleared && !lootOnFloor && !objectsOnFloor;
		// A chamber the hero is pacing is a chamber whose books and levers fell out of the queue.
		// Say what is on the floor every ten seconds while the visit lasts, not only when it is
		// declared clean: the empty-handed walk along the wall used to leave no trace at all.
		if (!cleaned && ticks % 600 == 0)
			TraceLootAudit(*player);
		// The Vile Betrayer has no stairs back before Lazarus falls (InitNoTriggers) and no
		// monsters worth waiting on until he does: his script (books, audience, kill) is
		// owned here. A long stay with the script unanswered portals home instead of
		// pinning the hero in a hall with no exit - entering again resumes from _qvar1.
		if (setlvlnum == SL_VILEBETRAYER && Quests[Q_BETRAYER]._qactive != QUEST_DONE) {
			if (LazarusErrand(*player))
				return;
			if (ticks - setLevelSince > 3600) {
				const Point ownPortal = TownPortalOnThisFloor();
				if (ownPortal.x >= 0) {
					if (PathTo(*player, ownPortal, false)) {
						NoteOrder("quest", ownPortal);
						return;
					}
				} else if (OpenTownPortal(*player)) {
					Trace("bot: the way to Lazarus is shut, opening a way home");
					return;
				}
				GoTown(*player, "the way to Lazarus is shut, heading home");
				return;
			}
		}
		// The passes do not run inside a side area (UpdateFloorPhase leaves set levels alone), and
		// nothing else in the tick takes the loot queue here: the chamber's tome and its two skull
		// levers are ordinary wall objects, the audit listed them every ten seconds, and the hero
		// still paced the room until the stuck timer walked her out with the levers untouched.
		// The set level takes the queue itself. A lever that was really pulled clears its own
		// selection region, so this cannot pull the same one twice and undo the wall.
		if (!cleaned) {
			const int work = LootStep(*player);
			if (work != 0) {
				NoteOrder(work == 1 ? "pickup" : (work == 2 ? "object" : "barrel"));
				return;
			}
		}
		// Loot that is carried but not sold keeps the visit open: a full pack goes home first (GoTown
		// clears chamberVisited, so the chamber is entered again afterwards to finish the job).
		const bool junkCarried = FindJunk(*player) >= 0;
		static int lastChamberSellTick = -100000;
		if (cleaned && junkCarried && !wantTown && ticks - lastChamberSellTick > 3000) {
			lastChamberSellTick = ticks;
			TraceFmt("bot: the chamber is empty, going home to sell what was collected");
			GoTown(*player, "chamber loot to sell");
			return;
		}
		// A very long stay is the last resort (something unreachable, a room the route search gave
		// up on), and it says so in the trace instead of leaving silently.
		if (setlvlnum == SL_VILEBETRAYER && Quests[Q_BETRAYER]._qactive == QUEST_DONE && cleaned && !junkCarried) {
			const Point portal { 35, 32 };
			if (self.WalkingDistance(portal) <= 1) {
				const Direction dir = GetDirection(self, portal);
				if (dir != Direction::NoDirection) {
					BeginStep(*player, dir);
					NoteOrder("quest", portal);
					return;
				}
			}
			if (PathTo(*player, portal, false)) {
				NoteOrder("quest", portal);
				return;
			}
		}
		const bool stuck = ticks - setLevelSince > 12000;
		static const int returnMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
		Point back {};
		if (((chamberDone && cleaned && !junkCarried) || stuck) && FindStair(*player, returnMessages, 2, back)) {
			if ((!cleaned || junkCarried) && ticks % 300 == 0)
				TraceFmt("bot: leaving the chamber after %d ticks with %d monster(s) alive, loot %d, objects %d, junk %d", ticks - setLevelSince, liveMonsters, lootOnFloor ? 1 : 0, objectsOnFloor ? 1 : 0, junkCarried ? 1 : 0);
			if (self.WalkingDistance(back) <= 1) {
				const Direction dir = GetDirection(self, back);
				if (dir != Direction::NoDirection) {
					BeginStep(*player, dir);
					NoteOrder("quest", back);
					return;
				}
			}
			if (PathTo(*player, back, false)) {
				NoteOrder("quest", back);
				return;
			}
		}
	} else {
		setLevelSince = -1;
	}

	// The Chamber of Bone: once per run the errand walks the hero onto the entrance tile and in;
	// the set-level block above reads the books and brings him out, and from then on the tile is
	// blocked for the rest of the run (HandleLevelChange), so the in-out ping-pong cannot start.
	// The same rule as QuestFloorErrand: the Chamber of Bone can wait while the floor still has loot,
	// objects or monsters. Without it the entrance errand ("act quest at (72,39)") and the pickup took
	// turns every few ticks and neither finished.
	if (!floorBusy && ChamberOfBoneErrand(*player, self)) {
		lastQuestOrderTick = ticks;
		return;
	}
	// The standing-tile side areas (King's lair, poisoned cave, pentagram): same rule -
	// only when the floor has nothing louder to do.
	if (!floorBusy && StandingTileErrand(*player, self)) {
		lastQuestOrderTick = ticks;
		return;
	}

	// Nothing reachable left to fight: now collect. Loot used to be taken *before* combat,
	// which made every coin in reach cut the chase short: the trace read fight, loot, fight,
	// loot, work, loot for hours - the hero looked like it could not make up its mind, walked
	// between monsters with its pack open and left fights half-finished. Monsters always come
	// first; the room has to be quiet before the pack opens.
	// A chase that has already started outranks a pile: "went after a skeleton, changed its mind,
	// went for the gold" was the loot branch taking the tick back every time the chased monster
	// was farther than LootSafeRadius - which is where a chase target almost always is. The pile
	// is picked up when the fight is over (or the target is gone/ignored).
	const bool chasePending = chaseTarget >= 0 && chaseTarget < static_cast<int>(MaxMonsters)
	    && activeMonsterFlag[chaseTarget] && !IsMonsterDead(Monsters[chaseTarget]) && !IsMonsterIgnored(chaseTarget);
	// Clear is the hunting pass: the pack stays shut while monsters still breathe on this floor.
	const bool looting = floorPhase == FloorPhase::Loot || floorPhase == FloorPhase::Quests;
	// The hunting pass walks past its own drops: a pile on or beside the hero's tile costs
	// no walk of its own, and taking it here is one less backtrack for the loot pass over
	// ground already walked. Only when no fight owns the tick (no target, no chase, no
	// fight mission): a swing is never cancelled for loot.
	// Magnet bargain: while it lasts the hero vacuums whatever she steps on even mid-chase.
	// A swing is still never cancelled: no target and no monster in face, as below.
	if (SupervisorMagnetActive() && target < 0
	    && ApproachableMonster(*player, LootInterruptRadius()) < 0 && PickUpUnderfoot(*player)) {
		NoteOrder("pickup");
		return;
	}
	if (floorPhase == FloorPhase::Clear && !chasePending && mission != 1 && target < 0
	    && ApproachableMonster(*player, LootInterruptRadius()) < 0 && PickUpUnderfoot(*player)) {
		NoteOrder("pickup");
		return;
	}
	if (looting && !chasePending && mission != 1 && ApproachableMonster(*player, LootInterruptRadius()) < 0 && PickUpNearby(*player, 1)) {
		mission = 2;
		missionUntil = ticks + MissionTicks;
		NoteOrder("pickup");
		return;
	}

	// A pending floor change is walked, never teleported: the hero goes to the stairs
	// herself. Monsters within reach were handled above, so the trip is still safe.
	if (StairErrand(*player)) {
		NoteOrder("stairs");
		return;
	}

	// No monster in reach: sweep up whatever lies on the floor before moving on. After a town
	// trip the floor is fresh and the sweep would be a waste: only the stairs matter. The sweep
	// only runs while the room is quiet: walking into a pack to grab a coin is how the hero
	// ended up threading between monsters with its pack open.
	// Clear is the hunting pass: coins and chests can wait (a barrel in the way is broken by
	// PathTo itself), so the sweep of loot and furniture starts with the loot pass.
	// (the phase gate is decided above, before the underfoot pickup)
	if (looting) {
		// One queue for the floor: a pile, a chest, a bookcase, a lever or a barrel. The kind of
		// work does not order the queue - the walk it costs does. Working one kind to exhaustion
		// first (all the gold, then all the chests) sent the hero past the chest standing next to
		// it and back across the room for a coin it had left behind.
		// The sweep keeps its hands off while a fight is still in the air: an object order issued
		// on a tick the fight happened to skip replaced the chase order and the hero alternated
		// between the two without moving. A unique lying in the room is a job in order - fight the
		// pack that guards it first, then take it - and a door errand outranks the sweep as well.
		const bool uniquePending = UniqueLootNear(*player, 15);
		const bool sweepBlocked = ticks - lastCombatTick < CombatSweepHoldTicks || chaseTarget >= 0 || uniquePending
		    || DoorErrandPending() || ticks - lastDoorOrderTick < 120;
		if (!sweepBlocked && ticks >= pickupNoRoomUntil) {
			const int work = LootStep(*player);
			if (work != 0) {
				NoteOrder(work == 1 ? "pickup" : (work == 2 ? "object" : "barrel"));
				return;
			}
		}
	}

	// Sector sweep: this patch of floor is finished - walk to the nearest patch that is not.
	// Without this the crawl picks the nearest frontier anywhere on the level, and the hero
	// zig-zags between two half-finished corners for the whole floor (the "runs back and
	// forth" report). The sector is only a movement plan: monsters, loot and furniture are
	// still handled by the rules above, which are all local.
	// sweepDest is the patch the hero is walking to. It is not the same thing as sweepSector
	// (the patch the hero stands in): the old code reset sweepSector to the *current* patch on
	// every tick until the hero arrived, so SweepSectorDone() answered for the old patch, the
	// sweep kept dispatching, and the wander rewrote the walkpath between two dispatches. The
	// hero paced on one tile while "act sector" and "act wander" alternated - the spiral.
	// It lives beside exploreGoal (explore.h): a hero rooted on the way to a patch has to be
	// able to retire that patch from the watchdog, or every re-plan walks back into the corner.
	// A monster the hero can reach inside this radius owns the movement: dispatching a walk to the
	// next patch on the same tick cancelled the chase route, the chase re-issued on the next tick,
	// and the hero ran between two plans without reaching either ("act chase" / "act sector" in a
	// loop around one room, coverage frozen for a thousand ticks).
	const bool combatOwnsMove = ApproachableMonster(*player, 12) >= 0;
	if (currlevel > 0 && !rush && !skipSweepAfterTown && !wantTown && !wantDescend && !combatOwnsMove && !IsBusy(*player)) {
		const Point here = SectorOf(self);
		if (sweepSector.x < 0) {
			sweepSector = here;
			sweepSectorSince = ticks;
			sweepDest = { -1, -1 };      // a new floor: no stale patch to walk to
		}
		if (sweepDest.x >= 0) {
			if (here == sweepDest) {
				// Arrived: this patch is now the one being worked.
				sweepSector = here;
				sweepSectorSince = ticks;
				sweepDest = { -1, -1 };
			} else {
				// A walk to another patch is a commitment: while it runs nobody else may
				// steer. Re-issue only when the path has run dry.
				if (player->walkpath[0] == WALK_NONE) {
					const Point walkTo = SectorWalkTarget(*player, sweepDest);
					if (walkTo.x < 0 || !PathTo(*player, walkTo, true)) {
						TraceFmt("bot: patch (%d,%d) cannot be walked into, working this one", sweepDest.x, sweepDest.y);
						sweepDest = { -1, -1 };
						sweepSector = here;
						sweepSectorSince = ticks;
					} else {
						NoteOrder("sector", walkTo);
					}
				}
				return;
			}
		}
		const bool cleared = SweepSectorDone(*player, sweepSector);
		const bool tired = ticks - sweepSectorSince > SweepSectorLimit;
		if (cleared || tired) {
			MarkSweepSectorDone(sweepSector);
			const Point next = ChooseSweepSector(*player, sweepSector);
			if (next.x >= 0) {
				const Point walkTo = SectorWalkTarget(*player, next);
				if (walkTo.x >= 0 && PathTo(*player, walkTo, true)) {
					sweepDest = next;
					NoteOrder("sector", walkTo);
					return;
				}
				// Only a patch with no reachable tile at all is written off. A step the
				// engine refused this moment must not cost the whole patch: the old line
				// marked it done on every failed PathTo, which is how whole corners of the
				// floor vanished from the sweep.
				if (walkTo.x < 0 || ReachDistance(walkTo) < 0)
					MarkSweepSectorDone(next);
			}
		}
	}

	// Nothing reachable nearby: keep exploring the level for monsters or stairs.
	// Same rule for the crawl: while a unique is waiting in the room, hunt and fetch instead of
	// wandering off to another corner.
	// A monster the hero can actually reach owns the next few ticks. Wander used to run on
	// every third tick regardless, and against a monster behind a shut door it rewrote the
	// walkpath right after the chase had ordered a step: the hero stepped at the door, the
	// wander stepped back, and the pair repeated for thousands of ticks ("the bot chases a
	// monster behind a closed door"). Chasing and opening the door is the sweep's job until
	// the monster is dead or ignored.
	const bool engaged = ApproachableMonster(*player, 6) >= 0;
	// The loot pass is a committed walk: while piles are still lying on this floor the queue owns
	// the movement. A wander step rewrote the walkpath to the pile every third tick, so the hero
	// cut a small zigzag along the wall and took only what the walk happened to cross.
	const bool lootOwnsMove = floorPhase == FloorPhase::Loot && LootWorkLeft(*player);
	if (!engaged && !lootOwnsMove && !UniqueLootNear(*player, 15) && (currentArm == 1 || ticks % 3 == 0)) {
		// The order names the tile the step walks to: "walking to (36,53)" is a claim the trace
		// can be checked against, and it replaces the vague "exploring the rest of the floor".
		if (WanderStep(*player))
			NoteOrder("wander", wanderTarget);
	}
}

/**
 * @brief Forget everything the previous run was doing.
 *
 * The tick counter does not restart with a new game, so "first tick" cannot be used to detect one;
 * the engine path that builds the game calls RequestStateReset() instead, and this runs on the next
 * tick. Without it a restart kept wantTown and the death order, and the hero stood on the town
 * spawn issuing nothing.
 */
void ResetRunState()
{
	wantTown = false;
	wantDescend = false;
	lastOrderWhy = "start";
	townReason = "";
	ResetChamberVisited();
	grindFloor = 0;
	grindHeroLevel = 0;
	wentToTown = false;
	ResetTownTasks();
	InvalidateRoomGraph();     // a new game reuses level numbers with a different plan
	// Everything remembered about the old world's monsters and orders is void: indices are
	// reused by the new world's roster, so a stale target or ignore would be read as a
	// different monster. The tick counter itself keeps running - every timer is absolute in it.
	monsterIgnoreUntil.fill(0);
	monsterUnhittableUntil.fill(0);
	deathStreak = 0;
	attackedMonster = -1;
	chaseTarget = -1;
	chaseProgressMonster = -1;
	loopMonster = -1;
	swingTarget = -1;
	shootTarget = -1;
	ResetCombatMemory();
	// The new world exists now, so any "build a new game" request is fulfilled. Without this the
	// guard at the top of Tick() kept returning every single tick of the new game (it repeats the
	// request every 90 ticks when the world has not changed yet, and the world has changed already):
	// the hero stood in town and never got an order, which looked like the bot simply freezing.
	restartRequestedTick = -1;
	newGameAfterLoad = false;
	Trace("bot: new game, bot state cleared");
}

void OnFirstTick(Player *player)
{
	if (ticks == 1) {
		// The save remembers which floors the hero has been on; the bot's "deepest floor" is
		// memory only, so a restart after a town save walked the hero down from level 1 again
		// (and a death loop restart did it over and over). Take the depth from the character.
		if (NormalMode() && savedLevel <= 0) {
			for (int level = 1; level < NUMLEVELS; level++) {
				if (player->_pLvlVisited[level])
					savedLevel = level;
			}
			if (savedLevel > 0) {
				TraceFmt("bot: the character has already been down to level %d, going back there", savedLevel);
				if (savedLevel > BotTargetLevel() && savedLevel <= BotMaxLevel() && std::getenv("DEVX_BOT_GOAL") == nullptr && !gbArenaMode) {
					GetOptions().Gameplay.botTargetLevel.SetValue(savedLevel);
					TraceFmt("bot: target level raised to %d so the restored hero resumes where the save left off", savedLevel);
				}
			}
		}
		LoadMemory();
		currentArm = ChooseArm(currlevel);
		ResetEpoch(*player);
		char line[192];
		std::snprintf(line, sizeof(line), "bot: first tick, class=%d stats str=%d mag=%d dex=%d vit=%d points=%d strategy=%d epochs=%d",
		    static_cast<int>(player->_pClass), player->_pStrength, player->_pMagic, player->_pDexterity, player->_pVitality,
		    player->_pStatPts, currentArm, epochsScored);
		// A newly built game (the restart after a death) starts with a clean slate: the previous
		// run's floor, town trip and pending order mean nothing here. Without this the hero stood
		// on the town spawn with wantTown=1 from the frame she died on and no order was issued.
		ResetRunState();
		Trace(line);
		NoteMoment(currlevel == 0 ? "The descent begins in Tristram" : "Into the dark, hero", UiFlags::ColorUiGold);
		// The book decides every spell branch below, and its contents were never in the trace:
		// a mage with no attack spell walks a floor without a single cast and nothing says why.
		TraceFmt("bot: book firebolt=%d fireball=%d charge=%d lightning=%d firewall=%d flash=%d shield=%d portal=%d",
		    player->GetSpellLevel(SpellID::Firebolt), player->GetSpellLevel(SpellID::Fireball),
		    player->GetSpellLevel(SpellID::ChargedBolt), player->GetSpellLevel(SpellID::Lightning),
		    player->GetSpellLevel(SpellID::FireWall), player->GetSpellLevel(SpellID::Flash),
		    player->GetSpellLevel(SpellID::ManaShield), player->GetSpellLevel(SpellID::TownPortal));
		// Normal mode: keep a checkpoint from the very first tick. Without one a death in the
		// first minute had nothing to load and the hero was patched up where he stood.
		if (NormalMode()) {
			lastSaveTick = ticks;
			// Saving on the first tick of a freshly built new game crashes the engine (the
			// first frame has not been drawn yet). The periodic checkpoint a minute later is
			// enough.
			Autosave(true);
		}
	}}

/** @brief React on the death frame: reload the checkpoint, or hand the new game to the launcher. */
bool HandleDeath(Player *player)
{
	// MyPlayerIsDead alone also counts: the engine sets it (and opens the death menu) on the frame
	// the hero dies, and the animation mode may already have moved on.
	if (player->_pmode == PM_DEATH || MyPlayerIsDead) {
		deaths++;
		OnSupervisorDeath();
		if (NormalMode()) {
			// Normal mode: a death means load the save. DoDeath must never reach
			// MyPlayerIsDead/gamemenu_on(), so the hero stands up for the one frame it
			// takes to reload; the real state then comes from the save file.
			if (secondWindArmed) {
				// A bought second wind: the hero rises where he fell, at full health, and the
				// save/new-game machinery below never runs - the supervisor's paid cheat.
				secondWindArmed = false;
				SetPlayerHitPoints(*player, player->_pMaxHP);
				player->_pInvincible = false;
				CalcPlrInv(*player, false);
				player->_pmode = PM_STAND;
				MyPlayerIsDead = false;
				NewPlrAnim(*player, player_graphic::Stand, player->_pdir);
				player->Stop();
				player->destAction = ACTION_NONE;
				NoteMoment("Second wind! The supervisor pulls the hero back", UiFlags::ColorWhitegold);
				Trace("bot: second wind spent, hero rises where he fell");
				return true;
			}
			deathStreak++;
			deathLevel = currlevel;
			if (deathStreak >= DeathsBeforeNewGame - 1 && currlevel >= 2) {
				grindFloor = currlevel - 1;
				grindHeroLevel = player->getCharacterLevel();
				TraceFmt("bot: %d death(s) on level %d; farming level %d until hero level %d", deathStreak, currlevel, grindFloor, grindHeroLevel + 1);
			}
			char deathLine[160];
			std::snprintf(deathLine, sizeof(deathLine), "bot: died on level %d (streak %d, deaths %d, tick %d)", currlevel, deathStreak, deaths, ticks);
			Trace(deathLine);
			{
				char moment[128];
				std::snprintf(moment, sizeof(moment), "Slain on level %d - back to the last save (%d of %d)", currlevel, deathStreak, DeathsBeforeNewGame);
				NoteMoment(moment, UiFlags::ColorRed);
			}
			player->_pmode = PM_STAND;
			MyPlayerIsDead = false;
			player->Stop();
			player->destAction = ACTION_NONE;
			// A load rebuilds the monsters: every index remembered from before the death now
			// points at another monster (or at nothing). Stale indices were the source of the
			// "swinging at empty floor with no monsters nearby" after a death.
			swingTarget = -1;
			attackedMonster = -1;
			chaseTarget = -1;
			chaseProgressMonster = -1;
			loopMonster = -1;
			monsterIgnoreUntil.fill(0);
			monsterUnhittableUntil.fill(0);
			pickupTarget = -1;
			pickupIgnored = -1;
			containerIgnored = { -1, -1 };
			airWatchBase = swingsIntoAir;
			airWatchTick = ticks;
			// Death: leave the game and let StartGame()'s own loop build the next one. It re-enters
			// the hero dialog, which answers itself for us (RequestAutoNewGame): the saved hero, a
			// new world, Normal difficulty - exactly the manual ESC -> New Game -> hero -> Normal
			// sequence, only without the clicks.
			// Death, the way the player does it by hand: "Load Game" first (the checkpoint comes back
			// with the gear on), then "New Game" -> our hero -> Normal, and the bot carries on. The
			// two steps are split over two ticks so the engine finishes the load before the new game
			// is asked for; between them the bot issues no orders of its own.
			if (!newGameAfterLoad) {
				newGameAfterLoad = true;
				Trace("bot: died, loading the last save");
				std::fflush(nullptr);
				gamemenu_load_game(false);
				return true;
			}
			newGameAfterLoad = false;
			Trace("bot: starting a new game with the loaded hero (Normal)");
			RequestAutoNewGame();
			gbRunGameResult = true;
			gamemenu_new_game();
			restartRequestedTick = ticks;
			return true;
		}
		// Endless mode: instead of a single-player game over, put the hero back on their
		// feet. Reacting on the first death frame keeps DoDeath from ever reaching
		// MyPlayerIsDead/gamemenu_on(), which would pause the whole game.
		SetPlayerHitPoints(*player, player->_pMaxHP);
		// Mana stays where it was: refilling it on resurrection was a free mana bar, and the
		// mage is meant to live off potions (or fall back to the staff) like everyone else.
		player->_pInvincible = false;
		// The block flag is the engine's: CalcPlrInv() sets it from the shield actually worn.
		// Forcing it on made the renderer load the block animation of a hero who has no shield
		// ("Failed to open file plrgfx\warrior\wln\wlnbl.cl2") and the game died on a fatal dialog.
		CalcPlrInv(*player, false);
		player->_pmode = PM_STAND;
		MyPlayerIsDead = false;
		NewPlrAnim(*player, player_graphic::Stand, player->_pdir);
		player->Stop();
		player->destAction = ACTION_NONE;
			char deathLine[128];
		std::snprintf(deathLine, sizeof(deathLine), "bot: died on level %d, resurrecting (deaths=%d, ticks=%d)", currlevel, deaths, ticks);
		Trace(deathLine);
		{
			char moment[96];
			std::snprintf(moment, sizeof(moment), "Slain on level %d - the hero rises again", currlevel);
			NoteMoment(moment, UiFlags::ColorRed);
		}
		return true;
	}

	return false;
}

/** @brief Run the DEVX_BOT_TEST* / DEVX_BOT_QUICK debug hooks and report whether the tick is over. */
bool RunTestHooks(Player *player)
{
	// Parsed once, not per tick per hook: getenv+atoi on every call was noise, and a
	// malformed value ("abc" -> atoi 0) fired its hook on the first tick instead of
	// never (ParseBotTickEnv in bot/settings.h).
	struct TestHookTicks {
		int quick;
		int hurt;
		int fresh;
		int death;
		int gear;
		int scroll;
		int town;
		int stats;
		int staff;
		int id;
		int mana;
		int gold;
	};
	static const TestHookTicks hookTicks {
		ParseBotTickEnv(std::getenv("DEVX_BOT_QUICK")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTHURT")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTFRESH")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTDEATH")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTGEAR")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTSCROLL")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTTOWN")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTSTATS")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTSTAFF")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTID")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTMANA")),
		ParseBotTickEnv(std::getenv("DEVX_BOT_TESTGOLD")),
	};
	if (hookTicks.quick >= 0 && ticks >= hookTicks.quick)
			FinishDemo("quick run");
		// Test hook: drop the hero to a fifth of her health at a given tick, to exercise the
		// hurt -> town -> Pepin path without waiting for a dungeon to grind her down.
		static bool testHurtFired = false;
		if (hookTicks.hurt >= 0 && !testHurtFired && ticks >= hookTicks.hurt) {
			testHurtFired = true;
			player->_pHitPoints = std::max(1, player->_pMaxHP / 5);
			// The engine recomputes _pHitPoints from the base pair every tick, so hurting only
			// the visible value heals itself: drop the base too.
			player->_pHPBase = std::max(1, player->_pMaxHPBase / 5);
			TraceFmt("bot: test hurt, hp %d of %d", player->_pHitPoints, player->_pMaxHP);
		}
		// Test hook: run the brand-new-game path at a given tick, without needing three deaths.
		static bool testFreshFired = false;
		if (hookTicks.fresh >= 0 && !testFreshFired && ticks >= hookTicks.fresh) {
			testFreshFired = true;
			StartFreshGame(*player);
			return true;
		}
		// Test hook: force a death at a given tick to exercise the endless respawn path.
		static bool testDeathFired = false;
		if (hookTicks.death >= 0 && !testDeathFired && ticks >= hookTicks.death && player->_pmode != PM_DEATH) {
			testDeathFired = true;
			StartPlayerKill(*player, DeathReason::MonsterOrTrap);
		}
		// Test hook: put a better copy of the body armour into the pack, so the "wear it instead
		// of the worn piece" swap (which needs the chest slot occupied) can be exercised without
		// waiting for a lucky drop.
		static bool testGearFired = false;
		if (hookTicks.gear >= 0 && !testGearFired && ticks >= hookTicks.gear
		    && !player->InvBody[INVLOC_CHEST].isEmpty()) {
			Item better = player->InvBody[INVLOC_CHEST];
			better._iIvalue += 1000;
			if (AutoPlaceItemInInventory(*player, better)) {
				testGearFired = true;
				TraceFmt("bot: test gear, a better body armour (value %d) was put in the pack", better._iIvalue);
			}
		}
		// Test hook: hand the hero a scroll of town portal, so scroll casting can be exercised
		// without waiting for one to drop.
		static bool testScrollFired = false;
		if (hookTicks.scroll >= 0 && !testScrollFired && ticks >= hookTicks.scroll) {
			Item scroll;
			scroll._iSeed = AdvanceRndSeed();
			SetRndSeed(scroll._iSeed);
			GetItemAttrs(scroll, IDI_PORTAL, 1);
			scroll._iIdentified = true;
			scroll._iCreateInfo = 1;
			if (AutoPlaceItemInInventory(*player, scroll)) {
				testScrollFired = true;
				Trace("bot: test scroll of town portal put in the pack");
			}
		}
		// Test hook: order a trip to town at a given tick, so the town-portal path is exercised
		// without waiting for a hero who is hurt with an empty belt.
		static bool testTownFired = false;
		if (hookTicks.town >= 0 && !testTownFired && currlevel >= 1 && ticks >= hookTicks.town) {
			testTownFired = true;
			Trace("bot: test town order");
			GoTown(*player, "test");
		}
		// Test hook: grant stat points at a given tick, so the level-up allocation can be
		// exercised without grinding a level first.
		static bool testStatsFired = false;
		if (hookTicks.stats >= 0 && !testStatsFired && ticks >= hookTicks.stats) {
			testStatsFired = true;
			player->_pStatPts += 10;
			TraceFmt("bot: test stats, %d stat point(s) granted", player->_pStatPts);
		}
		// Test hook: a staff in the pack, so the "sell it at Adria" errand can be exercised.
	static bool testStaffFired = false;
	if (hookTicks.staff >= 0 && !testStaffFired && ticks >= hookTicks.staff) {
		testStaffFired = true;
		Item staff;
		staff._iSeed = AdvanceRndSeed();
		SetRndSeed(staff._iSeed);
		GetItemAttrs(staff, IDI_SHORTSTAFF, 1);
		staff._iIdentified = true;
		staff._iCreateInfo = 1;
		if (AutoPlaceItemInInventory(*player, staff))
			Trace("bot: test staff put in the pack");
	}
	// Test hook: an unidentified magic item in the pack and a purse one gold short of Cain's
	// fee, so the "save for the identification instead of shopping" path can be exercised.
	static bool testIdFired = false;
	if (hookTicks.id >= 0 && !testIdFired && ticks >= hookTicks.id) {
		testIdFired = true;
		Item unknown;
		unknown._iSeed = AdvanceRndSeed();
		SetRndSeed(unknown._iSeed);
		GetItemAttrs(unknown, IDI_WARRCLUB, 1);
		unknown._iMagical = ITEM_QUALITY_MAGIC;
		unknown._iIdentified = false;
		unknown._iIvalue = 200;
		if (AutoPlaceItemInInventory(*player, unknown))
			Trace("bot: test identify, an unidentified magic item was put in the pack");
		player->_pGold = IdentifyCost - 1;
		TraceFmt("bot: test identify, purse set to %d, one identification costs %d", player->_pGold, IdentifyCost);
	}
	// Test hook: put mana flasks on the belt, so the "sell all mana at Adria" errand can be
	// exercised without waiting for the hero to pick one up.
	static bool testManaFired = false;
	if (hookTicks.mana >= 0 && !testManaFired && ticks >= hookTicks.mana) {
		testManaFired = true;
		int placed = 0;
		for (const _item_indexes miscId : { IDI_MANA, IDI_FULLMANA }) {
			Item flask;
			flask._iSeed = AdvanceRndSeed();
			SetRndSeed(flask._iSeed);
			GetItemAttrs(flask, miscId, 1);
			flask._iIdentified = true;
			flask._iCreateInfo = 1;
			if (AutoPlaceItemInBelt(*player, flask, true))
				placed++;
		}
		TraceFmt("bot: test mana, %d flask(s) placed on the belt", placed);
	}
	// Test hook: put gold in the purse, so the stash deposit (gold above the reserve) can be
		// exercised without a long shopping run.
		static bool testGoldFired = false;
		if (hookTicks.gold >= 0 && !testGoldFired && ticks >= hookTicks.gold) {
			Item gold {};
			gold._itype = ItemType::Gold;
			gold._ivalue = 3000;
			if (GoldAutoPlace(*player, gold)) {
				testGoldFired = true;
				player->_pGold = CalculateGold(*player);
				TraceFmt("bot: test gold, purse %d", player->_pGold);
			}
		}

		return false;
}

} // namespace devilution::bot
