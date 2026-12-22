/**
 * @file bot/level.cpp
 *
 * Implementation of the checkpoint save.
 */
#include "bot/level.h"

#include "bot/diag.h"

#include "bot/doors.h"

#include "bot/objects.h"

#include "bot/monsters.h"

#include "bot/shops.h"

#include "bot/move.h"

#include "utils/log.hpp"

#include "gamemenu.h"

#include "monster.h"
#include "items.h"
#include "quests.h"

#include "bot/pickup.h"
#include "bot/settings.h"

#include "bot/town.h"

#include "inv.h"

#include "levels/gendung.h"

#include "levels/trigs.h"

#include "bot/explore.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "utils/paths.h"
#include "utils/str_cat.hpp"

#include "bot/combat.h"
#include "bot/loot.h"
#include "bot/rooms.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "loadsave.h"
#include "menu.h"
#include "options.h"

namespace devilution::bot {

int portalCastUntil = 0;

/**
 * @brief Is this position worth reloading after a death?
 *
 * The periodic save used to happen wherever the hero stood, including the last moment before
 * a death. After dying the bot reloaded that exact surrounded spot and died again within
 * seconds - three loads, three deaths, new game. A checkpoint is only taken in town, or on a
 * floor with no monster hunting within 8 tiles and enough health to fight.
 */

// Gharbad's script only advances while the hero is outside his light. The hero's own light radius
// is about ten tiles, so the walk-away aims comfortably past it.
constexpr int GharbadAwayRadius = 16;

// The Chamber of Bone is visited at most once per run: the engine drops the hero back next to
// the entrance on the way out, so a second visit only repeated the in-out ping-pong.
static bool chamberVisited = false;

// ===== Service saves =====
//
// The engine addresses characters by slot number and writes single_N.sv, and the hero-select
// menu lists every single_N.sv it can read (pfile_ui_set_hero_infos, pfile.cpp). The bot's
// checkpoint copies therefore showed up in the menu as extra agents next to the player's own
// heroes. They live as bot-*.sv files now and are put back as single_N.sv only for the moment
// the engine needs to read one - the menu never sees them.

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
		// Rank by the walk the router would take, not the crow-flies line: a stair behind a
		// wall reads "near" on WalkingDistance and costs a lap of the floor. Unreachable
		// stairs (the field has no path) rank last but stay choosable.
		const int reach = ReachDistance(trigs[i].position);
		const int distance = reach >= 0 ? reach : (1 << 19) + player.position.tile.WalkingDistance(trigs[i].position);
		if (distance >= bestDistance)
			continue;
		bestDistance = distance;
		result = trigs[i].position;
	}
	return bestDistance < (1 << 20);
}

/** @brief Order the walk back up to town. The hero climbs the stairs herself. */
void GoTown(Player &player, const char *why)
{
	if (gbArenaMode) {
		// Arena has no stairs up: a trip home is a walk into the portal - either the one a
		// scroll opens now, or the free one that already stands on the floor once the hall is
		// swept. Refusing the trip because the pack holds no scroll left the bot standing in
		// the hall with a full pack and an open portal two tiles away.
		if (CountPortalScrolls(player) == 0 && TownPortalOnThisFloor().x < 0 && !MageCanCastTownPortal(player)) {
			Trace("bot: arena - no portal scroll, fighting on");
			wantTown = false;
			return;
		}
	}
	if (currlevel == 0)
		return;
	if (wantTown) {
		// The walk home is already under way; re-issuing the order every tick would
		// restart the stair search and the hero would never get moving.
		return;
	}
	if (currlevel >= 1 && currlevel <= MaxDungeonLevel)
		savedLevel = std::max<int>(savedLevel, currlevel);
	wentToTown = true;                  // a real round trip: the next dungeon entry is a return
	lastOrderWhy = why;
	// Leaving a side area for town interrupts the visit: the chamber must be entered again after
	// the trip to finish what was started (a full pack is the usual reason to come here at all).
	if (setlevel)
		chamberVisited = false;
	wantTown = true;
	wantDescend = false;
	stairOrderTick = ticks;
	stairIssuedTick = ticks;
	stairBestDist = 1 << 20;
	stairGoal = Point { -1, -1 };
	townReason = why;
	char line[128];
	std::snprintf(line, sizeof(line), "bot: heading up out of level %d to town (%s)", currlevel, why);
	Trace(line);
	// From the second floor down the walk home is a long climb; a scroll of town portal is
	// what it is for. The portal opens in front of the hero and the ordinary stair order
	// below walks her into it (the portal's trigger counts as a way up), so a failed cast
	// simply falls back to the climb.
	static int lastPortalTick = -100000;
	// Short cooldown: a cancelled cast (a monster interrupted the animation) has to be retried soon,
	// or the hero starts walking the stairs and the scroll stays in the pack for ever.
	if ((currlevel >= 2 || gbArenaMode) && CountPortalScrolls(player) > 0 && ticks - lastPortalTick > 90 && OpenTownPortal(player)) {
		lastPortalTick = ticks;
		// Protect the animation for a moment: the engine needs a few frames between ACTION_SPELL
		// and the frame that spawns the portal, and a walk order in between cancels the cast (the
		// scroll stays in the pack and no portal ever appears).
		portalCastUntil = ticks + 12;
		Trace("bot: opening a town portal");
	}
	else if ((currlevel >= 2 || gbArenaMode) && ticks - lastPortalTick > 90 && MageCastTownPortal(player)) {
		// The book holds the same door the scroll opens, paid from the pool instead of the pack:
		// a caster who has burned through every flask still walks home on his own mana.
		lastPortalTick = ticks;
		portalCastUntil = ticks + 12;
		Trace("bot: mage opens a town portal with his own spell");
	}
}

/** @brief Rescues already spent on a hero who is off the active level (see CheckPendingLevelChange). */
static int stuckLevelRescues = 0;

/** @brief Watchdog a level change the engine never serviced: the hero would stay off the active level forever. */
bool CheckPendingLevelChange(Player *player)
{
	// Standing on the floor, alive and not changing levels, yet the hero's level field disagrees with
	// the world: this is not a pending change but a stale field (a new game built from a save can
	// leave plrlevel behind). Treating it as pending froze everything after this check for ever -
	// "the bot stands still", with ticks stuck on the same number while the heartbeat kept counting.
	if (player->_pmode != PM_NEWLVL && player->_pHitPoints > 0 && player->plractive && !player->isOnActiveLevel()) {
		TraceFmt("bot: hero level %d does not match the world (%d), correcting it", player->plrlevel, currlevel);
		player->setLevel(currlevel);
		stallNewLvlHeartbeat = 0;
		stuckLevelRescues = 0;
		return false;
	}
	if (player->_pmode == PM_NEWLVL || !player->isOnActiveLevel()) {
		if (stallNewLvlHeartbeat == 0) {
			stallNewLvlHeartbeat = heartbeat;
		} else if (heartbeat - stallNewLvlHeartbeat > NewLvlGrace) {
			// The engine serviced the request long ago - the world ticks on, only the hero's own
			// fields were left behind (StartNewLvl parks her in PM_NEWLVL and paints plrlevel with
			// the argument the caller passed). Put her back on the floor that is actually loaded
			// before anything drastic: a hero who is merely out of sync needs no restart.
			stallNewLvlHeartbeat = heartbeat;   // every stage gets its own window
			player->_pmode = PM_STAND;
			player->Stop();
			player->destAction = ACTION_NONE;
			player->setLevel(currlevel);
			player->_pInvincible = *GetOptions().Gameplay.invinciblePlayer;
			MyPlayerIsDead = false;
			if (stuckLevelRescues == 0) {
				++stuckLevelRescues;
				TraceFmt("bot: the level change left the hero behind (plrlevel %d, world %d), syncing her back", player->plrlevel, currlevel);
				return true;
			}
			// Still off the world after a full grace: the only way out is the one the game uses
			// itself. StartPlayerKill() is the single place the engine runs on a death, and with
			// the bot playing it asks for a new game with the saved hero - StartGame() rebuilds the
			// world in town and the hero dialog answers itself. Never reload a save from here: one
			// bad slot turned a level-18 character into a level-1 stranger mid-game.
			++stuckLevelRescues;
			Trace("bot: the hero is still off the world, handing her to the engine death path (new game)");
			StartPlayerKill(*player, DeathReason::MonsterOrTrap);
		}
		return true;
	}

	stuckLevelRescues = 0;
	return false;
}

