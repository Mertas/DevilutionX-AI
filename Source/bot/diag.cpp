/**
 * @file bot/diag.cpp
 *
 * Implementation of the diagnostics.
 */
#include "bot/diag.h"

#include "qol/stash.h"

#include "bot/town.h"

#include "bot/shops.h"

#include "levels/trigs.h"

#include "automap.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "bot/combat.h"
#include "bot/doors.h"
#include "bot/explore.h"
#include "bot/items.h"
#include "bot/level.h"
#include "bot/loot.h"
#include "bot/monsters.h"
#include "bot/move.h"
#include "bot/nav.h"
#include "bot/objects.h"
#include "bot/pickup.h"
#include "bot/rooms.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "engine/path.h"
#include "objects.h"

#include "cursor.h"
#include "gamemenu.h"
#include "gmenu.h"
#include "inv.h"
#include "minitext.h"
#include "quests.h"
#include "levels/setmaps.h"

namespace devilution::bot {

void DumpAutomap(const Player &player)
{
	const char *path = std::getenv("DEVX_BOT_MAP");
	if (path == nullptr || path[0] == '\0')
		return;

	std::array<std::array<char, DMAXX + 1>, DMAXY> grid {};
	for (int my = 0; my < DMAXY; my++) {
		for (int mx = 0; mx < DMAXX; mx++) {
			if (AutomapView[mx][my] == MAP_EXP_NONE) {
				grid[my][mx] = ' ';
				continue;
			}
			const Point world { mx * 2 + 16, my * 2 + 16 };
			grid[my][mx] = IsTileSolid(world) ? '#' : '.';
		}
		grid[my][DMAXX] = '\0';
	}
	const auto put = [&](Point world, char mark) {
		const Point map { (world.x - 16) / 2, (world.y - 16) / 2 };
		if (map.x >= 0 && map.x < DMAXX && map.y >= 0 && map.y < DMAXY)
			grid[map.y][map.x] = mark;
	};

	put(player.position.tile, '@');
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (!activeMonsterFlag[i] || IsMonsterDead(Monsters[i]))
			continue;
		put(Monsters[i].position.tile, 'M');
	}
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag)
			continue;
		if (object.isDoor()) {
			if (object._oVar4 == DoorClosed)
				put(object.position, 'D');
			continue;
		}
		if (IsLootableObject(object))
			put(object.position, 'C');
		else if (object.IsBreakable() && object._oSolidFlag)
			put(object.position, 'B');
	}
	for (int i = 0; i < MAXITEMS; i++) {
		if (!Items[i].isEmpty())
			put(Items[i].position, '$');
	}
	for (int i = 0; i < numtrigs; i++) {
		const Point at = trigs[i].position;
		if (trigs[i]._tmsg == WM_DIABNEXTLVL)
			put(at, 'S');
		else if (trigs[i]._tmsg == WM_DIABPREVLVL || trigs[i]._tmsg == WM_DIABRTNLVL)
			put(at, 'U');
	}

	if (FILE *file = std::fopen(path, "w")) {
		std::fprintf(file, "level %d player (%d,%d) view (%d,%d) cov %d\n", currlevel, player.position.tile.x, player.position.tile.y, ViewPosition.x, ViewPosition.y, VisitedTiles());
		for (int my = 0; my < DMAXY; my++)
			std::fprintf(file, "%s\n", grid[my].data());
		std::fprintf(file, "legend: @ player M monster C container B breakable D closed door S stairs down U stairs up $ item # wall . explored ' ' unseen\n");
		std::fclose(file);
	}
}

