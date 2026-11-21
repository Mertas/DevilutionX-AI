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
#include "quests.h"

#include "bot/pickup.h"

#include "bot/town.h"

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

namespace {

/** @brief Hidden file that mirrors an engine save slot, nullptr when the slot is not ours. */
const char *ServiceSaveName(int slot)
{
	switch (slot) {
	case ArmedSaveSlot:
		return "bot-armed.sv";
	case BackupSaveSlot:
		return "bot-backup.sv";
	case RestoreSaveSlot:
		return "bot-restore.sv";
	default:
		return nullptr;
	}
}

std::string SlotSavePath(int slot)
{
	return StrCat(paths::PrefPath(), "single_", slot, ".sv");
}

std::string ServiceSavePath(int slot)
{
	return StrCat(paths::PrefPath(), ServiceSaveName(slot));
}

bool CopyFileContents(const std::string &from, const std::string &to)
{
	std::ifstream in(from, std::ios::binary);
	if (!in)
		return false;
	const std::vector<char> bytes { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
	in.close();
	std::ofstream out(to, std::ios::binary | std::ios::trunc);
	if (!out)
		return false;
	out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	return out.good();
}

} // namespace

/** @brief Move the engine-written single_N.sv out of the hero slots after a checkpoint save. */
void HideServiceSave(int slot)
{
	if (ServiceSaveName(slot) == nullptr)
		return;
	const std::string hidden = ServiceSavePath(slot);
	std::remove(hidden.c_str());
	std::rename(SlotSavePath(slot).c_str(), hidden.c_str());
}

/** @brief Put the hidden copy in place as single_N.sv so OpenSaveArchive() can read it. */
bool ShowServiceSave(int slot)
{
	if (ServiceSaveName(slot) == nullptr)
		return false;
	std::remove(SlotSavePath(slot).c_str());
	return CopyFileContents(ServiceSavePath(slot), SlotSavePath(slot));
}

/** @brief Remove the temporary single_N.sv once the engine has read it. */
void DropServiceSaveCopy(int slot)
{
	if (ServiceSaveName(slot) == nullptr)
		return;
	std::remove(SlotSavePath(slot).c_str());
}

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
		HideServiceSave(ArmedSaveSlot);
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

/** @brief Order the walk back up to town. The hero climbs the stairs herself. */
void GoTown(Player &player, const char *why)
{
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
	if (currlevel >= 2 && ticks - lastPortalTick > 600 && OpenTownPortal(player)) {
		lastPortalTick = ticks;
		Trace("bot: opening a town portal");
	}
}

/** @brief Watchdog a level change the engine never serviced: the hero would stay off the active level forever. */
bool CheckPendingLevelChange(Player *player)
{
	if (player->_pmode == PM_NEWLVL || !player->isOnActiveLevel()) {
		if (stallNewLvlHeartbeat == 0) {
			stallNewLvlHeartbeat = heartbeat;
		} else if (heartbeat - stallNewLvlHeartbeat > NewLvlGrace) {
			stallNewLvlHeartbeat = 0;
			Trace("bot: level change never landed, reloading the last save");
			player->_pmode = PM_STAND;
			player->Stop();
			player->destAction = ACTION_NONE;
			player->setLevel(currlevel);
			if (gbValidSaveFile) {
				gamemenu_load_game(false);
			} else {
				StartFreshGame(*player);
			}
		}
		return true;
	}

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
	player._pMana = player._pMaxMana;
	player._pManaBase = player._pMaxManaBase;
	player._pInvincible = false;
	player._pBlockFlag = true;
	player._pmode = PM_STAND;
	player.Stop();
	player.destAction = ACTION_NONE;
	MyPlayerIsDead = false;
	deathStreak = 0;
	deathLevel = -1;
	if (currlevel != 0) {
		Trace("bot: back to town for a restock after the death streak");
		StartNewLvl(player, WM_DIABRTNLVL, 0);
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
	return;
}

/** @brief Per-floor bookkeeping: forget the last floor, keep the stairs, reset the town errands. */
void HandleLevelChange(Player *player, Point self)
{
	// Level bookkeeping must run even while a step animates: the old counters only
	// advanced on idle frames, so the level timer never expired and the bot never
	// took the stairs down.
	if (currlevel != lastLevel) {
		char line[160];
		std::snprintf(line, sizeof(line), "bot: level %d -> %d, bot state reset (last order: %s, wantTown=%d wantDescend=%d)", lastLevel, currlevel, lastOrderWhy, wantTown ? 1 : 0, wantDescend ? 1 : 0);
		Trace(line);
		// A floor change nobody ordered means the engine moved the hero: the only thing that
		// does that in single player is a town portal he stepped on. It is logged loudly
		// because it silently undoes an entire sweep.
		if (lastLevel >= 0 && !wantTown && !wantDescend)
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
		if (NormalMode() && currlevel >= TargetDungeonLevel && !goalReached) {
			goalReached = true;
			TraceFmt("bot: GOAL reached: entered level %d (target %d), the way down is closed from here", currlevel, TargetDungeonLevel);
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
bool QuestFloorErrand(Player &player, Point self)
{
	if (Quests[Q_LTBANNER].IsAvailable() && Quests[Q_LTBANNER]._qvar1 < 2) {
		const Monster *snotspill = FindUniqueMonster(UniqueMonsterType::SnotSpill);
		if (snotspill != nullptr && (snotspill->hitPoints >> 6) > 0) {
			const int index = static_cast<int>(snotspill - Monsters);
			if (activeMonsterFlag[index]) {
				const Point tile = snotspill->position.tile;
				if (self.WalkingDistance(tile) <= 1) {
					std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
					player.destAction = ACTION_ATTACKMON;
					player.destParam1 = index;
					player.destParam2 = 0;
					NoteOrder("talk", tile);
					TraceFmt("bot: asking Snotspill about the tavern sign");
					return true;
				}
				if (PathTo(player, tile, true)) {
					NoteOrder("quest", tile);
					return true;
				}
			}
		}
	}
	// Gharbad the Weak: he hands over one item per conversation and only advances his script
	// while the hero is out of his sight, so the errand talks, steps away and comes back. After
	// the last item he turns hostile and the ordinary combat code finishes him.
	if (Quests[Q_GARBUD].IsAvailable() && Quests[Q_GARBUD]._qvar1 < QS_GHARBAD_ATTACKING) {
		const Monster *garbad = FindUniqueMonster(UniqueMonsterType::Garbud);
		if (garbad != nullptr && (garbad->hitPoints >> 6) > 0) {
			const int index = static_cast<int>(garbad - Monsters);
			if (activeMonsterFlag[index]) {
				const Point tile = garbad->position.tile;
				static int awayUntil = 0;
				if (ticks < awayUntil) {
					// He only continues his script while the hero is out of his sight: step away.
					if (!IsBusy(player))
						StepAway(player, tile);
					return true;
				}
				if (self.WalkingDistance(tile) <= 1) {
					if (!IsBusy(player)) {
						std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
						player.destAction = ACTION_ATTACKMON;
						player.destParam1 = index;
						player.destParam2 = 0;
						NoteOrder("talk", tile);
						Trace("bot: talking to Gharbad the Weak");
						awayUntil = ticks + 240;   // step away so he can continue his story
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
 * @brief The Chamber of Bone (Q_SCHAMB): walk into the entrance on floor 6, read the books
 * inside and come back out.
 *
 * On floor 6 every "back to the previous level" stair tile is ordinary except one: the tile at
 * Quests[Q_SCHAMB].position, which the level generator turns into the way into the set level
 * SL_BONECHAMB (InitL2Triggers). Inside, the two books are operated like chests (added to the
 * lootable list) and the up-stairs lead back to floor 6.
 */
void MarkChamberVisited()
{
	chamberVisited = true;
}

void RestoreNewGameHero(Player &player)
{
	// A brand new game starts with a level-1 hero. The launcher copies the real character into
	// the restore slot, so a "New Game" from the menu can be played with the hero the bot has
	// been levelling: fresh world, the same character. A loaded save (level above 1) is left
	// exactly as the engine read it.
	// Checked every tick, not once: play.cmd may first load the saved hero (level above 1, so
	// nothing to do) and the player starts a New Game from the menu afterwards - latching on the
	// first tick meant that new game never got the hero. The copy is consumed by the restore, so
	// this fires exactly once per launch.
	if (player.getCharacterLevel() > 1)
		return;
	if (!ShowServiceSave(RestoreSaveSlot))
		return;
	Trace("bot: new game, restoring the saved hero into it");
	RestoreHeroFromSave(player);
}

bool ChamberOfBoneErrand(Player &player, Point self)
{
	if (!Quests[Q_SCHAMB].IsAvailable())
		return false;
	if (setlevel && setlvlnum == SL_BONECHAMB) {
		// Inside: the sweep reads the books. Once the quest is closed, take the way back up.
		if (Quests[Q_SCHAMB]._qactive != QUEST_DONE)
			return false;
		static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
		Point stair {};
		if (!FindStair(player, upMessages, 2, stair))
			return false;
		if (self.WalkingDistance(stair) <= 1) {
			const Direction dir = GetDirection(self, stair);
			if (dir != Direction::NoDirection) {
				BeginStep(player, dir);
				NoteOrder("quest", stair);
				return true;
			}
		}
		if (PathTo(player, stair, false)) {
			NoteOrder("quest", stair);
			return true;
		}
		return false;
	}
	if (setlevel || currlevel != Quests[Q_SCHAMB]._qlevel)
		return false;
	if (Quests[Q_SCHAMB]._qactive == QUEST_DONE || Quests[Q_SCHAMB]._qactive == QUEST_NOTAVAIL || Quests[Q_SCHAMB]._qslvl == 0)
		return false;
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
		// Committed: the route ends on the entrance tile, and the engine enters on arrival.
		// Marking it here is what stops the second visit - the previous version only marked the
		// one-step case, so a routed entry left the flag false and the errand came back.
		chamberVisited = true;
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

/**
 * @brief Put the saved hero back into a freshly built new game.
 *
 * Reloading the checkpoint after a death walks the same hero into the same trap, and the same
 * death repeats for ever. The launcher therefore starts a new game (fresh world) with the hero
 * file copied to slot RestoreSaveSlot, and this swaps that character into the new game: same
 * level, stats, pack and gold, but new monsters and a rebuilt dungeon.
 */
void RestoreHeroFromSave(Player &player)
{
	if (!ShowServiceSave(RestoreSaveSlot) || !OpenSaveArchive(RestoreSaveSlot)) {
		DropServiceSaveCopy(RestoreSaveSlot);
		Trace("bot: restore hero: no saved hero copy, keeping the new hero");
		return;
	}
	// The new world decides where the hero stands and what floor she is on; only the character
	// data comes from the save.
	const Point position = player.position.tile;
	const Point future = player.position.future;
	const uint8_t plrlevel = player.plrlevel;
	const bool hadSave = gbValidSaveFile;
	// LoadHeroItems() (inside the call) opens the global save slot, not the one passed in:
	// point it at the copy so the worn gear and the pack come back with the hero.
	const uint32_t previousSaveNumber = gSaveNumber;
	gSaveNumber = RestoreSaveSlot;
	pfile_read_player_from_save(RestoreSaveSlot, player);
	// A hero who died is stripped of the worn pieces before the death save is written: the
	// previous session's save still has them, so an empty body is worth a fallback - but only
	// when the backup is not a weaker character. The levels matter more than the gear.
	if (IsUnarmed(player) && ShowServiceSave(ArmedSaveSlot) && OpenSaveArchive(ArmedSaveSlot)) {
		static Player armed {};
		const uint32_t previous = gSaveNumber;
		gSaveNumber = ArmedSaveSlot;
		pfile_read_player_from_save(ArmedSaveSlot, armed);
		gSaveNumber = previous;
		int armedWorn = 0;
		for (const Item &piece : armed.InvBody)
			armedWorn += piece.isEmpty() ? 0 : 1;
		int playerWorn = 0;
		for (const Item &piece : player.InvBody)
			playerWorn += piece.isEmpty() ? 0 : 1;
		if (!IsUnarmed(armed) && armedWorn > playerWorn && armed.getCharacterLevel() >= player.getCharacterLevel() && (armed._pHitPoints >> 6) > 0) {
			TraceFmt("bot: the death save has no gear, taking the armed copy (level %d)", armed.getCharacterLevel());
			gSaveNumber = ArmedSaveSlot;
			pfile_read_player_from_save(ArmedSaveSlot, player);
			gSaveNumber = previous;
		}
	}
	if (IsUnarmed(player) && ShowServiceSave(BackupSaveSlot) && OpenSaveArchive(BackupSaveSlot)) {
		static Player backup {};
		gSaveNumber = BackupSaveSlot;
		pfile_read_player_from_save(BackupSaveSlot, backup);
		if (backup.getCharacterLevel() >= player.getCharacterLevel() && (backup._pHitPoints >> 6) > 0) {
			Trace("bot: the death save has no gear, taking the backup save instead");
			pfile_read_player_from_save(BackupSaveSlot, player);
		} else {
			Trace("bot: the death save has no gear, but the backup is weaker; keeping this hero");
		}
	}
	gSaveNumber = previousSaveNumber;
	gbValidSaveFile = hadSave;
	DropServiceSaveCopy(RestoreSaveSlot);
	DropServiceSaveCopy(ArmedSaveSlot);
	DropServiceSaveCopy(BackupSaveSlot);
	{
		int worn = 0;
		for (const Item &item : player.InvBody)
			worn += item.isEmpty() ? 0 : 1;
		int pack = 0;
		for (int i = 0; i < player._pNumInv; i++)
			pack += player.InvList[i].isEmpty() ? 0 : 1;
		int belt = 0;
		for (const Item &item : player.SpdList)
			belt += item.isEmpty() ? 0 : 1;
		TraceFmt("bot: restore read slot %d: worn %d, pack %d, belt %d, gold %d", static_cast<int>(RestoreSaveSlot), worn, pack, belt, player._pGold);
	}
	// UnPackPlayer() ran InitPlayer() while the player still carried the *saved* level, so the
	// engine skipped the animation, light and walk setup (it only runs for a player who is on
	// the active level). Without it the hero stands at the spawn and every step is refused.
	// Put the new world's placement back first, then let the engine initialise her properly.
	player.position.tile = position;
	player.position.future = future;
	player.plrlevel = plrlevel;
	// Keep the character's quest progress: the visited-floor flags are what quests like
	// Ogden's sign are gated on in the engine, and clearing them here meant a hero restored
	// after death could never hand in a quest again (Ogden simply refused to discuss it).
	std::array<bool, NUMLEVELS> visitedLevels {};
	std::array<bool, NUMLEVELS> visitedSetLevels {};
	std::copy(std::begin(player._pLvlVisited), std::end(player._pLvlVisited), visitedLevels.begin());
	std::copy(std::begin(player._pSLvlVisited), std::end(player._pSLvlVisited), visitedSetLevels.begin());
	for (bool &visited : player._pLvlVisited)
		visited = false;
	for (bool &visited : player._pSLvlVisited)
		visited = false;
	InitPlayer(player, true);
	std::copy(visitedLevels.begin(), visitedLevels.end(), std::begin(player._pLvlVisited));
	std::copy(visitedSetLevels.begin(), visitedSetLevels.end(), std::begin(player._pSLvlVisited));
	// UnPackPlayer() starts from a blank player, so plractive is false: ProcessPlayers() then
	// skips the hero entirely, her animation never ticks and every walk order is ignored -
	// the "stands at the spawn and does not move" state. A real player is always active.
	player.plractive = true;
	player._pLvlChanging = false;
	player.pLvlLoad = 0;
	CalcPlrInv(player, true);
	SetPlrAnims(player);
	NewPlrAnim(player, player_graphic::Stand, player._pdir);
	SetPlayerHitPoints(player, player._pMaxHP);
	player._pMana = player._pMaxMana;
	player._pManaBase = player._pMaxManaBase;
	TraceFmt("bot: restored the saved hero into the new game (class %d, level %d, hp %d/%d, gold %d)",
	    static_cast<int>(player._pClass), player.getCharacterLevel(), player._pHitPoints, player._pMaxHP, player._pGold);
	// The town was built for the throwaway level-1 hero the new game creates, so Griswold's
	// racks and the rest of the shelf hold level-1 stock. Rebuild them for the character that
	// actually woke up: a level-16 hero could otherwise buy nothing but starter gear.
	if (leveltype == DTYPE_TOWN)
		SetupTownStores();
}

} // namespace devilution::bot