/** @brief Drop the save and start from town with a level-1 hero, like a new game. */
void StartFreshGame(Player &player)
{
	Trace("bot: too many deaths in a row, hard-resetting the hero in place");
	// Rebuilding the world from inside bot::Tick() is not safe: bot::Tick() is called from
	// the game loop, and both StartNewLvl(WM_DIABNEWGAME) and re-creating the live hero
	// end in SIGSEGV right after the call (bot-trace-fresh.log: "fresh[5]" then EXIT=139,
	// gdb: crash inside the frame, not in the bot). A full heal plus a walk to town is what
	// the player actually needs after a death streak, so do only that here.
	SetPlayerHitPoints(player, player._pMaxHP);
	// No mana refill on the reset: the hero's pool only comes back from potions.
	player._pInvincible = false;
	CalcPlrInv(player, false);   // the block flag is the engine's (shield or not), never forced
	player._pmode = PM_STAND;
	player.Stop();
	player.destAction = ACTION_NONE;
	MyPlayerIsDead = false;
	deathStreak = 0;
	deathLevel = -1;
	if (currlevel != 0) {
		Trace("bot: back to town for a restock after the death streak");
		RequestTown(player);
	}
	townStartTick = ticks;
	levelStartTick = ticks;
	lastCombatTick = ticks;
	quietTicks = 0;
	levelTicks = 0;
	stairsGuard = 90;
}

/**
 * @brief Park the hero in a clean stand state before the engine swaps levels.
 *
 * StartNewLvl() only reports the intent: it sets _pmode = PM_NEWLVL and pushes an SDL
 * event. When the hero is still mid-walk or mid-swing at that moment the engine can leave
 * the request unanswered, and since the bot already runs on the old level it then stops
 * ticking ("not on the active level") while the screen sits on an empty black level.
 * Standing still first keeps the swap clean.
 */
void SettleForLevelChange(Player &player)
{
	player.Stop();
	player.destAction = ACTION_NONE;
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	if (player._pmode != PM_NEWLVL && player._pmode != PM_DEATH) {
		player._pmode = PM_STAND;
		NewPlrAnim(player, player_graphic::Stand, player._pdir);
	}
}

/** @brief Order town in one step, the way the town-portal trigger does it. */
void RequestTown(Player &player)
{
	// A side area (Chamber of Bone, the Poisoned Water Supply, the Skeleton King's lair) is left
	// with the engine's "return" message and the level it was entered from; "previous floor" would
	// decrement the set level number and load a dungeon floor that has nothing to do with it.
	if (setlevel) {
		StartNewLvl(player, WM_DIABRTNLVL, GetMapReturnLevel());
		return;
	}
	// "Previous floor" only steps one floor up: with the hero at 11% health and no potions that is
	// how she walked 9 -> 8 -> 7 -> 6 while trying to get home. The portal trigger passes 0 with
	// WM_DIABTOWNWARP (trigs.cpp: _tlvl = 0), the handler loads plrlevel, and 0 is town.
	//
	// CreateTown() has no branch for ENTRY_TWARPDN, and GetPortalLvlPos() runs only for
	// ENTRY_WARPLVL, so the arrival tile is whatever ViewPosition the old floor left behind.
	// The arena hero came home holding its hall coordinates (91,91) - outside the town grid
	// (10..84) - and the bot could not path anywhere from there: no shop goal, no vendor,
	// idle for thousands of ticks. Land next to the player's own portal pad instead, the
	// same tile the engine puts the hero on when a town portal is taken.
	ViewPosition = Point { 58, 41 };
	StartNewLvl(player, WM_DIABTOWNWARP, 0);
}

/** @brief The floor is finished: pick up what lies underfoot, then walk to the stairs. */
void FinishFloor(Player *player, bool almostDone)
{
	if (IsBusy(*player))
		player->Stop();
	// Nothing left to kill here, but loot is loot: sweep what is within reach before
	// taking the stairs. After a town trip the floor was rebuilt, so go straight for
	// the stairs and do not re-loot.
	if (!skipSweepAfterTown && !almostDone && PickUpNearby(*player))
		return;
	Descend(*player);
	// The walk itself. Descend() only raises the flag; the staircase is reached through
	// StairErrand(), and the tick returns right after this call - so without it the flag sat
	// set for ever: the L4 trace showed "looking for the stairs down" once, then a hero
	// standing on (56,61) with 22 monsters around her and not one step towards the stairs.
	StairErrand(*player);
	return;
}