/** @brief Heartbeat: proves Tick() still runs and shows why the bot may look idle. */
void TraceHeartbeat(const Player &player)
{
	if (heartbeat % 200 != 0)
		return;
	char line[512];
	std::snprintf(line, sizeof(line),
	    "bot: hb=%d tick=%d self=(%d,%d) level=%d plrlevel=%d active=%d plractive=%d pmode=%d act=%d walk0=%d frame=%d/%d tpf=%d tc=%d tmp=(%d,%d) fut=(%d,%d) hp=%d steps=%d refused=%d attacks=%d descents=%d lvlT=%d quiet=%d cov=%d phase=%s why=%s",
	    heartbeat, ticks, player.position.tile.x, player.position.tile.y, currlevel, player.plrlevel,
	    player.isOnActiveLevel() ? 1 : 0, player.plractive ? 1 : 0, static_cast<int>(player._pmode), static_cast<int>(player.destAction),
	    static_cast<int>(player.walkpath[0]), player.AnimInfo.currentFrame, player.AnimInfo.numberOfFrames,
	    static_cast<int>(player.AnimInfo.ticksPerFrame), player.AnimInfo.tickCounterOfCurrentFrame,
	    player.position.temp.x, player.position.temp.y, player.position.future.x, player.position.future.y,
	    player._pHitPoints, stepsTaken, stepsRefused, attacksMade, descents,
	    levelTicks, quietTicks, VisitedTiles(), FloorPhaseName(floorPhase), lastOrderWhy);
	Trace(line);
	{
		const Item &lh = player.InvBody[INVLOC_HAND_LEFT];
		const Item &rh = player.InvBody[INVLOC_HAND_RIGHT];
		char gear[256];
		std::snprintf(gear, sizeof(gear),
		    "bot: dmg=%d-%d cls=%d L[type=%d dmg=%d-%d pl=%d flag=%d] R[type=%d dmg=%d-%d pl=%d flag=%d]",
		    player._pIMinDam, player._pIMaxDam, static_cast<int>(player._pClass),
		    static_cast<int>(lh._itype), lh._iMinDam, lh._iMaxDam, lh._iPLDam, lh._iStatFlag ? 1 : 0,
		    static_cast<int>(rh._itype), rh._iMinDam, rh._iMaxDam, rh._iPLDam, rh._iStatFlag ? 1 : 0);
		// Only a change is news. This used to print on every heartbeat and took a third of the
		// panel log with the same line over and over, pushing out the orders and verdicts that
		// the copy is opened for.
		static char lastGear[256] = "";
		if (std::strcmp(lastGear, gear) != 0) {
			std::snprintf(lastGear, sizeof(lastGear), "%s", gear);
			Trace(gear);
		}
	}
}

/**
 * @brief What the hero sees and understands right now, in one trace line.
 *
 * Distance is the bot's stand-in for sight: anything within 12 tiles is "near". Monsters are
 * marked hunting/reachable, objects are counted by kind, and the stair positions show whether
 * the floor even has a way in and out. Deaths and locked corridors are diagnosed from these
 * lines, so the numbers must be the same ones the planner uses.
 */