/** @brief Per-floor bookkeeping: forget the last floor, keep the stairs, reset the town errands. */
void HandleLevelChange(Player *player, Point self)
{
	// Level bookkeeping must run even while a step animates: the old counters only
	// advanced on idle frames, so the level timer never expired and the bot never
	// took the stairs down.
	if (currlevel != lastLevel) {
		// A different floor: the plan is different too. The graph is rebuilt before anything asks
		// it where the rooms are.
		BuildRoomGraph();
		char line[160];
		std::snprintf(line, sizeof(line), "bot: level %d -> %d, bot state reset (last order: %s, wantTown=%d wantDescend=%d)", lastLevel, currlevel, lastOrderWhy, wantTown ? 1 : 0, wantDescend ? 1 : 0);
		Trace(line);
		{
			char moment[96] = "";
			if (currlevel == 0) {
				std::snprintf(moment, sizeof(moment), "Returned to Tristram");
			} else if (lastLevel >= 0 && currlevel > lastLevel) {
				std::snprintf(moment, sizeof(moment), "Descending into the %s", FloorName(currlevel).c_str());
			} else if (lastLevel >= 0 && currlevel < lastLevel) {
				std::snprintf(moment, sizeof(moment), "Climbing back to the %s", FloorName(currlevel).c_str());
			}
			if (moment[0] != '\0')
				NoteMoment(moment, currlevel == 0 ? UiFlags::ColorUiSilverDark : UiFlags::ColorUiGold);
		}
		// A floor change nobody ordered means the engine moved the hero: the only thing that
		// does that in single player is a town portal he stepped on. It is logged loudly
		// because it silently undoes an entire sweep. Arena halls are the exception: their
		// stairs and portals change the hall without ever raising a town/descend order.
		if (lastLevel >= 0 && !wantTown && !wantDescend && !gbArenaMode)
			Trace("bot: level changed without an order - the hero was teleported (town portal?)");
		// Coming back from town refreshes the floor (monsters respawn), so continuing a
		// finished sweep is worthless. But a town trip is often taken mid-floor (a full pack,
		// a hurt hero): then the floor is not finished and the sweep must resume - the old
		// check treated the very first descent from town as a "return" and skipped level 1
		// entirely, stairs or not.
		const bool returnedFromTown = lastLevel == 0 && currlevel > 0 && wentToTown;
		// Do not clear wentToTown on the way *into* town: the flag describes a round trip, and
		// clearing it on the 1 -> 0 step made the 0 -> 1 return look like a fresh entry, so the
		// "go straight to the stairs after town" path never ran.
		if (currlevel == 0) {
			// Keep townLeaveSwept: it is what the return trip needs to know whether the floor
			// was finished. Clearing it here made the return re-sweep the reloaded level and
			// walk home to sell it again, for ever.
			skipSweepAfterTown = false;
		} else if (returnedFromTown) {
			wentToTown = false;
			// A mid-floor trip still has to pass through the deep floors on the way back: the
			// old rule only skipped the sweep of a *finished* floor, so every pack trip sent the
			// hero sweeping level 1 again and the dive never got past level 3.
			skipSweepAfterTown = townLeaveSwept || currlevel < savedLevel;
			// The shortcut is a head start, not a permanent state: it used to stay set until the
			// next level change, and since the loot gate keeps the floor open, a floor that came
			// back "not finished" never swept again - the hero stood rooted with 54 items on the
			// floor and 4000 ticks went by. It now expires on its own.
			skipSweepUntil = skipSweepAfterTown ? ticks + SkipSweepTicks : 0;
			if (currlevel < savedLevel) {
				// Back in the dungeon but above the floor the trip left: keep descending.
				wantDescend = true;
				wantTown = false;
				stairOrderTick = ticks;
				stairIssuedTick = ticks;
				stairBestDist = 1 << 20;
				stairGoal = Point { -1, -1 };
			}
			// A level load can leave the actor's "future" tile elsewhere; the engine turns the
			// hero with GetDirection(player.position.future, monster.position.future), so a
			// stale future made every swing face the wrong tile after a town return.
			player->Stop();
			player->position.future = player->position.tile;
		} else if (skipSweepAfterTown && currlevel < savedLevel) {
			// Still on the way back to the floor the trip left (the climb down is one floor at
			// a time): pass through the already cleared floors instead of re-sweeping them.
			// The climb is an order, not a suggestion: with the descend flag cleared the hero
			// stood on level 1 and wandered instead of taking the stairs.
			wentToTown = false;
			wantDescend = true;
			wantTown = false;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
			TraceFmt("bot: on the way back down to level %d, passing through level %d", savedLevel, currlevel);
		} else {
			wentToTown = false;
			skipSweepAfterTown = false;
		}
		if (currlevel != 0)
			townLeaveSwept = false;
		if (skipSweepAfterTown) {
			TraceFmt("bot: back from town on level %d; the floor was already finished, walking straight to the remembered stairs", currlevel);
		} else if (returnedFromTown) {
			TraceFmt("bot: back from town on level %d; the floor was not finished, resuming the sweep", currlevel);
		}
		// "Deaths in a row" means deaths at the same checkpoint. Reaching a new floor proves
		// the save is survivable again; without this the third death of a whole run - hours
		// apart, on three different floors - dropped the hero back to a full heal and town.
		if (deathLevel >= 0 && currlevel > deathLevel)
			deathStreak = 0;
		lastLevel = currlevel;
		// Do not save on the very tick a floor is entered: the engine is still finishing the
		// level change, and the crash log ended right after "saved (level N, tick ...)" on a
		// fresh floor. The periodic safe save (a minute later, when the hero is settled) is
		// the checkpoint; the death handler still has the town save as a fallback.
		if (NormalMode())
			lastSaveTick = ticks;
		stallTicks = 0;
		noProgressCount = 0;
		attackedMonster = -1;
		monsterIgnoreUntil.fill(0);
		monsterUnhittableUntil.fill(0);
		loopMonster = -1;
		operateAttempted = { -1, -1 };
		operateAttempts = 0;
		containerIgnored = { -1, -1 };
		containerIgnoreUntil = 0;
		ResetTownTasks();
		// A new floor starts with a fresh look at whether the pack takes loot: the trip to
		// town that this flag earns is what empties it.
		packFull = false;
		lastCoveredTiles = -1;
		lastCoverTick = ticks;
		progressAnchor = { -1, -1 };
		progressAnchorTick = ticks;
		progressCover = -1;
		progressAttacks = attacksMade;
		progressUseful = usefulActions;
		// Walking back into the dungeon with an empty belt means the town had nothing to sell
		// (no gold, no stock)
		if (currlevel > 0 && MyPlayer != nullptr && CountBeltPotions(*MyPlayer) == 0)
			restockFailedTick = ticks;
		wanderDir = Direction::NoDirection;
		lastPosition = self;
		levelStartTick = ticks;
		lastCombatTick = ticks;
		visitedMap.fill(0);
		blockedMap.fill(0);
		blockedUntil.fill(0);
		ResetSweepSectors();
		// The Chamber of Bone entrance changes level when the hero merely stands on it; the engine
		// puts him back next to it on the way out, so the sweep crossed it again and again (in, a
		// few steps, out, in). Block it: routes go around, and nothing steps on it by accident.
		// Block the entrance only when the visit is behind us (or impossible): while the errand
		// still intends to go in, the tile has to stay walkable for that one step.
		const bool chamberSpent = chamberVisited || Quests[Q_SCHAMB]._qactive == QUEST_DONE || Quests[Q_SCHAMB]._qactive == QUEST_NOTAVAIL;
		if (chamberSpent && currlevel == Quests[Q_SCHAMB]._qlevel && Quests[Q_SCHAMB]._qslvl != 0)
			MarkBlockedFor(Quests[Q_SCHAMB].position, 1 << 20);
		exploreGoal = { -1, -1 };
		exploreGoalTries = 0;
		swingTarget = -1;
		tileVisits.fill(0);
		lastLoopPosition = { -1, -1 };
		circlingUntilTick = 0;
		stillPosition = { -1, -1 };
		stillSinceTick = ticks;
		stairsGuard = 90;
		descentHeldSince = -1;
		holdReported = false;
		sweptSince = -1;
		// The floor changed, so the stair order that got us here is fulfilled
		// home crosses several floors, and dropping the order on every level change left
		// the bot wandering the crypt instead of climbing out. It lives until town.
		if (wantTown && currlevel != 0) {
			wantTown = true;
			stairOrderTick = ticks;
			stairIssuedTick = ticks;
			stairBestDist = 1 << 20;
			stairGoal = Point { -1, -1 };
		} else {
			wantTown = false;
		}
		wantDescend = false;
		if (currlevel == 0) {
			townStartTick = ticks;      // a fresh visit starts now, not when the last one began
			ResetTownTasks();
		}
		// The run has a goal depth: say so once when it is reached, and print what the hero
		// sees on the new floor so a bad plan is visible from the first tick.
		if (NormalMode() && currlevel >= BotTargetLevel() && !goalReached) {
			goalReached = true;
			TraceFmt("bot: GOAL reached: entered level %d (target %d), the way down is closed from here", currlevel, BotTargetLevel());
		}
		TracePerception(*player);
	}
}

/**
 * @brief Quest work on the current floor: talk to Snotspill so the sign chamber opens.
 *
 * Ogden's sign sits in a set piece whose wall only opens when the hero has spoken to
 * Snotspill (TalktoMonster() sets Quests[Q_LTBANNER]._qvar1 = 2 and redraws the map). The bot
 * treats talkable monsters as non-targets, so this one is walked to on purpose and "attacked"
 * once: CheckNewPath() turns an ACTION_ATTACKMON on a monster with a talk message into
 * TalktoMonster() instead of a blow.
 */
namespace {

/** @brief Quest books that stand on a pedestal and start their quest when read. */
struct PedestalBook {
	_object_id type;
	quest_id quest;
	int unread;                   ///< the book counts as unread while the quest variable holds this
};

constexpr PedestalBook PedestalBooks[] = {
	{ OBJ_BLINDBOOK, Q_BLIND, 0 },
	{ OBJ_BLOODBOOK, Q_BLOOD, 0 },
	{ OBJ_STEELTOME, Q_WARLORD, QS_WARLORD_INIT },
};

} // namespace

/**
 * @brief Read a quest book on a pedestal, walking to it when asked to.
 *
 * The books of the Halls of the Blind, the Blood Stone's set piece and the warlord's tomb all work
 * the same way: OperateBookLever() starts the quest on the first read and leaves the reward beside
 * the book. Two things made the hero walk up to a book and then leave it alone - the errand was
 * gated behind the quests pass, which a floor with loot left never reached, and the book's own tile
 * is a pedestal, so the route has to end on a free neighbour. It is used from that neighbour.
 *
 * @param player The hero.
 * @param allowWalk When false, the errand only acts while the hero already stands beside the book.
 * @return True when the errand acted or is waiting for the order to play out.
 */
bool QuestBookErrand(Player &player, bool allowWalk)
{
	for (const PedestalBook &book : PedestalBooks) {
		if (!Quests[book.quest].IsAvailable() || Quests[book.quest]._qvar1 != book.unread)
			continue;
		for (int i = 0; i < MAXOBJECTS; i++) {
			const Object &object = Objects[i];
			if (object._oDelFlag || object._otype != book.type || !object.canInteractWith())
				continue;
			if (player.position.tile.WalkingDistance(object.position) <= 1) {
				if (!IsBusy(player)) {
					std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
					player.destAction = ACTION_OPERATE;
					player.destParam1 = i;
					player.destParam2 = 0;
					NoteOrder("quest", object.position);
					TraceFmt("bot: reading the book at (%d,%d) (type %d)", object.position.x, object.position.y, static_cast<int>(object._otype));
				}
				return true;
			}
			if (!allowWalk)
				continue;
			// The book stands on a pedestal, so its own tile is not walkable and PathTo() on it
			// failed with "goal walkable 0". The route ends on the cheapest free neighbour.
			Point stand {};
			int standDistance = 1 << 20;
			for (const Direction dir : AllDirections) {
				const Point next = object.position + dir;
				if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
					continue;
				const int candidate = ReachDistance(next);
				if (candidate >= 0 && candidate < standDistance) {
					standDistance = candidate;
					stand = next;
				}
			}
			if (standDistance == (1 << 20))
				continue;
			// A route that fails must not be re-planned every tick: the errand would starve the
			// loot pass it is supposed to lead.
			static Point noRouteAt { -1, -1 };
			static int noRouteUntil = 0;
			if (object.position == noRouteAt && ticks < noRouteUntil)
				continue;
			if (PathTo(player, stand, false)) {
				NoteOrder("quest", stand);
				return true;
			}
			noRouteAt = object.position;
			noRouteUntil = ticks + 300;
			break;
		}
	}
	return false;
}

/**
 * @brief Takes the tavern sign itself once Snotspill's wall is down: the chest in the chamber,
 *        then the banner it drops.
 *
 * The descend order runs no loot pass and the stairs down stand inside that same chamber, so a
 * hero who only opens the wall walks out of it and straight downstairs with the sign still lying
 * on the floor: the trip to Ogden never has anything to carry and the quest is left unfinished.
 */
static bool SignPieceErrand(Player &player, Point self)
{
	if (!Quests[Q_LTBANNER].IsAvailable() || Quests[Q_LTBANNER]._qactive == QUEST_DONE)
		return false;
	if (Quests[Q_LTBANNER]._qvar1 < 2) // Snotspill has not opened the way in yet
		return false;
	if (FindQuestItem(player, IDI_BANNER) >= 0)
		return false;

	int banner = -1;
	int bannerDistance = 1 << 20;
	for (int i = 0; i < ActiveItemCount; i++) {
		const int index = ActiveItems[i];
		const Item &item = Items[index];
		if (item.isEmpty() || item.IDidx != IDI_BANNER)
			continue;
		if (dItem[item.position.x][item.position.y] == 0)
			continue;
		const int candidate = self.WalkingDistance(item.position);
		if (candidate < bannerDistance) {
			bannerDistance = candidate;
			banner = index;
		}
	}
	if (banner >= 0) {
		const Point at = Items[banner].position;
		if (self.WalkingDistance(at) <= 1) {
			// Take the sign through the ordinary pickup path, never through AutoGetItem() alone:
			// the sign is a multi-cell piece, a floor of looting leaves the pack fragmented with no
			// hole for it, and the raw call then put the piece back on the floor without a word -
			// the errand kept answering "in progress" while the hero stood on it. That is the
			// reported "the bot has no room in the inventory to lift the sign": cells=5, pack=19,
			// the hero rooted on (57,80) for four hundred ticks with nothing logged.
			// PickUpItemIndex() already knows what to do with a quest piece that does not fit: drop
			// the cheapest thing carried, and raise the pack-full trip home when nothing can go.
			static uint32_t signHoldSince = 0;
			if (PickUpItemIndex(player, banner)) {
				signHoldSince = 0;
				return true;
			}
			if (signHoldSince == 0) {
				signHoldSince = ticks;
				TraceFmt("bot: the sign at (%d, %d) does not fit, making room in the pack", at.x, at.y);
			} else if (ticks - signHoldSince > 900) {
				// Half a minute of trying with a pack that accepts nothing is a reason to leave the
				// piece for the next visit, not to stand on it for the rest of the run.
				signHoldSince = 0;
				Trace("bot: the sign never fitted the pack, leaving it for the next visit");
				return false;
			}
			return true;
		}
		if (PathTo(player, at, false)) {
			NoteOrder("quest", at);
			return true;
		}
	}

	int chest = -1;
	int chestDistance = 1 << 20;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag || object._otype != OBJ_SIGNCHEST || !object.canInteractWith())
			continue;
		const int candidate = self.WalkingDistance(object.position);
		if (candidate < chestDistance) {
			chestDistance = candidate;
			chest = i;
		}
	}
	if (chest < 0)
		return false;
	const Point chestAt = Objects[chest].position;
	if (self.WalkingDistance(chestAt) <= 1) {
		if (player.destAction == ACTION_OPERATE && player.destParam1 == chest)
			return true;
		if (!IsBusy(player)) {
			std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
			player.destAction = ACTION_OPERATE;
			player.destParam1 = chest;
			player.destParam2 = 0;
			NoteOrder("quest", chestAt);
			Trace("bot: opening the sign chest in Snotspill's chamber");
		}
		return true;
	}
	Point stand {};
	int standDistance = 1 << 20;
	for (const Direction dir : AllDirections) {
		const Point next = chestAt + dir;
		if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
			continue;
		const int candidate = self.WalkingDistance(next);
		if (candidate < standDistance) {
			standDistance = candidate;
			stand = next;
		}
	}
	if (standDistance == (1 << 20))
		return false;
	if (PathTo(player, stand, false)) {
		NoteOrder("quest", stand);
		return true;
	}
	return false;
}