void TracePerception(const Player &player)
{
	const Point self = player.position.tile;
	int alive = 0;
	int near = 0;
	int hunting = 0;
	int nearReachable = 0;
	int nearest = -1;
	int nearestDistance = 1 << 20;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		const Monster &monster = Monsters[i];
		if (!activeMonsterFlag[i] || IsMonsterDead(monster))
			continue;
		alive++;
		const int distance = self.WalkingDistance(monster.position.tile);
		if (distance <= 12) {
			near++;
			if (monster.goal == MonsterGoal::Attack && monster.enemy == MyPlayerId)
				hunting++;
			if (WalkReachable(player, monster.position.tile))
				nearReachable++;
		}
		if (distance < nearestDistance) {
			nearestDistance = distance;
			nearest = i;
		}
	}
	int chests = 0;
	int sarcophagi = 0;
	int bookcases = 0;
	int stands = 0;
	int racks = 0;
	int bodies = 0;
	int barrels = 0;
	int closedDoors = 0;
	Point nearestWork { -1, -1 };
	int nearestWorkDistance = 1 << 20;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag)
			continue;
		if (object.isDoor()) {
			if (object._oVar4 == DoorClosed)
				closedDoors++;
			continue;
		}
		if (object.IsBreakable() && object._oSolidFlag)
			barrels++;
		if (!IsLootableObject(object))
			continue;
		switch (object._otype) {
		case OBJ_CHEST1:
		case OBJ_CHEST2:
		case OBJ_CHEST3:
		case OBJ_TCHEST1:
		case OBJ_TCHEST2:
		case OBJ_TCHEST3:
		case OBJ_SIGNCHEST:
			chests++;
			break;
		case OBJ_SARC:
		case OBJ_L5SARC:
			sarcophagi++;
			break;
		case OBJ_BOOKCASEL:
		case OBJ_BOOKCASER:
			bookcases++;
			break;
		case OBJ_ARMORSTAND:
		case OBJ_WARARMOR:
			stands++;
			break;
		case OBJ_WEAPRACK:
		case OBJ_WEAPONRACK:
		case OBJ_WARWEAP:
			racks++;
			break;
		default:
			bodies++;
			break;
		}
		const int distance = self.WalkingDistance(object.position);
		if (distance < nearestWorkDistance) {
			nearestWorkDistance = distance;
			nearestWork = object.position;
		}
	}
	// Loose piles are what lies on the FLOOR. Items[] also holds the hero's pack, belt and worn
	// gear, so the old count read 93 "loose" on a floor with a dozen piles and sent runs looking
	// for a hoard that was in her own backpack. Only what the map grid points at counts.
	int loose = 0;
	for (int i = 0; i < MAXITEMS; i++) {
		const Item &item = Items[i];
		if (item.isEmpty())
			continue;
		if (item.position.x < 0 || item.position.x >= MAXDUNX || item.position.y < 0 || item.position.y >= MAXDUNY)
			continue;
		if (dItem[item.position.x][item.position.y] != i + 1)
			continue;
		loose++;
	}
	static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
	static const int downMessages[] = { WM_DIABNEXTLVL };
	Point up {};
	Point down {};
	const bool hasUp = FindStair(player, upMessages, 2, up);
	const bool hasDown = FindStair(player, downMessages, 1, down);
	char monsterName[64] = "-";
	if (nearest >= 0) {
		const std::string_view name = Monsters[nearest].name();
		std::snprintf(monsterName, sizeof(monsterName), "%.*s", static_cast<int>(name.size()), name.data());
	}
	TraceFmt("bot: see L%d at (%d,%d) hp=%d/%d mana=%d gold=%d xp=%u stash=%d cells=%d pots=%d tps=%d | monsters=%d alive, %d near (hunting %d, reachable %d), closest %s #%d d=%d | work: chests=%d sarcophagi=%d bookcases=%d stands=%d racks=%d bodies=%d barrels=%d doors=%d loose=%d nearest=(%d,%d) d=%d | stairs up=%d(%d,%d) down=%d(%d,%d) | cov=%d visited=%d goal=%d reached=%d",
	    currlevel, self.x, self.y, player._pHitPoints, player._pMaxHP, player._pMana, player._pGold, player._pExperience, Stash.gold,
	    FreeInventoryCells(player), CountBeltPotions(player), CountPortalScrolls(player),
	    alive, near, hunting, nearReachable, monsterName, nearest, nearest >= 0 ? nearestDistance : -1,
	    chests, sarcophagi, bookcases, stands, racks, bodies, barrels, closedDoors, loose,
	    nearestWork.x, nearestWork.y, nearestWorkDistance < (1 << 20) ? nearestWorkDistance : -1,
	    hasUp ? 1 : 0, up.x, up.y, hasDown ? 1 : 0, down.x, down.y,
	    lastCoveredTiles, VisitedTiles(), BotTargetLevel(), goalReached ? 1 : 0);
}

/**
 * @brief What the planner still considers worth doing, and what it has written off.
 *
 * This is the "understanding" line: every field is produced by the same search the action
 * code uses, so a disagreement between the trace and the movement points straight at the
 * function that lies.
 */