bool QuestFloorErrand(Player &player, Point self, bool force, bool signOnly)
{
	// A monster within reach outranks every quest errand. The Gharbad walk (level 4) took the tick
	// from the fight on alternate ticks and the hero walked past the pack to him without killing
	// anything - "goes to the exit bumping into monsters and not fighting them".
	if (!force && (ApproachableMonster(player, 6) >= 0 || chaseTarget >= 0))
		return false;
	// The sign in the pack is Ogden's business, not Snotspill's. The engine turns a blow at
	// Snotspill into TalktoMonster(), and his TEXT_BANNER11 branch takes the sign out of the
	// pack and closes the quest on the spot - no walk to Tristram, no reward, and the tavern
	// never heard about it (the L4 trace: the banner was handed over at the stairs). While the
	// hero carries it the only errand left is the trip home, which the town code runs.
	if (FindQuestItem(player, IDI_BANNER) >= 0)
		return false;
	if (Quests[Q_LTBANNER].IsAvailable()) {
		// The saved quest state can be ahead of a freshly generated level: _qvar1 says the wall
		// into the sign chamber was opened in an earlier game while this world's set piece is
		// still sealed (a new game started from the character keeps the quest variables). The
		// stairs down sit inside that chamber, so the test is the stairs themselves: when they
		// cannot be reached, Snotspill has to be spoken to again - the engine opens the wall on
		// the first talk of THIS world (the monster flag starts unset).
		static const int downMessages[] = { WM_DIABNEXTLVL };
		Point stairsDown {};
		const bool stairsBlocked = !FindStair(player, downMessages, 1, stairsDown) || !WalkReachable(player, stairsDown);
		// The engine's own picture of "the wall into the sign chamber is open" is ResyncQuests()
		// for _qvar1 == 2, and it opens TWO rectangles: the entrance on the outer corner of the
		// set piece, and the near half of the chamber. Opening only the half - which is what a
		// single first talk does - leaves the way in sealed whenever the level was rebuilt, and
		// a hero already standing inside stays caged. That is exactly what level 4 showed: the
		// staircase six tiles away with reach=0 and sixty lines of "asking Snotspill".
		static int openedWallLevel = -1;
		if (stairsBlocked && Quests[Q_LTBANNER]._qvar1 >= 2 && openedWallLevel != currlevel) {
			openedWallLevel = currlevel;
			ObjChangeMap(SetPiece.position.x + SetPiece.size.width - 2,
			    SetPiece.position.y + SetPiece.size.height - 2,
			    SetPiece.position.x + SetPiece.size.width + 1,
			    SetPiece.position.y + SetPiece.size.height + 1);
			ObjChangeMap(SetPiece.position.x, SetPiece.position.y,
			    SetPiece.position.x + (SetPiece.size.width / 2) + 2,
			    SetPiece.position.y + (SetPiece.size.height / 2) - 2);
			Trace("bot: the sign chamber was still sealed, opened both halves of the wall");
			return true;
		}
		// Only Snotspill's FIRST line of this world is worth asking for: MonsterTalk opens the
		// chamber for TEXT_BANNER10 and never again, while his TEXT_BANNER11 line takes the sign
		// out of the pack and closes the quest without Ogden ever seeing it. So the saved quest
		// variable decides - not the monster's state. Hard cap of six attempts per floor; after
		// that the errand is over and the floor machine moves on (the trace was 64 identical
		// "asking Snotspill" lines in a row, which is the hang).
		static int talkLevel = -1;
		static int talkAttempts = 0;
		if (talkLevel != currlevel) {
			talkLevel = currlevel;
			talkAttempts = 0;
		}
		if (ticks % 300 == 0 && Quests[Q_LTBANNER]._qvar1 < 2)
			TraceFmt("bot: sign quest qvar1=%d stairsBlocked=%d attempts=%d", static_cast<int>(Quests[Q_LTBANNER]._qvar1), stairsBlocked ? 1 : 0, talkAttempts);
		if (Quests[Q_LTBANNER]._qvar1 < 2 && talkAttempts < 6) {
			const Monster *snotspill = FindUniqueMonster(UniqueMonsterType::SnotSpill);
			if (snotspill != nullptr && (snotspill->hitPoints >> 6) > 0) {
				const int index = static_cast<int>(snotspill - Monsters);
				if (activeMonsterFlag[index]) {
					const Point tile = snotspill->position.tile;
					if (self.WalkingDistance(tile) <= 1) {
						// One pending order at a time: re-issuing ACTION_ATTACKMON on every tick cleared
						// the walkpath under the engine's feet and the talk never ran. Let it play out.
						if (player.destAction == ACTION_ATTACKMON && player.destParam1 == index)
							return true;
						if (IsBusy(player))
							return true;
						std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
						player.destAction = ACTION_ATTACKMON;
						player.destParam1 = index;
						player.destParam2 = 0;
						NoteOrder("talk", tile);
						++talkAttempts;
						TraceFmt("bot: asking Snotspill about the tavern sign (attempt %d)", talkAttempts);
						return true;
					}
					if (PathTo(player, tile, true)) {
						NoteOrder("quest", tile);
						return true;
					}
				}
			}
		} else if (Quests[Q_LTBANNER]._qvar1 < 2 && talkAttempts == 6) {
			talkAttempts = 7;
			Trace("bot: Snotspill will not open the way down, giving up on him for this floor");
		}
	}

	// The order to go down asks only for the sign errand: the rest of the floor's quests stay
	// for the quest phase. Without this the descend branch fell through to Gharbad the Weak and
	// the hero walked away from the sealed staircase into a conversation that was already done.
	// The sign itself is part of that errand - the chest in the chamber and the banner it drops.
	if (signOnly)
		return SignPieceErrand(player, self);

	// Zhar the Mad (Q_ZHAR, the library on floor 8): the first talk makes him hand over a spell
	// book (TalktoMonster calls CreateTypeItem next to him and sets _qvar1 = ITEM_SPAWNED); the
	// book is ordinary loot for the sweep. He turns hostile straight after, and the combat code
	// finishes him. Attempts are capped per floor, like Snotspill, so a blocked library cannot
	// turn into a talk loop.
	if (Quests[Q_ZHAR].IsAvailable() && Quests[Q_ZHAR]._qvar1 < QS_ZHAR_ITEM_SPAWNED) {
		static int zharLevel = -1;
		static int zharAttempts = 0;
		if (zharLevel != currlevel) {
			zharLevel = currlevel;
			zharAttempts = 0;
		}
		if (zharAttempts < 6) {
			const Monster *zhar = FindUniqueMonster(UniqueMonsterType::Zhar);
			if (zhar != nullptr && (zhar->hitPoints >> 6) > 0) {
				const int index = static_cast<int>(zhar - Monsters);
				if (activeMonsterFlag[index]) {
					const Point tile = zhar->position.tile;
					if (self.WalkingDistance(tile) <= 1) {
						if (player.destAction == ACTION_ATTACKMON && player.destParam1 == index)
							return true;             // the talk order is already pending
						if (!IsBusy(player)) {
							std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
							player.destAction = ACTION_ATTACKMON;
							player.destParam1 = index;
							player.destParam2 = 0;
							NoteOrder("talk", tile);
							++zharAttempts;
							TraceFmt("bot: asking Zhar the Mad for a book (attempt %d)", zharAttempts);
						}
						return true;
					}
					if (PathTo(player, tile, true)) {
						NoteOrder("quest", tile);
						return true;
					}
				}
			}
		}
	}


	// The Warlord of Blood (Q_WARLORD, Crypt floors 21-23): killing him ends the quest
	// (CheckQuestKill), but the combat pass leaves talkable uniques alone, so the errand
	// opens the conversation exactly like Zhar's. After the first talk he turns hostile
	// and the fight owns him; attempts are capped per floor like every other talk here.
	if (Quests[Q_WARLORD].IsAvailable() && Quests[Q_WARLORD]._qvar1 < QS_WARLORD_ATTACKING) {
		static int warlordLevel = -1;
		static int warlordAttempts = 0;
		if (warlordLevel != currlevel) {
			warlordLevel = currlevel;
			warlordAttempts = 0;
		}
		if (warlordAttempts < 6) {
			const Monster *warlord = FindUniqueMonster(UniqueMonsterType::WarlordOfBlood);
			if (warlord != nullptr && (warlord->hitPoints >> 6) > 0) {
				const int index = static_cast<int>(warlord - Monsters);
				if (activeMonsterFlag[index]) {
					const Point tile = warlord->position.tile;
					if (self.WalkingDistance(tile) <= 1) {
						if (player.destAction == ACTION_ATTACKMON && player.destParam1 == index)
							return true;
						if (!IsBusy(player)) {
							std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
							player.destAction = ACTION_ATTACKMON;
							player.destParam1 = index;
							player.destParam2 = 0;
							NoteOrder("talk", tile);
							++warlordAttempts;
							TraceFmt("bot: challenging the Warlord of Blood (attempt %d)", warlordAttempts);
						}
						return true;
					}
					if (PathTo(player, tile, true)) {
						NoteOrder("quest", tile);
						return true;
					}
				}
			}
		}
	}

	// Lachdanan (Q_VEIL, cathedral floor 14): two talks and an errand below. The first talk
	// puts the quest in motion; the golden elixir spawns on floor 15 (ResyncQuests) and is
	// ordinary quest loot there; the second talk, elixir in hand, consumes it and he dies
	// talking - and the death speech only finishes with the hero in sight, so between the
	// consuming talk and the quest closing the errand simply stands by.
	if (Quests[Q_VEIL].IsAvailable() && Quests[Q_VEIL]._qactive != QUEST_DONE) {
		const Monster *lachdan = FindUniqueMonster(UniqueMonsterType::Lachdan);
		if (lachdan != nullptr && (lachdan->hitPoints >> 6) > 0) {
			const int index = static_cast<int>(lachdan - Monsters);
			if (activeMonsterFlag[index]) {
				const Point tile = lachdan->position.tile;
				const bool carriesElixir = FindQuestItem(player, IDI_GLDNELIX) >= 0;
				const bool deathSpeech = Quests[Q_VEIL]._qvar2 >= QS_VEIL_ITEM_SPAWNED;
				const bool wantsTalk = carriesElixir || Quests[Q_VEIL]._qactive == QUEST_INIT || deathSpeech;
				if (wantsTalk && self.WalkingDistance(tile) <= 1) {
					if (deathSpeech && !carriesElixir) {
						return true;   // stand by in sight while he finishes; issue nothing
					}
					static int lachdanLevel = -1;
					static int lachdanAttempts = 0;
					if (lachdanLevel != currlevel) {
						lachdanLevel = currlevel;
						lachdanAttempts = 0;
					}
					if (!carriesElixir && lachdanAttempts >= 6) {
						// The opening talk will not land: leave him (the floor cap bounds this).
					} else {
						if (player.destAction == ACTION_ATTACKMON && player.destParam1 == index)
							return true;   // the talk order is already pending
						if (!IsBusy(player)) {
							std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
							player.destAction = ACTION_ATTACKMON;
							player.destParam1 = index;
							player.destParam2 = 0;
							NoteOrder("talk", tile);
							if (!carriesElixir)
								++lachdanAttempts;
							Trace(carriesElixir ? "bot: giving Lachdanan the golden elixir" : "bot: talking to Lachdanan");
						}
						return true;
					}
				}
				if (wantsTalk && PathTo(player, tile, true)) {
					NoteOrder("quest", tile);
					return true;
				}
			}
		}
	}

	// Book of Blood (Q_BLOOD): reading OBJ_BLOODBOOK spawns a Blood Stone; the stone belongs on
	// the pedestal in the same set piece (OperatePedestal takes it from the pack, opens more of the
	// room and spawns the next one). The third stone drops the Armor of Valor and ends the quest.
	// The stones themselves are quest items, so the ordinary loot logic picks them up; this errand
	// only carries one to the pedestal.
	const auto stoneInHandOrUnderfoot = [&player]() {
		for (int i = 0; i < player._pNumInv; i++) {
			if (!player.InvList[i].isEmpty() && player.InvList[i].IDidx == IDI_BLDSTONE)
				return true;
		}
		for (int i = 0; i < ActiveItemCount; i++) {
			const Item &item = Items[ActiveItems[i]];
			if (!item.isEmpty() && item.IDidx == IDI_BLDSTONE
			    && dItem[item.position.x][item.position.y] != 0)
				return true;
		}
		return false;
	};
	if (Quests[Q_BLOOD].IsAvailable() && (Quests[Q_BLOOD]._qvar1 >= 1 || stoneInHandOrUnderfoot())) {
		bool carriesStone = false;
		for (int i = 0; i < player._pNumInv; i++) {
			const Item &item = player.InvList[i];
			if (!item.isEmpty() && item.IDidx == IDI_BLDSTONE) {
				carriesStone = true;
				break;
			}
		}
		if (!carriesStone) {
			// A stone that just fell out of the wall is a quest item on the floor, and this errand
			// owns the walk to it: the pedestal only takes one out of the pack, so a hero who stands
			// by the pedestal empty-handed stalls the room for ever while the loot pass walks past
			// the stone ("no route onto the loot").
			int stone = -1;
			int stoneDistance = 1 << 20;
			for (int i = 0; i < ActiveItemCount; i++) {
				const int index = ActiveItems[i];
				const Item &item = Items[index];
				if (item.isEmpty() || item.IDidx != IDI_BLDSTONE)
					continue;
				if (dItem[item.position.x][item.position.y] == 0)
					continue;
				const int candidate = self.WalkingDistance(item.position);
				if (candidate < stoneDistance) {
					stoneDistance = candidate;
					stone = index;
				}
			}
			if (stone >= 0 && !IsBusy(player)) {
				const Point at = Items[stone].position;
				if (self.WalkingDistance(at) <= 1) {
				// Through the ordinary pickup path, like the sign: the raw AutoGetItem puts
				// the stone back on the floor when the pack has no hole for it, and the
				// errand then stood by the pedestal empty-handed for ever.
				static uint32_t stoneHoldSince = 0;
				if (PickUpItemIndex(player, stone)) {
					stoneHoldSince = 0;
					TraceFmt("bot: took the blood stone at (%d,%d)", at.x, at.y);
					return true;
				}
				if (stoneHoldSince == 0) {
					stoneHoldSince = ticks;
					TraceFmt("bot: the blood stone at (%d,%d) does not fit, making room in the pack", at.x, at.y);
				} else if (ticks - stoneHoldSince > 900) {
					stoneHoldSince = 0;
					Trace("bot: the blood stone never fitted the pack, leaving it for the next visit");
					return false;
				}
				return true;
			}
				// The stone may lie on a tile no path leads onto (the rim of the set piece), so the
				// stand tile next to it is the target; the pickup itself happens above, once there.
				Point stand {};
				int standDistance = 1 << 20;
				for (const Direction dir : AllDirections) {
					const Point next = at + dir;
					if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
						continue;
					const int candidate = self.WalkingDistance(next);
					if (candidate < standDistance) {
						standDistance = candidate;
						stand = next;
					}
				}
				if (standDistance != (1 << 20) && PathTo(player, stand, false)) {
					NoteOrder("quest", stand);
					return true;
				}
			}
		}
		if (carriesStone) {
			for (int i = 0; i < MAXOBJECTS; i++) {
				const Object &object = Objects[i];
				if (object._oDelFlag || object._otype != OBJ_PEDESTAL || !object.canInteractWith() || object._oVar6 >= 3)
					continue;
				if (self.WalkingDistance(object.position) <= 1) {
					if (!IsBusy(player)) {
						std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
						player.destAction = ACTION_OPERATE;
						player.destParam1 = i;
						player.destParam2 = 0;
						NoteOrder("quest", object.position);
						Trace("bot: putting the blood stone on the pedestal");
					}
					return true;
				}
				Point stand {};
				int standDistance = 1 << 20;
				for (const Direction dir : AllDirections) {
					const Point next = object.position + dir;
					if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
						continue;
					const int candidate = self.WalkingDistance(next);
					if (candidate < standDistance) {
						standDistance = candidate;
						stand = next;
					}
				}
				if (standDistance == (1 << 20))
					continue;
				if (PathTo(player, stand, false)) {
					NoteOrder("quest", stand);
					return true;
				}
				break;
			}
		}
	}

	// Na-Krul's tomes (floor 24): three Crypt tomes (_oVar8 6, 7, 8) wake him in that order,
	// and the engine resets the sequence on a wrong read. The errand feeds them strictly in
	// order and tracks the stage itself (the sequence counter is file-local to the engine);
	// a read the engine refused leaves the tome standing, which steps the stage back. If the
	// tomes ever desync anyway, the room lever (ordinary lootable) closes the quest as well.
	if (currlevel == 24 && !setlevel && Quests[Q_NAKRUL]._qactive != QUEST_DONE
	    && Quests[Q_NAKRUL]._qactive != QUEST_NOTAVAIL) {
		static const uint8_t tomeOrder[] = { 6, 7, 8 };
		static int nakrulStage = 0;
		if (nakrulStage > 0) {
			// A refused read leaves the previous tome standing: step back and retry it.
			for (int i = 0; i < MAXOBJECTS; i++) {
				const Object &object = Objects[i];
				if (!object._oDelFlag && object._otype == OBJ_L5BOOKS
				    && object._oVar8 == tomeOrder[nakrulStage - 1] && object.canInteractWith()) {
					nakrulStage--;
					break;
				}
			}
		}
		if (nakrulStage < 3) {
			int tome = -1;
			for (int i = 0; i < MAXOBJECTS; i++) {
				const Object &object = Objects[i];
				if (object._oDelFlag || object._otype != OBJ_L5BOOKS || !object.canInteractWith())
					continue;
				if (object._oVar8 != tomeOrder[nakrulStage])
					continue;
				if (tome < 0 || self.WalkingDistance(object.position)
				        < self.WalkingDistance(Objects[tome].position))
					tome = i;
			}
			if (tome >= 0) {
				const Object &object = Objects[tome];
				if (self.WalkingDistance(object.position) <= 1) {
					if (!IsBusy(player)) {
						std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
						player.destAction = ACTION_OPERATE;
						player.destParam1 = tome;
						player.destParam2 = 0;
						NoteOrder("quest", object.position);
						TraceFmt("bot: reading Na-Krul's tome %d of 3", nakrulStage + 1);
						++nakrulStage;
					}
					return true;
				}
				Point stand {};
				int standDistance = 1 << 20;
				for (const Direction dir : AllDirections) {
					const Point next = object.position + dir;
					if (!InDungeonBounds(next) || IsLevelTrigger(next) || !PosOkPlayer(player, next))
						continue;
					const int candidate = self.WalkingDistance(next);
					if (candidate < standDistance) {
						standDistance = candidate;
						stand = next;
					}
				}
				if (standDistance != (1 << 20) && PathTo(player, stand, false)) {
					NoteOrder("quest", stand);
					return true;
				}
			}
		}
	}

	// Cornerstone of the World (Crypt, floor 21): the quest ends the moment an item is
	// placed on the cornerstone tile (PlaceItemInWorld checks only the tile), so the errand
	// drops a piece of carried junk on it from each side in rotation, facing the tile, and
	// verifies through the quest state. A refused drop (the faced tile would not take it)
	// leaves the piece in hand and the next side tries the next piece.
	if (CornerStone.isAvailable() && Quests[Q_CORNSTN]._qactive != QUEST_DONE) {
		static int cornerDroppedAt = -100000;
		if (ticks - cornerDroppedAt < 60)
			return true;   // the drop command is still in flight: let the quest state answer
		static const Displacement sideOff[] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
		static const Direction faceDir[] = { Direction::South, Direction::West, Direction::North, Direction::East };
		static int cornerSide = 0;
		const Point stoneTile = CornerStone.position;
		const Point standTile = stoneTile + sideOff[cornerSide];
		if (self != standTile) {
			if (PathTo(player, standTile, false)) {
				NoteOrder("quest", standTile);
				return true;
			}
			cornerSide = (cornerSide + 1) % 4;   // this side cannot be stood on: try the next
			return true;
		}
		const int junk = FindJunk(player);
		if (junk < 0) {
			Trace("bot: the Cornerstone wants an item placed on it, but the pack carries nothing to spare");
			return false;
		}
		player._pdir = faceDir[cornerSide];
		cornerSide = (cornerSide + 1) % 4;
		cornerDroppedAt = ticks;
		if (InvDropItem(player, junk + INVITEM_INV_FIRST)) {
			TraceFmt("bot: placing an item on the Cornerstone of the World");
			return true;
		}
		Trace("bot: the Cornerstone tile refused the item, trying another side");
		return true;
	}

	// Pedestal quest books (the Halls of the Blind, the Blood Stone, the Steel Tome): reading one
	// starts the floor's quest, and the nearest-first sweep would only find it after everything
	// else on the floor. The book is taken by QuestBookErrand(), which runs in the loot pass too:
	// the phase gate below kept it shut while chests and piles were left, so the hero walked up
	// to an unread book and the quest never started.
	if (QuestBookErrand(player, true))
		return true;

	// Gharbad the Weak: he hands over one item per conversation and only advances his script
	// while the hero is out of his sight (ProcessUniqueMonster checks IsTileVisible), so the
	// errand talks, walks out of his light and comes back. "Out of sight" is a light radius, not a
	// tick count: stepping for 240 ticks kept the hero two or three tiles away and the script
	// never moved on, so the walk now runs until he really cannot see the hero.
	if (Quests[Q_GARBUD].IsAvailable() && Quests[Q_GARBUD]._qactive != QUEST_DONE && Quests[Q_GARBUD]._qvar1 < QS_GHARBAD_ATTACKING) {
		const Monster *garbad = FindUniqueMonster(UniqueMonsterType::Garbud);
		if (garbad != nullptr && (garbad->hitPoints >> 6) > 0) {
			const int index = static_cast<int>(garbad - Monsters);
			if (activeMonsterFlag[index]) {
				const Point tile = garbad->position.tile;
				static int awayUntil = 0;      // time limit for the walk-away, 0 when not walking
				if (awayUntil != 0) {
					const int away = self.WalkingDistance(tile);
					if (away >= GharbadAwayRadius) {
						awayUntil = 0;         // far enough: he cannot see the hero any more
					} else if (ticks > awayUntil) {
						awayUntil = 0;         // gave up (a short corridor): talk anyway
						TraceFmt("bot: could not get clear of Gharbad (still %d tiles), talking again", away);
					} else {
						if (!IsBusy(player)) {
							if (!StepAway(player, tile))
								WanderStep(player);
						}
						return true;
					}
				}
				if (self.WalkingDistance(tile) <= 1) {
					if (!IsBusy(player)) {
						std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
						player.destAction = ACTION_ATTACKMON;
						player.destParam1 = index;
						player.destParam2 = 0;
						NoteOrder("talk", tile);
						Trace("bot: talking to Gharbad the Weak");
						awayUntil = ticks + 900;   // walk out of his sight before the next talk
					}
					return true;
				}
				if (PathTo(player, tile, true)) {
					NoteOrder("quest", tile);
					return true;
				}
			}
		}
	}
	return false;
}

/**
 * @brief Is a quest of this floor still waiting for the hero?
 *
 * The three floor-bound quests the bot actually walks are the banner of the Halls of the Blind,
 * Gharbad the Weak and the Chamber of Bone. The chamber keeps its own visited flag, the two
 * others keep their own quest state, so this is the same answer the errands themselves use -
 * which is exactly what the phase machine has to trust.
 */
bool QuestWorkLeft()
{
	if (setlevel)
		return false;            // inside a side area the chamber errand is out of scope
	// The sign chest cannot be opened before the talk, so a floor holding it sealed has quest
	// work left whatever _qactive says: a saved game can leave the quest in QUEST_INIT while
	// IsAvailable() is already true, and the phase machine then closed as "no quests" with the
	// chest still shut, the wall still up and the stairs down unreachable behind it.
	if (Quests[Q_LTBANNER].IsAvailable() && Quests[Q_LTBANNER]._qvar1 < 2)
		return true;
	// An active sign quest is not floor work by itself: once the wall is open (_qvar1 >= 2) the
	// sign is ordinary loot and the delivery happens in town. Keeping the line here held floor 4
	// in the quest phase for thousands of ticks with the stairs eight tiles away.
	if (Quests[Q_GARBUD].IsAvailable() && Quests[Q_GARBUD]._qactive != QUEST_DONE
	    && Quests[Q_GARBUD]._qvar1 < QS_GHARBAD_ATTACKING)
		return true;
	if (Quests[Q_SCHAMB]._qlevel == currlevel && Quests[Q_SCHAMB]._qactive == QUEST_ACTIVE
	    && Quests[Q_SCHAMB]._qslvl != 0 && !chamberVisited)
		return true;
	// The blood room (Q_BLOOD) is a set piece of one floor: reading the book spawns the first stone,
	// the pedestal takes three, and only the Armor of Valor ends the quest. Without this the phase
	// machine closed the floor as "quests done" with the room still sealed and BLOOD at a=1.
	if (Quests[Q_BLOOD].IsAvailable() && Quests[Q_BLOOD]._qlevel == currlevel
	    && Quests[Q_BLOOD]._qactive != QUEST_DONE)
		return true;
	// The magic rock (Q_ROCK) lies on a stand in the catacombs, and not necessarily on the floor the
	// quest counter names, so the floor has work left while the stone itself is still lying here.
	if (Quests[Q_ROCK].IsAvailable() && Quests[Q_ROCK]._qactive != QUEST_DONE) {
		for (int i = 0; i < ActiveItemCount; i++) {
			const Item &rock = Items[ActiveItems[i]];
			if (!rock.isEmpty() && rock.IDidx == IDI_ROCK
			    && dItem[rock.position.x][rock.position.y] != 0)
				return true;
		}
	}
	// Zhar the Mad ends his own quest when his library is opened and he falls, so the floor has
	// work left while he still stands. Without this the phase machine called the quests of floor
	// 8 done with his library unopened and nine monsters alive.
	if (Quests[Q_ZHAR].IsAvailable() && Quests[Q_ZHAR]._qvar1 < QS_ZHAR_ITEM_SPAWNED
	    && FindUniqueMonster(UniqueMonsterType::Zhar) != nullptr)
		return true;
	// The talkable Crypt uniques: the Warlord until he turns, Lachdanan while a talk or the
	// death speech is still owed. Between Lachdanan's talks the elixir fetch below owns the
	// errand, so the floor only counts as quest work while he still needs the hero here.
	if (Quests[Q_WARLORD].IsAvailable() && Quests[Q_WARLORD]._qvar1 < QS_WARLORD_ATTACKING)
		return true;
	if (Quests[Q_VEIL].IsAvailable() && Quests[Q_VEIL]._qactive != QUEST_DONE
	    && (Quests[Q_VEIL]._qactive == QUEST_INIT || Quests[Q_VEIL]._qvar2 >= QS_VEIL_ITEM_SPAWNED
	        || (MyPlayer != nullptr && FindQuestItem(*MyPlayer, IDI_GLDNELIX) >= 0)))
		return true;
	// Standing-tile set levels: the King's lair and the poisoned cave once their town talks
	// opened them, the pentagram once the staff hand-over spawned the portal state (>= 3).
	if (Quests[Q_SKELKING].IsAvailable() && Quests[Q_SKELKING]._qactive == QUEST_ACTIVE)
		return true;
	if (Quests[Q_PWATER].IsAvailable() && Quests[Q_PWATER]._qactive == QUEST_ACTIVE)
		return true;
	if (Quests[Q_BETRAYER].IsAvailable() && Quests[Q_BETRAYER]._qactive != QUEST_DONE
	    && Quests[Q_BETRAYER]._qvar1 >= 3)
		return true;
	// The Cornerstone is floor 21's work while it stands open; Na-Krul's tomes are floor 24's.
	if (Quests[Q_CORNSTN].IsAvailable() && Quests[Q_CORNSTN]._qactive != QUEST_DONE)
		return true;
	if (currlevel == 24 && Quests[Q_NAKRUL]._qactive != QUEST_DONE
	    && Quests[Q_NAKRUL]._qactive != QUEST_NOTAVAIL)
		return true;
	return false;
}