void TraceWork(const Player &player)
{
	Point frontier {};
	Point loot {};
	Point stand {};
	Point barrel {};
	Point door {};
	const bool hasFrontier = FindExplorationTarget(player, player.position.tile, frontier);
	const bool hasLoot = FindLootableObject(player, LootReachAll, loot, stand);
	const bool hasBarrel = FindBarrelToSmash(player, LootReachAll, barrel);
	const bool hasDoor = FindClosedDoor(player, door, stand);
	int ignoredCount = 0;
	int ignoredFirst = -1;
	int ignoredUntil = 0;
	for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
		if (!IsMonsterIgnored(i))
			continue;
		if (ignoredCount == 0) {
			ignoredFirst = i;
			ignoredUntil = monsterIgnoreUntil[i];
		}
		ignoredCount++;
	}
	TraceFmt("bot: think work: frontier=%d(%d,%d) loot=%d(%d,%d) barrel=%d(%d,%d) door=%d(%d,%d) | ignoredMonsters=%d (first %d until %d) doorIgnored=(%d,%d) until=%d | wantTown=%d wantDescend=%d order=%s at (%d,%d) why=%s",
	    hasFrontier ? 1 : 0, frontier.x, frontier.y,
	    hasLoot ? 1 : 0, loot.x, loot.y,
	    hasBarrel ? 1 : 0, barrel.x, barrel.y,
	    hasDoor ? 1 : 0, door.x, door.y,
	    ignoredCount, ignoredFirst, ignoredUntil, doorIgnored.x, doorIgnored.y, doorIgnoreUntil,
	    wantTown ? 1 : 0, wantDescend ? 1 : 0, orderKind, orderAt.x, orderAt.y, lastOrderWhy);
}

void TraceState(const Player &player, int monsterIndex)
{
	char line[280];
	const Point self = player.position.tile;
	const Point foe = monsterIndex >= 0 ? Point(Monsters[monsterIndex].position.future) : Point { 0, 0 };
	std::snprintf(line, sizeof(line),
	    "bot: tick=%d level=%d hp=%d/%d self=(%d,%d) fut=(%d,%d) pmode=%d walk0=%d act=%d dir=%d monster=%d at (%d,%d) dist=%d steps=%d refused=%d attacks=%d hits=%d air=%d descents=%d quiet=%d order=%s at (%d,%d) casts=%d chase=%d lastCombat=%d ago",
	    ticks, currlevel, player._pHitPoints, player._pMaxHP, self.x, self.y, player.position.future.x, player.position.future.y,
	    static_cast<int>(player._pmode), static_cast<int>(player.walkpath[0]), static_cast<int>(player.destAction),
	    static_cast<int>(wanderDir), monsterIndex, foe.x, foe.y, monsterIndex >= 0 ? self.WalkingDistance(foe) : -1,
	    stepsTaken, stepsRefused, attacksMade, swingsLanded, swingsIntoAir, descents, quietTicks,
	    orderKind, orderAt.x, orderAt.y, spellsCast, chaseTarget,
	    lastCombatTick >= 0 ? ticks - lastCombatTick : -1);
	Trace(line);
}

/** @brief Write the final demo summary and ask the game loop to quit. */
void FinishDemo(const char *reason)
{
	char line[256];
	std::snprintf(line, sizeof(line),
	    "bot: demo finished (%s): level=%d descents=%d steps=%d refused=%d attacks=%d ticks=%d",
	    reason, currlevel, descents, stepsTaken, stepsRefused, attacksMade, ticks);
	Trace(line);
	demoFinished = true;
	// This MinGW build segfaults in the CRT static destructors on the way out
	// (free inside _initterm_e, exit code 139), so leave the process directly:
	// the summary is on disk and nothing in the demo needs the teardown.
	std::fflush(nullptr);
	std::_Exit(0);
}