/**
 * @brief The Chamber of Bone (Q_SCHAMB): walk into the entrance on floor 6, read the books
 * inside and come back out.
 *
 * On floor 6 every "back to the previous level" stair tile is ordinary except one: the tile at
 * Quests[Q_SCHAMB].position, which the level generator turns into the way into the set level
 * SL_BONECHAMB (InitL2Triggers). Inside, the two books are operated like chests (added to the
 * lootable list) and the up-stairs lead back to floor 6.
 */
bool ChamberVisited()
{
	return chamberVisited;
}

void ResetChamberVisited()
{
	chamberVisited = false;
}

void MarkChamberVisited()
{
	chamberVisited = true;
}

/** @brief Display name for a standing-tile quest (trace lines only). */
static const char *StandingQuestName(quest_id quest)
{
	switch (quest) {
	case Q_SKELKING:
		return "the Skeleton King's lair";
	case Q_PWATER:
		return "the poisoned-water cave";
	case Q_BETRAYER:
		return "Lazarus's pentagram";
	default:
		return "a side area";
	}
}

/**
 * @brief Step onto a standing-tile set-level entrance: the Skeleton King's lair (floor 2),
 * the poisoned-water cave (floor 1) and Lazarus's pentagram (floor 15).
 *
 * The engine enters these the moment the hero stands on the quest tile (CheckQuests,
 * PM_STAND), so the errand is the Chamber of Bone's walk with the entry condition per quest:
 * the lair and the cave only once their town talks have opened them (inside, nothing counts
 * until the quest is ACTIVE), the pentagram once the staff hand-over has brought the portal
 * state to _qvar1 >= 3. Routes treat live tiles as unwanted stairs (move.cpp), so only this
 * errand ever steps on one deliberately.
 */