std::string DiagnosticsReport()
{
	// A full snapshot for the "Copy last 300" button: everything a diagnosis needs when the log
	// alone does not explain a behaviour - level identity, quest variables, flags, stairs, the
	// object counts, the bot's own state and the cursor/menus. Multi-line "key: value" so it can be
	// pasted as-is.
	std::string out;
	auto add = [&out](const char *format, auto... args) {
		char line[512];
		std::snprintf(line, sizeof(line), format, args...);
		out += line;
		out += '\n';
	};
	add("=== bot diagnostics ===");
	add("tick=%d heartbeat=%d enabled=%d paused=%d menu=%d qtext=%d", ticks, heartbeat, IsEnabled() ? 1 : 0,
	    PauseMode, gmenu_is_active() ? 1 : 0, qtextflag ? 1 : 0);
	add("teleports=%d (tile jumps landed without a walk animation)", teleports);
	add("level=%d setlevel=%d setlvlnum=%d leveltype=%d", currlevel, setlevel ? 1 : 0, static_cast<int>(setlvlnum), static_cast<int>(leveltype));
	const Player *player = MyPlayer;
	if (player != nullptr) {
		add("player: tile=(%d,%d) fut=(%d,%d) temp=(%d,%d) pmode=%d dir=%d destAction=%d p1=%d p2=%d",
		    player->position.tile.x, player->position.tile.y, player->position.future.x, player->position.future.y,
		    player->position.temp.x, player->position.temp.y, static_cast<int>(player->_pmode), static_cast<int>(player->_pdir),
		    static_cast<int>(player->destAction), player->destParam1, player->destParam2);
		add("player: level=%d xp=%u hp=%d/%d mana=%d/%d gold=%d statpts=%d",
		    player->getCharacterLevel(), static_cast<unsigned>(player->_pExperience), player->_pHitPoints, player->_pMaxHP,
		    player->_pMana, player->_pMaxMana, player->_pGold, player->_pStatPts);
		add("player flags: block=%d invincible=%d lvlchanging=%d plractive=%d dead=%d invuln=%d",
		    player->_pBlockFlag ? 1 : 0, player->_pInvincible ? 1 : 0, player->_pLvlChanging ? 1 : 0,
		    player->plractive ? 1 : 0, MyPlayerIsDead ? 1 : 0, player->_pInvincible ? 1 : 0);
		int worn = 0;
		for (const Item &item : player->InvBody)
			worn += item.isEmpty() ? 0 : 1;
		int pack = 0;
		for (int i = 0; i < player->_pNumInv; i++)
			pack += player->InvList[i].isEmpty() ? 0 : 1;
		add("pack: worn=%d pack=%d belt=%d cells=%d", worn, pack, CountBeltPotions(*player), FreeInventoryCells(*player));
		std::string body;
		for (int i = 0; i < NUM_INVLOC; i++) {
			const Item &item = player->InvBody[i];
			body += item.isEmpty() ? "-" : std::string(item._iIName[0] != '\0' ? item._iIName : item._iName);
			body += ' ';
		}
		add("worn: %s", body.c_str());
	}
	add("bot state: order=%s at=(%d,%d) why=%s wantTown=%d wantDescend=%d pickupNoRoom=%d chamberVisited=%d",
	    orderKind, orderAt.x, orderAt.y, lastOrderWhy, wantTown ? 1 : 0, wantDescend ? 1 : 0, pickupNoRoomUntil > ticks ? 1 : 0,
	    ChamberVisited() ? 1 : 0);
	add("quests: LTBANNER a=%d v1=%d v2=%d | SCHAMB a=%d v1=%d qlvl=%d pos=(%d,%d) | GARBUD a=%d v1=%d | ROCK a=%d v2=%d qlvl=%d | BLIND a=%d v1=%d | BLOOD a=%d v1=%d | ZHAR a=%d v1=%d qlvl=%d | WARLORD a=%d v1=%d",
	    static_cast<int>(Quests[Q_LTBANNER]._qactive), Quests[Q_LTBANNER]._qvar1, Quests[Q_LTBANNER]._qvar2,
	    static_cast<int>(Quests[Q_SCHAMB]._qactive), Quests[Q_SCHAMB]._qvar1, Quests[Q_SCHAMB]._qlevel,
	    Quests[Q_SCHAMB].position.x, Quests[Q_SCHAMB].position.y,
	    static_cast<int>(Quests[Q_GARBUD]._qactive), Quests[Q_GARBUD]._qvar1,
	    static_cast<int>(Quests[Q_ROCK]._qactive), Quests[Q_ROCK]._qvar2, Quests[Q_ROCK]._qlevel,
	    static_cast<int>(Quests[Q_BLIND]._qactive), Quests[Q_BLIND]._qvar1,
	    static_cast<int>(Quests[Q_BLOOD]._qactive), Quests[Q_BLOOD]._qvar1,
	    static_cast<int>(Quests[Q_ZHAR]._qactive), Quests[Q_ZHAR]._qvar1, Quests[Q_ZHAR]._qlevel,
	    static_cast<int>(Quests[Q_WARLORD]._qactive), Quests[Q_WARLORD]._qvar1);
	if (player != nullptr) {
		static const int downMessages[] = { WM_DIABNEXTLVL };
		static const int upMessages[] = { WM_DIABPREVLVL, WM_DIABRTNLVL };
		Point down {};
		Point up {};
		const bool haveDown = FindStair(*player, downMessages, 1, down);
		const bool haveUp = FindStair(*player, upMessages, 2, up);
		const bool downReach = haveDown && WalkReachable(*player, down);
		add("stairs: down=%d(%d,%d reach=%d) up=%d(%d,%d) portal=(%d,%d) trigs=%d",
		    haveDown ? 1 : 0, down.x, down.y, downReach ? 1 : 0, haveUp ? 1 : 0, up.x, up.y,
		    TownPortalOnThisFloor().x, TownPortalOnThisFloor().y, numtrigs);
	}
	int lootable = 0;
	int closedDoors = 0;
	for (int i = 0; i < MAXOBJECTS; i++) {
		const Object &object = Objects[i];
		if (object._oDelFlag)
			continue;
		if (IsLootableObject(object))
			lootable++;
		if (object._oDoorFlag && object._oVar4 == DoorClosed)
			closedDoors++;
	}
	add("objects: lootable=%d closedDoors=%d dead=%d items=%d", lootable, closedDoors, DeadObjectCount(), ActiveItemCount);
	add("monsters: alive=%d onLevel=%d near8=%d near30=%d", LiveMonsterCount(), LiveLevelMonsterCount(), NearbyMonsters(*MyPlayer, 8), NearbyMonsters(*MyPlayer, 30));
	// The map the Clear pass hunts by: living monsters per room, and the nearest one. This is the
	// floor plan in one line - who is where, right now - so the copy shows what the hero knows.
	{
		const int roomCount = RoomCount();
		std::vector<int> perRoom(roomCount > 0 ? static_cast<size_t>(roomCount) : 0, 0);
		int unmapped = 0;
		int counted = 0;
		int nearestDistance = 1 << 20;
		Point nearestTile {};
		for (int i = 0; i < static_cast<int>(MaxMonsters); i++) {
			const Monster &monster = Monsters[i];
			if (!activeMonsterFlag[i] || IsMonsterDead(monster) || !InDungeonBounds(monster.position.tile))
				continue;
			const Point tile = monster.position.tile;
			const int room = RoomAt(tile);
			if (room >= 0 && room < roomCount)
				perRoom[room]++;
			else
				unmapped++;
			counted++;
			const int distance = MyPlayer != nullptr ? MyPlayer->position.tile.WalkingDistance(tile) : 0;
			if (distance < nearestDistance) {
				nearestDistance = distance;
				nearestTile = tile;
			}
		}
		std::string per;
		for (int room = 0; room < roomCount; room++) {
			if (perRoom[room] == 0)
				continue;
			per += std::to_string(room) + ":" + std::to_string(perRoom[room]) + " ";
		}
		add("monster map: %d known, nearest=(%d,%d) d=%d, corridors=%d | %s", counted, nearestTile.x, nearestTile.y, nearestDistance, unmapped, per.c_str());
	}
	out += RoomGraphSummary();
	add("input: mouse=(%d,%d) curs=(%d,%d) pcurs=%d pcursmonst=%d pcursitem=%d invflag=%d",
	    MousePosition.x, MousePosition.y, cursPosition.x, cursPosition.y, pcurs, pcursmonst, pcursitem, invflag ? 1 : 0);
	add("=== end diagnostics ===");
	return out;
}

} // namespace devilution::bot