bool StandingTileErrand(Player &player, Point self)
{
	if (setlevel)
		return false;
	static const quest_id quests[] = { Q_SKELKING, Q_PWATER, Q_BETRAYER };
	for (const quest_id questId : quests) {
		const Quest &quest = Quests[questId];
		if (quest._qslvl == 0 || quest._qactive == QUEST_NOTAVAIL || quest._qactive == QUEST_DONE)
			continue;
		if (currlevel != quest._qlevel)
			continue;
		if (questId == Q_BETRAYER) {
			if (quest._qvar1 < 3)
				continue;   // the pentagram opens only after the staff hand-over
		} else if (quest._qactive != QUEST_ACTIVE) {
			continue;       // INIT: the tile would open, but nothing inside counts yet
		}
		const Point entry = quest.position;
		// Same guard as the Chamber of Bone: a quest position that is really an ordinary
		// stair trigger belongs to another world; stepping there teleports the hero elsewhere.
		bool isStair = false;
		for (int i = 0; i < numtrigs; i++) {
			if (trigs[i].position == entry) {
				isStair = true;
				break;
			}
		}
		if (isStair)
			continue;
		if (self == entry)
			return false;   // standing on it: the engine changes level on its own
		if (self.WalkingDistance(entry) <= 1) {
			const Direction dir = GetDirection(self, entry);
			if (dir != Direction::NoDirection) {
				BeginStep(player, dir);
				NoteOrder("quest", entry);
				TraceFmt("bot: stepping into %s", StandingQuestName(questId));
				return true;
			}
			continue;
		}
		if (PathTo(player, entry, false)) {
			NoteOrder("quest", entry);
			return true;
		}
	}
	return false;
}

/**
 * @brief Lazarus in the Vile Betrayer (SL_VILEBETRAYER): the two vileness books first, then
 * the audience at (35,46), then the fight pass owns him.
 *
 * Engine script (LazarusAi): with both books read from their magic circles he turns to the
 * hero standing on exactly (35,46); the greeting plays, the chamber wall opens (_qvar1 = 6)
 * and he attacks. The book reads teleport the hero across the hall (phasing missiles), so
 * each read starts with a fresh walk. At _qvar1 >= 6 the way is open and he is hostile, so
 * the errand steps aside for the combat pass; the kill (CheckQuestKill) leaves the red
 * portal at (35,32) that the tick's set-level block walks the hero onto.
 */
bool LazarusErrand(Player &player)
{
	auto &betrayer = Quests[Q_BETRAYER];
	if (!setlevel || setlvlnum != SL_VILEBETRAYER || betrayer._qactive == QUEST_DONE)
		return false;
	const Point self = player.position.tile;
	if (betrayer._qvar1 >= 6)
		return false;   // the way is open and he is hostile: the fight pass owns him now

	if (betrayer._qvar1 < 4) {
		// The books: operate each from the magic circle south-west of it (the engine only
		// counts the read from the circle). A book whose selection region is gone is read.
		static const Point bookTiles[] = { { 26, 45 }, { 45, 46 } };
		for (const Point bookTile : bookTiles) {
			int bookIndex = -1;
			for (int i = 0; i < MAXOBJECTS; i++) {
				const Object &object = Objects[i];
				if (!object._oDelFlag && object.position == bookTile && object.canInteractWith()) {
					bookIndex = i;
					break;
				}
			}
			if (bookIndex < 0)
				continue;   // already read (or not spawned in this world)
			const Point circle = bookTile + Direction::SouthWest;
			if (self == circle) {
				if (!IsBusy(player)) {
					std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
					player.destAction = ACTION_OPERATE;
					player.destParam1 = bookIndex;
					player.destParam2 = 0;
					NoteOrder("quest", bookTile);
					TraceFmt("bot: reading the Book of Vileness at (%d,%d) from the circle", bookTile.x, bookTile.y);
				}
				return true;
			}
			if (PathTo(player, circle, false)) {
				NoteOrder("quest", circle);
				return true;
			}
			return false;   // the circle cannot be reached (yet): let the tick move on
		}
	}

	if (UseMultiplayerQuests()) {
		// Multiplayer: the audience alone changes nothing (LazarusAi only starts the talk);
		// he must be talked to like any unique, which flips him hostile with _qvar1 = 6.
		const Monster *lazarus = FindUniqueMonster(UniqueMonsterType::Lazarus);
		if (lazarus != nullptr && (lazarus->hitPoints >> 6) > 0) {
			const int index = static_cast<int>(lazarus - Monsters);
			if (activeMonsterFlag[index]) {
				const Point tile = lazarus->position.tile;
				if (self.WalkingDistance(tile) <= 1) {
					if (!IsBusy(player)) {
						std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
						player.destAction = ACTION_ATTACKMON;
						player.destParam1 = index;
						player.destParam2 = 0;
						NoteOrder("talk", tile);
						Trace("bot: confronting Lazarus");
					}
					return true;
				}
				if (PathTo(player, tile, true)) {
					NoteOrder("quest", tile);
					return true;
				}
				return false;
			}
		}
		return false;
	}

	// Single player: hold the audience. LazarusAi needs the hero visible on exactly (35,46);
	// issuing any order would break the greeting, so standing there IS the errand. If the
	// script never fires, the set-level block's long-stay fallback portals the hero home.
	const Point audience { 35, 46 };
	if (self == audience)
		return true;
	if (PathTo(player, audience, false)) {
		NoteOrder("quest", audience);
		Trace("bot: taking the marked stand before Lazarus");
		return true;
	}
	return false;
}

bool ChamberOfBoneErrand(Player &player, Point self)
{
	if (!Quests[Q_SCHAMB].IsAvailable())
		return false;
	if (setlevel) {
		// Inside a side area the tick's set-level block owns the exit (it waits until the room is
		// quiet); this errand must not drag the hero out of a chamber that still has monsters in
		// it, which is exactly what the old copy of that logic did.
		return false;
	}
	if (setlevel || currlevel != Quests[Q_SCHAMB]._qlevel)
		return false;
	if (Quests[Q_SCHAMB]._qactive == QUEST_NOTAVAIL || Quests[Q_SCHAMB]._qslvl == 0)
		return false;
	// A chamber whose book is already read is still worth one visit: the monsters and the loot
	// inside are as real as anywhere else. Only the "once per run" guard stays, because a second
	// entry is what used to make the in-out ping-pong.
	// Once per run: the engine puts the hero back next to the entrance on the way out, and a
	// second visit only repeated the in-out ping-pong.
	if (chamberVisited)
		return false;
	const Point entry = Quests[Q_SCHAMB].position;
	// The engine only enters the chamber when the hero stands on that exact tile (quests.cpp
	// checks the position and starts the set level). If the tile is also listed as an ordinary
	// stair, the quest position belongs to a different world and stepping there teleports the
	// hero to another floor instead - which is exactly what happened once.
	for (int i = 0; i < numtrigs; i++) {
		if (trigs[i].position == entry) {
			static bool reported = false;
			if (!reported) {
				reported = true;
				TraceFmt("bot: the chamber entrance (%d,%d) is a %d trigger, not the chamber; leaving it", entry.x, entry.y, static_cast<int>(trigs[i]._tmsg));
			}
			return false;
		}
	}
	if (self == entry)
		return false;               // standing on it: the engine changes level on its own
	if (self.WalkingDistance(entry) <= 1) {
		const Direction dir = GetDirection(self, entry);
		if (dir != Direction::NoDirection) {
			BeginStep(player, dir);
			NoteOrder("quest", entry);
			Trace("bot: stepping into the Chamber of Bone");
			chamberVisited = true;
			return true;
		}
	}
	if (PathTo(player, entry, false)) {
		NoteOrder("quest", entry);
		// Deliberately NOT marked as visited here: a planned route is not an entry. Marking it on the
		// commit meant one failed walk (the tile was unreachable, 2335 tiles of search found no way)
		// closed the Chamber of Bone for the whole run - and the level reset then wrote the entrance
		// off as blocked, so the bot walked past the quest stairs for ever. The flag is set inside the
		// chamber instead (SetChamberVisited from the set-level block).
		return true;
	}
	return false;
}

/** @brief Cast a town portal in front of the hero, if a scroll is at hand. */
bool OpenTownPortal(Player &player)
{
	Point target = player.position.future + Displacement(player._pdir);
	if (!InDungeonBounds(target))
		target = player.position.tile;
	return CastScrollAt(player, SpellID::TownPortal, target);
}

} // namespace devilution::bot
