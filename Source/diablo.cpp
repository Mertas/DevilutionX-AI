/**
 * @file diablo.cpp
 *
 * Implementation of the main game initialization functions.
 */
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#if defined(__linux__)
#include <dirent.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include <fmt/format.h>

#include <config.h>

#include "DiabloUI/selstart.h"
#include "appfat.h"
#include "automap.h"
#include "bot.h"
#include "bot/hud.h"
#include "bot/logpanel.h"
#include "bot/move.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"

// DEVX_BOT_TRACE: the bot build is a GUI-subsystem binary, so the startup stages
// are logged to a file instead of stdout. Defined at global scope so that the
// engine code inside namespace devilution can use it without extra declarations.
static void TraceStage(const char *what)
{
	const char *tracePath = std::getenv("DEVX_BOT_TRACE");
	if (tracePath == nullptr)
		return;
	if (FILE *traceFile = std::fopen(tracePath, "a")) {
		std::fprintf(traceFile, "diablo: %s\n", what);
		std::fclose(traceFile);
	}
}
#include "capture.h"
#include "control.h"
#include "cursor.h"
#include "dead.h"
#ifdef _DEBUG
#include "debug.h"
#endif
#include "DiabloUI/diabloui.h"
#include "controls/plrctrls.h"
#include "controls/remap_keyboard.h"
#include "diablo.h"
#include "diablo_msg.hpp"
#include "discord/discord.h"
#include "doom.h"
#include "encrypt.h"
#include "engine/backbuffer_state.hpp"
#include "engine/clx_sprite.hpp"
#include "engine/demomode.h"
#include "engine/dx.h"
#include "engine/events.hpp"
#include "engine/load_cel.hpp"
#include "engine/load_file.hpp"
#include "engine/random.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/sound.h"
#include "game_mode.hpp"
#include "gamemenu.h"
#include "gmenu.h"
#include "headless_mode.hpp"
#include "help.h"
#include "hwcursor.hpp"
#include "init.h"
#include "inv.h"
#include "levels/drlg_l1.h"
#include "levels/drlg_l2.h"
#include "levels/drlg_l3.h"
#include "levels/drlg_l4.h"
#include "levels/gendung.h"
#include "levels/setmaps.h"
#include "levels/themes.h"
#include "levels/town.h"
#include "levels/trigs.h"
#include "lighting.h"
#include "loadsave.h"
#include "lua/lua.hpp"
#include "menu.h"
#include "minitext.h"
#include "missiles.h"
#include "monstdat.h"
#include "monster.h"
#include "movie.h"
#include "multi.h"
#include "nthread.h"
#include "objects.h"
#include "options.h"
#include "panels/console.hpp"
#include "panels/info_box.hpp"
#include "panels/spell_book.hpp"
#include "panels/spell_list.hpp"
#include "pfile.h"
#include "playerdat.hpp"
#include "portal.h"
#include "plrmsg.h"
#include "spells.h"
#include "qol/chatlog.h"
#include "qol/floatingnumbers.h"
#include "qol/itemlabels.h"
#include "qol/monhealthbar.h"
#include "qol/stash.h"
#include "qol/xpbar.h"
#include "quick_messages.hpp"
#include "restrict.h"
#include "stores.h"
#include "textdat.h"
#include "engine/render/text_render.hpp"
#include "storm/storm_net.hpp"
#include "storm/storm_svid.h"
#include "towners.h"
#include "track.h"
#include "utils/console.h"
#include "utils/display.h"
#include "utils/is_of.hpp"
#include "utils/language.h"
#include "utils/parse_int.hpp"
#include "utils/paths.h"
#include "utils/screen_reader.hpp"
#include "utils/sdl_thread.h"
#include "utils/status_macros.hpp"
#include "utils/str_cat.hpp"
#include "utils/utf8.hpp"
#include "utils/shared.h"

#ifndef USE_SDL1
#include "controls/touch/gamepad.h"
#include "controls/touch/renderers.h"
#endif

#ifdef __vita__
#include "platform/vita/touch.h"
#endif

#ifdef GPERF_HEAP_FIRST_GAME_ITERATION
#include <gperftools/heap-profiler.h>
#endif

namespace devilution {

namespace {

/** Arena: how many halls one difficulty is made of. */
constexpr int ArenaFloors = 15; // halls per difficulty before the next one starts from hall 1

bool gbArenaPortalUp = false;
bool gbArenaStairsUp = false;
Point gArenaPortalPos {};

/** Arena: hall key (currlevel * 100 + difficulty) whose monsters are dead for good.
 *  A town trip reloads the hall; without this the 190 monsters came back and the
 *  trip "sell loot, come back, go down" turned into a fresh fight. -1 = not cleared. */
int gArenaClearedKey = -1;

/** Arena: the endless depth of the run. Every descent through the red portal raises it by
 *  one; currlevel only ever carries the physical hall (1..15 per difficulty) and stops
 *  measuring how deep the run has gone. Restored from the save stream tail (LoadGame)
 *  for an arena hero, so the run resumes at its depth. */
int gArenaRunHall = 0;

/** Arena: the current hall's boss wave has risen. Resets with every new floor. */
bool gArenaBossSummoned = false;

/** Arena: the keeper beside the red portal - his slot in Monsters[] (-1 = none in this
 *  hall). He is placed when the portal opens and leaves with the hall. */
int gArenaNpcIndex = -1;

/** Arena: the keeper's trade line has been spoken; his counter opens on the first tick
 *  the text window is closed (and the hero still stands near him). */
bool gArenaShopPending = false;

/** Arena: boon counts taken so far this run's life (they persist in the save's arena
 *  member and survive death). */
int gArenaBoostCounts[ArenaBoostCount] = {};

/** Arena: phoenix feathers already burned (persisted in the member's version-2 tail). */
int gArenaCheatUsed = 0;

/** Arena: the depth the last draft was offered at. A mismatch with the run depth (new
 *  game, or a descent through the red portal) opens the next draft. */
int gArenaDraftedDepth = 0;

/** Arena: the hero died. Her next load restarts the run at depth 1 (boons kept). */
bool gArenaDeathRestart = false;

struct ArenaDraftCard {
	ArenaBoost boost;
	int rarity; // 0 white, 1 blue, 2 gold
};

ArenaDraftCard gArenaDraftCards[3] = {};
bool gArenaDraftOpen = false;
int gArenaDraftTicks = 0;
bool gArenaDraftMousePrev = false;
bool gArenaDraftKeyPrev[3] = {};

/** Arena: the hall the run's town portal leads back to, and its level type. The hall is
 *  rebuilt from these when the town level loads - including the trip that started from a
 *  hall the hero walked out of unfinished, where no portal missile ever existed. */
int gArenaReturnLevel = 0;
dungeon_type gArenaReturnLtype = DTYPE_CATHEDRAL;

bool ArenaPortalMissileAlive()
{
	for (const Missile &missile : Missiles) {
		if (!missile._miDelFlag && missile._mitype == MissileID::TownPortal && missile.position.tile == gArenaPortalPos)
			return true;
	}
	return false;
}

/** Arena: the free tile next to the hero where the blue portal may open. */
Point ArenaPortalSpot(Point origin)
{
	for (int radius = 1; radius <= 4; radius++) {
		for (int dy = -radius; dy <= radius; dy++) {
			for (int dx = -radius; dx <= radius; dx++) {
				if (dx != -radius && dx != radius && dy != -radius && dy != radius)
					continue; // ring only
				const Point pos { origin.x + dx, origin.y + dy };
				if (pos != origin && PosOkPlayer(*MyPlayer, pos))
					return pos;
			}
		}
	}
	return origin + Direction::South;
}

/** Arena: card catalogue - name and rarity tier (0 white, 1 blue, 2 gold). */
struct ArenaBoostInfo {
	const char *name;
	int tier;
};

constexpr ArenaBoostInfo ArenaBoostInfos[ArenaBoostCount] = {
	{ "Might", 0 },
	{ "Swiftness", 0 },
	{ "Wisdom", 0 },
	{ "Toughness", 0 },
	{ "Vigor", 0 },
	{ "Font", 0 },
	{ "Perfection", 1 },
	{ "Giant's Heart", 1 },
	{ "Deep Well", 1 },
	{ "Mastership", 1 },
	{ "The Fated Blade", 2 },
	{ "Titan's Heart", 2 },
	{ "Ascension", 2 },
	{ "Second Breakfast", 0 },
	{ "Long Drink", 0 },
	{ "Dead Man's Flask", 0 },
	{ "Sharpening Stone", 0 },
	{ "Ward Charm", 0 },
	{ "Midas Glove", 0 },
	{ "New Trick", 1 },
	{ "Troll Blood", 1 },
	{ "Mana Spring", 1 },
	{ "Lucky Horseshoe", 1 },
	{ "Vampiric Draught", 1 },
	{ "Stone Skin", 1 },
	{ "Elixir of the Mountain", 1 },
	{ "Elixir of the Wind", 1 },
	{ "Elixir of the Deep", 1 },
	{ "Elixir of the Oak", 1 },
	{ "Trinket Box", 1 },
	{ "Runed Whetstone", 1 },
	{ "Slayer's Mark", 2 },
	{ "Walking Bomb", 2 },
	{ "Sun Relic", 2 },
	{ "Phoenix Feather", 2 },
	{ "Get a Friend", 2 },
	{ "Mana? Never Met Her", 2 },
	{ "The Fated Blade, Again", 2 },
	{ "Second Wind", 2 },
	{ "Aegis of the Patient", 2 },
};

/** Arena: the card's promise, in words. */
std::string ArenaBoostDesc(ArenaBoost boost)
{
	switch (boost) {
	case ArenaBoostStr: return "+2 Strength";
	case ArenaBoostDex: return "+2 Dexterity";
	case ArenaBoostMag: return "+2 Magic";
	case ArenaBoostVit: return "+2 Vitality";
	case ArenaBoostHp: return "+15 max Life";
	case ArenaBoostMp: return "+15 max Mana";
	case ArenaBoostAll: return "+2 to all attributes";
	case ArenaBoostHpBig: return "+40 max Life";
	case ArenaBoostMpBig: return "+40 max Mana";
	case ArenaBoostSpell: return "+1 level to your strongest spell";
	case ArenaBoostWeapon: return "A magic weapon of your kind";
	case ArenaBoostHpHuge: return "+80 max Life";
	case ArenaBoostAllBig: return "+4 to all attributes";
	case ArenaBoostHealNow: return "Heal 30% of max Life now";
	case ArenaBoostManaNow: return "Restore all Mana now";
	case ArenaBoostPotionDrop: return "+12% potion drops";
	case ArenaBoostFlatDam: return "+2 damage";
	case ArenaBoostResWard: return "+3 to all resistances";
	case ArenaBoostMidas: return "Boss kills drop bonus gold";
	case ArenaBoostSpellLearn: return "Learn a random spell";
	case ArenaBoostRegenHp: return "+2 Life/sec regeneration";
	case ArenaBoostRegenMp: return "+2 Mana/sec regeneration";
	case ArenaBoostCrit: return "+6% crit chance (x3)";
	case ArenaBoostLifesteal: return "Heal 4% of damage dealt";
	case ArenaBoostReduce: return "Take 8% less damage";
	case ArenaBoostElixirStr: return "+3 Strength";
	case ArenaBoostElixirDex: return "+3 Dexterity";
	case ArenaBoostElixirMag: return "+3 Magic";
	case ArenaBoostElixirVit: return "+3 Vitality";
	case ArenaBoostTrinket: return "A magic ring or amulet";
	case ArenaBoostFlatDamBig: return "+4 damage";
	case ArenaBoostDmgAmp: return "+12% all damage";
	case ArenaBoostBoomKill: return "20% chance kills explode";
	case ArenaBoostNova: return "A periodic nova of fire";
	case ArenaBoostPhoenix: return "Cheat death once (a charge)";
	case ArenaBoostGolemPal: return "Summon a golem companion";
	case ArenaBoostFreeCast: return "15% of casts are free";
	case ArenaBoostWeaponBig: return "Reforge your weapon, greater";
	case ArenaBoostSecondWind: return "Full Life and Mana now";
	case ArenaBoostAegis: return "+10 to all resistances";
	default: return "";
	}
}

/** Arena: the spells the New Trick card can teach (heroic, arena-appropriate). */
constexpr SpellID ArenaTeachableSpells[] = {
	SpellID::Firebolt, SpellID::Lightning, SpellID::Flash, SpellID::FireWall,
	SpellID::Infravision, SpellID::Phasing, SpellID::ManaShield, SpellID::Fireball,
	SpellID::Guardian, SpellID::ChainLightning, SpellID::FlameWave, SpellID::Nova,
	SpellID::Inferno, SpellID::Teleport, SpellID::Apocalypse, SpellID::ChargedBolt,
	SpellID::HolyBolt, SpellID::Telekinesis, SpellID::BloodStar, SpellID::BoneSpirit,
	SpellID::Immolation, SpellID::RingOfFire, SpellID::Berserk, SpellID::Reflect,
	SpellID::StoneCurse, SpellID::DoomSerpents, SpellID::LightningWall, SpellID::Golem,
};

/** Arena: a card the hero can actually take right now (a spell card needs a learned
 *  spell, a weapon card a weapon in hand, a heal room to heal). */
bool ArenaBoostAvailable(ArenaBoost boost)
{
	if (boost == ArenaBoostSpell) {
		for (const int8_t lvl : MyPlayer->_pSplLvl) {
			if (lvl > 0)
				return true;
		}
		return false;
	}
	if (boost == ArenaBoostSpellLearn) {
		for (const SpellID spell : ArenaTeachableSpells) {
			if (MyPlayer->_pSplLvl[static_cast<int8_t>(spell)] == 0 && (gbIsHellfire || static_cast<int>(spell) <= static_cast<int>(SpellID::LastDiablo)))
				return true;
		}
		return false;
	}
	if (boost == ArenaBoostWeapon || boost == ArenaBoostWeaponBig)
		return MyPlayer->InvBody[INVLOC_HAND_RIGHT].IDidx != IDI_NONE;
	if (boost == ArenaBoostHealNow)
		return MyPlayer->_pHitPoints < MyPlayer->_pMaxHP;
	if (boost == ArenaBoostSecondWind)
		return MyPlayer->_pHitPoints < MyPlayer->_pMaxHP || MyPlayer->_pMana < MyPlayer->_pMaxMana;
	return true;
}

/** Arena: a random droppable base index of a jewelry kind (the Trinket Box). Mirrors
 *  the engine's own type filter: right type and misc id, drops at all, level fits. */
_item_indexes ArenaRndTrinketIndex(ItemType type, int imid, int lvl)
{
	_item_indexes picks[32];
	int count = 0;
	for (int i = IDI_GOLD; i <= IDI_LAST; i++) {
		const ItemData &item = AllItemsList[static_cast<size_t>(i)];
		if (item.dropRate == 0 || item.itype != type || static_cast<int>(item.iMiscId) != imid)
			continue;
		if (lvl * 2 < item.iMinMLvl)
			continue;
		if (count < 32)
			picks[count++] = static_cast<_item_indexes>(i);
	}
	if (count == 0)
		return IDI_NONE;
	return picks[GenerateRnd(count)];
}

/** Arena: forge one item straight into the pack (or at the hero's feet when the
 *  pack is full). The engine rolls affixes, prices and uniques for real. */
void ArenaGrantItem(_item_indexes idx, int ilvl, int uper)
{
	if (idx == IDI_NONE)
		return;
	Item item;
	SetupAllItems(*MyPlayer, item, idx, static_cast<uint32_t>(GenerateRnd(1000000000)), ilvl, uper, true, false);
	if (!AutoPlaceItemInInventory(*MyPlayer, item, false)) {
		const Point pos = GetSuperItemLoc(MyPlayer->position.tile);
		PlaceItemInWorld(std::move(item), WorldTilePosition { static_cast<WorldTileCoord>(pos.x), static_cast<WorldTileCoord>(pos.y) });
	}
}

/** Arena: the Fated Blade cards. Forge @p candidates weapons of the hero's current
 *  kind and keep the best - if it beats the one in hand it swaps in on the spot (the
 *  old weapon goes to the pack, or to the floor when the pack is full). */
void ArenaGrantWeapon(int ilvl, int uper, int candidates)
{
	Player &player = *MyPlayer;
	Item &hand = player.InvBody[INVLOC_HAND_RIGHT];
	const _item_indexes idx = hand.IDidx;
	Item best;
	int bestDam = -1;
	for (int i = 0; i < candidates; i++) {
		Item cand;
		SetupAllItems(player, cand, idx, static_cast<uint32_t>(GenerateRnd(1000000000)), ilvl, uper, true, false);
		const int dam = cand._iMinDam + cand._iMaxDam;
		if (dam > bestDam) {
			bestDam = dam;
			best = cand;
		}
	}
	const int handDam = hand._iMinDam + hand._iMaxDam;
	if (bestDam > handDam) {
		Item old = hand;
		hand = best;
		CalcPlrInv(player, true);
		if (!AutoPlaceItemInInventory(player, old, false)) {
			const Point pos = GetSuperItemLoc(player.position.tile);
			PlaceItemInWorld(std::move(old), WorldTilePosition { static_cast<WorldTileCoord>(pos.x), static_cast<WorldTileCoord>(pos.y) });
		}
	} else {
		ArenaGrantItem(idx, ilvl, uper);
	}
}

void ArenaApplyBoost(ArenaBoost boost)
{
	Player &player = *MyPlayer;
	const auto addVit = [&player](int n) {
		const int before = player.calculateBaseLife();
		player._pBaseVit += n;
		const int gain = player.calculateBaseLife() - before;
		player._pMaxHPBase += gain;
		player._pHPBase += gain;
		player._pHitPoints += gain;
	};
	const auto addMag = [&player](int n) {
		const int before = player.calculateBaseMana();
		player._pBaseMag += n;
		const int gain = player.calculateBaseMana() - before;
		player._pMaxManaBase += gain;
		player._pManaBase += gain;
		player._pMana += gain;
	};
	switch (boost) {
	case ArenaBoostStr: player._pBaseStr += 2; break;
	case ArenaBoostDex: player._pBaseDex += 2; break;
	case ArenaBoostMag: addMag(2); break;
	case ArenaBoostVit: addVit(2); break;
	case ArenaBoostHp:
		player._pMaxHPBase += 15 << 6;
		player._pHPBase += 15 << 6;
		player._pHitPoints += 15 << 6;
		break;
	case ArenaBoostMp:
		player._pMaxManaBase += 15 << 6;
		player._pManaBase += 15 << 6;
		player._pMana += 15 << 6;
		break;
	case ArenaBoostAll:
		player._pBaseStr += 2;
		player._pBaseDex += 2;
		addMag(2);
		addVit(2);
		break;
	case ArenaBoostHpBig:
		player._pMaxHPBase += 40 << 6;
		player._pHPBase += 40 << 6;
		player._pHitPoints += 40 << 6;
		break;
	case ArenaBoostMpBig:
		player._pMaxManaBase += 40 << 6;
		player._pManaBase += 40 << 6;
		player._pMana += 40 << 6;
		break;
	case ArenaBoostSpell: {
		int best = -1;
		int bestLvl = 0;
		for (size_t i = 0; i < std::size(player._pSplLvl); i++) {
			if (player._pSplLvl[i] > bestLvl) {
				bestLvl = player._pSplLvl[i];
				best = static_cast<int>(i);
			}
		}
		if (best >= 0)
			player._pSplLvl[best] = static_cast<int8_t>(player._pSplLvl[best] + 1);
		break;
	}
	case ArenaBoostWeapon:
		ArenaGrantWeapon(std::max(player.getCharacterLevel() * 2, currlevel + 8), 1, 1);
		break;
	case ArenaBoostHpHuge:
		player._pMaxHPBase += 80 << 6;
		player._pHPBase += 80 << 6;
		player._pHitPoints += 80 << 6;
		break;
	case ArenaBoostAllBig:
		player._pBaseStr += 4;
		player._pBaseDex += 4;
		addMag(4);
		addVit(4);
		break;
	case ArenaBoostHealNow: {
		const int heal = player._pMaxHP * 3 / 10;
		player._pHitPoints = std::min(player._pMaxHP, player._pHitPoints + heal);
		player._pHPBase = std::min(player._pMaxHPBase, player._pHPBase + heal);
		break;
	}
	case ArenaBoostManaNow:
		player._pMana = player._pMaxMana;
		player._pManaBase = player._pMaxManaBase;
		break;
	case ArenaBoostElixirStr: player._pBaseStr += 3; break;
	case ArenaBoostElixirDex: player._pBaseDex += 3; break;
	case ArenaBoostElixirMag: addMag(3); break;
	case ArenaBoostElixirVit: addVit(3); break;
	case ArenaBoostSpellLearn: {
		SpellID known[32];
		int knownCount = 0;
		for (const SpellID spell : ArenaTeachableSpells) {
			if (player._pSplLvl[static_cast<int8_t>(spell)] == 0 && knownCount < 32 && (gbIsHellfire || static_cast<int>(spell) <= static_cast<int>(SpellID::LastDiablo)))
				known[knownCount++] = spell;
		}
		if (knownCount > 0) {
			const SpellID spell = known[GenerateRnd(knownCount)];
			player._pSplLvl[static_cast<int8_t>(spell)] = 1;
			bot::TraceFmt("arena: new trick learned (spell %d)", static_cast<int>(spell));
		}
		break;
	}
	case ArenaBoostTrinket: {
		const int ilvl = player.getCharacterLevel() * 2 + 6;
		const int pickLvl = static_cast<int>(player.getCharacterLevel()) + 3;
		ArenaGrantItem(GenerateRnd(2) == 0 ? ArenaRndTrinketIndex(ItemType::Ring, IMISC_RING, pickLvl) : ArenaRndTrinketIndex(ItemType::Amulet, IMISC_AMULET, pickLvl), ilvl, 1);
		break;
	}
	case ArenaBoostWeaponBig:
		ArenaGrantWeapon(player.getCharacterLevel() * 3 + 15, 15, 2);
		break;
	case ArenaBoostSecondWind:
		player._pHitPoints = player._pMaxHP;
		player._pHPBase = player._pMaxHPBase;
		player._pMana = player._pMaxMana;
		player._pManaBase = player._pMaxManaBase;
		break;
	case ArenaBoostGolemPal:
		ArenaSpawnGolemCompanion();
		break;
	default: break;
	}
	gArenaBoostCounts[boost]++;
	// Combos complete the moment their second half is taken - name them in the trace.
	{
		const auto owned = [&boost](ArenaBoost other) { return gArenaBoostCounts[other]; };
		const bool bloodHunter = boost == ArenaBoostCrit || boost == ArenaBoostLifesteal;
		if (bloodHunter && owned(ArenaBoostCrit) >= 1 && owned(ArenaBoostLifesteal) >= 1 && owned(boost) == 1)
			bot::Trace("arena: COMBO - Blood Hunter (crits feed the vampire double)");
		if ((boost == ArenaBoostDmgAmp || boost == ArenaBoostBoomKill) && owned(ArenaBoostDmgAmp) >= 1 && owned(ArenaBoostBoomKill) >= 1 && owned(boost) == 1)
			bot::Trace("arena: COMBO - Inferno (explosions bite harder and oftener)");
		if ((boost == ArenaBoostPhoenix || boost == ArenaBoostRegenHp) && owned(ArenaBoostPhoenix) >= 1 && owned(ArenaBoostRegenHp) >= 1 && owned(boost) == 1)
			bot::Trace("arena: COMBO - Immortal (the feather restores 60%)");
		if ((boost == ArenaBoostFreeCast || boost == ArenaBoostSpell) && owned(ArenaBoostFreeCast) >= 1 && owned(ArenaBoostSpell) >= 2 && (owned(boost) == 1 || (boost == ArenaBoostSpell && owned(ArenaBoostSpell) == 2)))
			bot::Trace("arena: COMBO - Archmage (free casts come cheaper still)");
	}
	CalcPlrInv(player, true);
	player._pHitPoints = std::min(player._pHitPoints, player._pMaxHP);
	player._pHPBase = std::min(player._pHPBase, player._pMaxHPBase);
	player._pMana = std::min(player._pMana, player._pMaxMana);
	player._pManaBase = std::min(player._pManaBase, player._pMaxManaBase);
	bot::TraceFmt("arena: boon taken %s (count %d)", ArenaBoostInfos[boost].name, gArenaBoostCounts[boost]);
}

/** Arena: the bot's eye for cards - weight by what a run needs most. */
int ArenaBotDraftChoice()
{
	int best = 0;
	int bestScore = -1;
	for (int i = 0; i < 3; i++) {
		int score = 10;
		switch (gArenaDraftCards[i].boost) {
		case ArenaBoostWeapon: score = 100; break;
		case ArenaBoostSpell: score = 70; break;
		case ArenaBoostAllBig: score = 65; break;
		case ArenaBoostHpHuge: score = 60; break;
		case ArenaBoostAll: score = 55; break;
		case ArenaBoostHpBig: score = 50; break;
		case ArenaBoostMpBig: score = 45; break;
		case ArenaBoostHp: score = 30; break;
		case ArenaBoostStr:
			score = MyPlayer->_pClass == HeroClass::Warrior ? 45 : 20;
			break;
		case ArenaBoostDex:
			score = (MyPlayer->_pClass == HeroClass::Rogue || MyPlayer->_pClass == HeroClass::Monk) ? 45 : 20;
			break;
		case ArenaBoostMag:
			score = MyPlayer->_pClass == HeroClass::Sorcerer ? 45 : 20;
			break;
		case ArenaBoostVit: score = 35; break;
		case ArenaBoostMp: score = 25; break;
		case ArenaBoostWeaponBig: score = 95; break;
		case ArenaBoostHealNow:
		case ArenaBoostSecondWind: {
			const int missing = MyPlayer->_pMaxHP - MyPlayer->_pHitPoints;
			score = 15 + 85 * missing / std::max(1, MyPlayer->_pMaxHP);
			break;
		}
		case ArenaBoostPhoenix: score = 55; break;
		case ArenaBoostDmgAmp: score = 60; break;
		case ArenaBoostSpellLearn: score = 60; break;
		case ArenaBoostNova: score = 45; break;
		case ArenaBoostBoomKill: score = 45; break;
		case ArenaBoostCrit: score = gArenaBoostCounts[ArenaBoostLifesteal] > 0 ? 55 : 40; break;
		case ArenaBoostLifesteal: score = gArenaBoostCounts[ArenaBoostCrit] > 0 ? 55 : 40; break;
		case ArenaBoostReduce: score = 40; break;
		case ArenaBoostAegis: score = 40; break;
		case ArenaBoostFreeCast: score = MyPlayer->_pClass == HeroClass::Sorcerer ? 55 : 35; break;
		case ArenaBoostRegenHp: score = MyPlayer->_pHitPoints < MyPlayer->_pMaxHP ? 45 : 30; break;
		case ArenaBoostRegenMp: score = 30; break;
		case ArenaBoostGolemPal: score = 35; break;
		case ArenaBoostFlatDamBig: score = 35; break;
		case ArenaBoostFlatDam: score = 25; break;
		case ArenaBoostTrinket: score = 30; break;
		case ArenaBoostElixirStr: score = MyPlayer->_pClass == HeroClass::Warrior ? 50 : 25; break;
		case ArenaBoostElixirDex: score = (MyPlayer->_pClass == HeroClass::Rogue || MyPlayer->_pClass == HeroClass::Monk) ? 50 : 25; break;
		case ArenaBoostElixirMag: score = MyPlayer->_pClass == HeroClass::Sorcerer ? 50 : 25; break;
		case ArenaBoostElixirVit: score = 40; break;
		default: break;
		}
		if (score > bestScore) {
			bestScore = score;
			best = i;
		}
	}
	return best;
}

void ArenaPickDraft(int index)
{
	ArenaApplyBoost(gArenaDraftCards[index].boost);
	gArenaDraftOpen = false;
}

/** Arena: lay out the three cards - 60% white, 30% blue, 10% gold per slot, no repeats. */
void ArenaOpenDraft()
{
	bool taken[ArenaBoostCount] = {};
	for (int slot = 0; slot < 3; slot++) {
		ArenaDraftCard card { ArenaBoostStr, 0 };
		for (int attempt = 0; attempt < 32; attempt++) {
			const int roll = GenerateRnd(100);
			const int tier = roll < 60 ? 0 : (roll < 90 ? 1 : 2);
			ArenaBoost candidates[ArenaBoostCount];
			int count = 0;
			for (int i = 0; i < ArenaBoostCount; i++) {
				const auto boost = static_cast<ArenaBoost>(i);
				if (ArenaBoostInfos[i].tier == tier && !taken[i] && ArenaBoostAvailable(boost))
					candidates[count++] = boost;
			}
			if (count == 0)
				continue;
			card = { candidates[GenerateRnd(count)], tier };
			break;
		}
		taken[card.boost] = true;
		gArenaDraftCards[slot] = card;
	}
	gArenaDraftOpen = true;
	gArenaDraftTicks = 0;
	gArenaDraftMousePrev = false;
	for (bool &key : gArenaDraftKeyPrev)
		key = false;
	bot::TraceFmt("arena: draft on depth %d - %s / %s / %s", gArenaRunHall,
	    ArenaBoostInfos[gArenaDraftCards[0].boost].name,
	    ArenaBoostInfos[gArenaDraftCards[1].boost].name,
	    ArenaBoostInfos[gArenaDraftCards[2].boost].name);
}

constexpr int ArenaDraftCardWidth = 150;
constexpr int ArenaDraftCardHeight = 196;
constexpr int ArenaDraftCardGap = 16;

SDL_Rect ArenaDraftCardRect(int index, int screenW, int screenH)
{
	const int totalW = ArenaDraftCardWidth * 3 + ArenaDraftCardGap * 2;
	const int x = (screenW - totalW) / 2 + index * (ArenaDraftCardWidth + ArenaDraftCardGap);
	const int y = (screenH - ArenaDraftCardHeight) / 2 - 12;
	return SDL_Rect { x, y, ArenaDraftCardWidth, ArenaDraftCardHeight };
}

void ArenaDraftUpdate()
{
	gArenaDraftTicks++;
	if (bot::IsEnabled() && gArenaDraftTicks > 45) {
		ArenaPickDraft(ArenaBotDraftChoice());
		return;
	}
	const Uint8 *keys = SDL_GetKeyboardState(nullptr);
	static constexpr int KeyCodes[3] = { SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3 };
	for (int i = 0; i < 3; i++) {
		const bool down = keys[KeyCodes[i]] != 0;
		if (down && !gArenaDraftKeyPrev[i]) {
			ArenaPickDraft(i);
			return;
		}
		gArenaDraftKeyPrev[i] = down;
	}
	int mouseX = 0;
	int mouseY = 0;
	const Uint32 buttons = SDL_GetMouseState(&mouseX, &mouseY);
	const bool down = (buttons & SDL_BUTTON_LEFT) != 0;
	if (down && !gArenaDraftMousePrev) {
		for (int i = 0; i < 3; i++) {
			const SDL_Rect rect = ArenaDraftCardRect(i, gnScreenWidth, gnScreenHeight);
			if (mouseX >= rect.x && mouseX < rect.x + rect.w && mouseY >= rect.y && mouseY < rect.y + rect.h) {
				ArenaPickDraft(i);
				return;
			}
		}
	}
	gArenaDraftMousePrev = down;
}

void ArenaDraftDrawImpl(const Surface &out)
{
	SDL_FillRect(out.surface, nullptr, SDL_MapRGB(out.surface->format, 6, 5, 9));
	static constexpr uint8_t TierRed[3] = { 235, 70, 255 };
	static constexpr uint8_t TierGreen[3] = { 235, 130, 190 };
	static constexpr uint8_t TierBlue[3] = { 235, 255, 50 };
	static constexpr const char *TierNames[3] = { "COMMON", "RARE", "EPIC" };
	static constexpr UiFlags TierFlags[3] = { UiFlags::ColorWhite, UiFlags::ColorBlue, UiFlags::ColorGold };
	const int sw = out.w();
	const int sh = out.h();
	DrawString(out, _("Choose a boon"), { { 0, sh / 2 - ArenaDraftCardHeight / 2 - 52 }, { sw, 24 } },
	    { .flags = UiFlags::AlignCenter | UiFlags::ColorWhitegold });
	for (int i = 0; i < 3; i++) {
		const ArenaDraftCard &card = gArenaDraftCards[i];
		const SDL_Rect rect = ArenaDraftCardRect(i, sw, sh);
		const Uint32 border = SDL_MapRGB(out.surface->format, TierRed[card.rarity], TierGreen[card.rarity], TierBlue[card.rarity]);
		SDL_FillRect(out.surface, &rect, border);
		const SDL_Rect inner { rect.x + 3, rect.y + 3, rect.w - 6, rect.h - 6 };
		const Uint32 face = SDL_MapRGB(out.surface->format, 18, 16, 22);
		SDL_FillRect(out.surface, &inner, face);
		DrawString(out, fmt::format("[{}]", i + 1), { { rect.x + 8, rect.y + 6 }, { 30, 16 } }, { .flags = TierFlags[card.rarity] });
		DrawString(out, ArenaBoostInfos[card.boost].name, { { rect.x + 8, rect.y + 30 }, { rect.w - 16, 40 } },
		    { .flags = UiFlags::AlignCenter | UiFlags::ColorWhite });
		DrawString(out, ArenaBoostDesc(card.boost), { { rect.x + 12, rect.y + 84 }, { rect.w - 24, 64 } },
		    { .flags = UiFlags::AlignCenter | UiFlags::ColorWhitegold });
		DrawString(out, TierNames[card.rarity], { { rect.x + 8, rect.y + rect.h - 28 }, { rect.w - 16, 18 } },
		    { .flags = UiFlags::AlignCenter | TierFlags[card.rarity] });
	}
	DrawString(out, _("Click a card or press 1-3"), { { 0, sh / 2 + ArenaDraftCardHeight / 2 + 24 }, { sw, 20 } },
	    { .flags = UiFlags::AlignCenter | UiFlags::ColorWhite });
}

/** Arena: put the keeper at his counter beside the red portal - a goblin with the
 *  talker's AI (clickable, never hostile: his talk lines cycle in TalktoMonster and
 *  never reach the Gharbad anger line). One per hall, placed once. */
void ArenaSpawnKeeper()
{
	if (gArenaNpcIndex >= 0)
		return;
	const auto &uniqueData = UniqueMonstersData[static_cast<size_t>(UniqueMonsterType::Garbud)];
	const auto typeIndex = AddMonsterType(uniqueData.mtype, PLACE_SPECIAL);
	if (!typeIndex.has_value())
		return;
	Point spot = gArenaPortalPos + Displacement { 2, 0 };
	for (int radius = 1; radius <= 3 && spot == gArenaPortalPos + Displacement { 2, 0 }; radius++) {
		for (int dy = -radius; dy <= radius; dy++) {
			for (int dx = -radius; dx <= radius; dx++) {
				if (dx != -radius && dx != radius && dy != -radius && dy != radius)
					continue;
				const Point pos { gArenaPortalPos.x + dx, gArenaPortalPos.y + dy };
				if (pos != gArenaPortalPos && PosOkPlayer(*MyPlayer, pos) && dMonster[pos.x][pos.y] == 0) {
					spot = pos;
					break;
				}
			}
			if (spot != gArenaPortalPos + Displacement { 2, 0 })
				break;
		}
	}
	if (ActiveMonsterCount >= MaxMonsters)
		return;
	Monster *keeper = AddMonster(spot, Direction::South, *typeIndex, true);
	if (keeper == nullptr)
		return;
	gArenaNpcIndex = static_cast<int>(keeper - Monsters);
	keeper->uniqueType = UniqueMonsterType::Garbud;
	keeper->ai = MonsterAIID::Gharbad;
	keeper->talkMsg = TEXT_ARENA1;
	keeper->goal = MonsterGoal::Inquiring;
	keeper->flags |= MFLAG_ARENA_NPC;
	// A shopkeeper must not die to an incidental click: the hall's vermin are the ones
	// the hero is meant to hit.
	keeper->maxHitPoints *= 32;
	keeper->hitPoints = keeper->maxHitPoints;
	bot::TraceFmt("arena: keeper at (%d,%d) beside the red portal", spot.x, spot.y);
}

void ArenaOpenPortal()
{
	gArenaPortalPos = ArenaPortalSpot(MyPlayer->position.tile);
	bot::TraceFmt("arena: hall %d cleared, portal at %d,%d", currlevel, gArenaPortalPos.x, gArenaPortalPos.y);
	// Portals[] is what lays the pad down in town (SyncPortals); a missile alone registers
	// nothing, so the way back was gone the moment the hero stepped through it. Same order
	// as a scroll cast: register the portal first, then place the missile.
	ActivatePortal(*MyPlayer, gArenaPortalPos, currlevel, leveltype, false);
	gArenaReturnLevel = currlevel;
	gArenaReturnLtype = leveltype;
	AddPortalMissile(*MyPlayer, gArenaPortalPos, true);
	for (Missile &missile : Missiles) {
		if (!missile._miDelFlag && missile._mitype == MissileID::TownPortal && missile.position.tile == gArenaPortalPos) {
			missile.duration = 100000; // stays open until the hero steps in
			gbArenaPortalUp = true;
			ArenaSpawnKeeper();
			return;
		}
	}
}

int ArenaLiveMonsters()
{
	int alive = 0;
	// Arena halls have no golem placeholders, so every slot with hit points left is a
	// real monster. Do not rely on ActiveMonsterCount: monsters that have not woken up
	// yet are not on that list, and a hall is only cleared when the array says so.
	for (size_t i = 0; i < MaxMonsters; i++) {
		const Monster &monster = Monsters[i];
		if (monster.isInvalid || monster.hitPoints <= 0)
			continue;
		// A hall restored from the level file comes back with live-looking slots that no
		// longer stand on the map: LoadLevel() fills Monsters[] but leaves dMonster empty
		// there, so 186 "alive" ghosts blocked the stairs on a swept floor 4. A monster
		// counts only when its own tile marker points at it (dMonster holds i + 1, negated
		// while it moves).
		const WorldTilePosition &tile = monster.position.tile;
		if (tile.x < 0 || tile.y < 0 || tile.x >= MAXDUNX || tile.y >= MAXDUNY)
			continue;
		const int marker = dMonster[tile.x][tile.y];
		const int self = static_cast<int>(i) + 1;
		if (marker != self && -marker != self)
			continue;
		alive++;
	}
	return alive;
}

/** Arena: how many monsters of the summoned boss wave still stand in the hall (same
 *  marker-validated count as ArenaLiveMonsters, filtered to the wave). The red portal
 *  opens on this count, not on the hall's: the handful of ordinary monsters left standing
 *  when the wave rose must not be able to bar the way down from across the hall. */
int ArenaWaveAlive()
{
	int alive = 0;
	for (size_t i = 0; i < MaxMonsters; i++) {
		const Monster &monster = Monsters[i];
		if (monster.isInvalid || monster.hitPoints <= 0 || (monster.flags & MFLAG_ARENA_WAVE) == 0)
			continue;
		const WorldTilePosition &tile = monster.position.tile;
		if (tile.x < 0 || tile.y < 0 || tile.x >= MAXDUNX || tile.y >= MAXDUNY)
			continue;
		const int marker = dMonster[tile.x][tile.y];
		const int self = static_cast<int>(i) + 1;
		if (marker != self && -marker != self)
			continue;
		alive++;
	}
	return alive;
}
} // namespace

/** Arena: the stairs-down landing left by PlaceArenaStairsDown (megatile origin). */
WorldTilePosition gArenaStairsGrid {};

/** Arena: hall tile the hero has to step on to go down. gArenaStairsGrid is the megatile
 *  origin of the STAIRSDOWN miniset, and `megaToWorld() + {3,3}` is its landing tile. */
Point ArenaStairsMouth()
{
	// The landing of the STAIRSDOWN miniset sits three tiles in from the megatile origin in
	// world-tile space: `megaToWorld()` adds the 16-tile view offset the dungeon uses, and
	// { 3, 3 } is where the cathedral itself spawns a hero arriving by stairs. The old
	// `grid * 2 + 3` dropped that offset and named a plain floor tile two megatiles away,
	// so the bot walked to the wrong place and never stood on the staircase.
	const Point base { static_cast<int>(gArenaStairsGrid.x), static_cast<int>(gArenaStairsGrid.y) };
	return base.megaToWorld() + Displacement { 3, 3 };
}

/** Arena: the single landing tile the hero has to stand on to take the stairs. */
bool ArenaOnStairs(Point tile)
{
	return tile == ArenaStairsMouth();
}

bool ArenaStairsTile(Point tile)
{
	return gbArenaStairsUp && ArenaOnStairs(tile);
}

void ArenaTick()
{
	if (!gbArenaMode || MyPlayer == nullptr)
		return;
	// Arena: death ends the run. The reload that follows restores the depth at 1 (see
	// ArenaLoadProgressFrom) while the boons stay in the hero's saved stats for ever.
	if (MyPlayer->_pmode == PM_DEATH)
		gArenaDeathRestart = true;
	// The hall is deliberately NOT lit wholesale any more: it is a dark field lit by
	// its candles and torches (and the hero's own light), like a dungeon floor.
	{
		static bool arenaFirstTick = true;
		if (arenaFirstTick) {
			arenaFirstTick = false;
			int marked = 0;
			int lit = 0;
			int farCount = 0;
			const int heroX = MyPlayer->position.tile.x;
			const int heroY = MyPlayer->position.tile.y;
			for (int x = 0; x < MAXDUNX; x++) {
				for (int y = 0; y < MAXDUNY; y++) {
					if (HasAnyOf(dFlags[x][y], DungeonFlag::Lit))
						lit++;
					if (dMonster[x][y] == 0)
						continue;
					marked++;
					int dx = x - heroX;
					int dy = y - heroY;
					if (dx < 0)
						dx = -dx;
					if (dy < 0)
						dy = -dy;
					if (dx > 15 || dy > 15)
						farCount++;
				}
			}
			bot::TraceFmt("dbg: arena light lit=%d far=%d active=%d marked=%d", lit, farCount, static_cast<int>(ActiveMonsterCount), marked);
		}
		static int arenaBeat = 0;
		if (++arenaBeat % 200 == 0) {
			int marked = 0;
			int live = 0;
			for (int x = 0; x < MAXDUNX; x++)
				for (int y = 0; y < MAXDUNY; y++)
					if (dMonster[x][y] != 0)
						marked++;
			for (int i = 0; i < MaxMonsters; i++) {
				if (Monsters[i].hitPoints > 0)
					live++;
			}
			bot::TraceFmt("arena: beat %d active=%d arena=%d marked=%d livehp=%d hero=(%d,%d) portal=%d", arenaBeat, static_cast<int>(ActiveMonsterCount), ArenaLiveMonsters(), marked, live, MyPlayer->position.tile.x, MyPlayer->position.tile.y, gbArenaPortalUp ? 1 : 0);
		}
	}
	if (leveltype == DTYPE_TOWN)
		return;
	// Arena: entering a hall whose depth has not drafted yet (a fresh run, or the step
	// through the red portal) - the world freezes on the three cards until one is taken.
	if (gArenaRunHall >= 1 && gArenaRunHall != gArenaDraftedDepth && MyPlayer->_pmode == PM_STAND) {
		gArenaDraftedDepth = gArenaRunHall;
		ArenaOpenDraft();
	}
	// Arena: the keeper's trade line was spoken - open his counter now that the text
	// window is closed, while the hero still stands at it.
	if (gArenaShopPending && !qtextflag) {
		gArenaShopPending = false;
		const Point npcTile = ArenaNpcTile();
		if (npcTile.x >= 0 && MyPlayer->position.tile.WalkingDistance(npcTile) <= 4) {
			bot::TraceFmt("arena: keeper opens his counter");
			StartStore(TalkID::Smith);
		}
	}
	// Arena: remember the hall so the way back from town can be rebuilt even when the trip
	// started before the hall was cleared (ArenaReturnToHall).
	gArenaReturnLevel = currlevel;
	gArenaReturnLtype = leveltype;
	// Arena: the town portal opens together with the staircase (see below); it is the
	// way back to town for potions and selling loot. If it is gone (used or expired),
	// forget it - the gate below reopens it once the hall is cleared.
	if (gbArenaPortalUp && !ArenaPortalMissileAlive())
		gbArenaPortalUp = false;
	// Arena: the passive upkeep - Troll Blood and Mana Spring trickle, and the Sun
	// Relic's nova every few seconds. The trickle is wall-clock based (the tick rate
	// is the render loop's, not a fixed 20 Hz), in milli-units of a 1/64 point.
	{
		static int regenAccHp = 0;
		static int regenAccMp = 0;
		static uint32_t lastUpkeepMs = SDL_GetTicks();
		static uint32_t lastNovaMs = 0;
		const ArenaPassives passives = ArenaGetPassives();
		const uint32_t nowMs = SDL_GetTicks();
		uint32_t elapsedMs = nowMs - lastUpkeepMs;
		lastUpkeepMs = nowMs;
		if (elapsedMs > 250)
			elapsedMs = 250; // a pause or a long load must not bank a huge trickle
		if (passives.regenHpPerSec > 0 && MyPlayer->_pHitPoints > 0 && MyPlayer->_pHitPoints < MyPlayer->_pMaxHP) {
			regenAccHp += passives.regenHpPerSec * 64 * static_cast<int>(elapsedMs);
			const int heal = regenAccHp / 1000;
			regenAccHp -= heal * 1000;
			if (heal > 0) {
				MyPlayer->_pHitPoints = std::min(MyPlayer->_pMaxHP, MyPlayer->_pHitPoints + heal);
				MyPlayer->_pHPBase = std::min(MyPlayer->_pMaxHPBase, MyPlayer->_pHPBase + heal);
			}
		}
		if (passives.regenMpPerSec > 0 && MyPlayer->_pMana > 0 && MyPlayer->_pMana < MyPlayer->_pMaxMana) {
			regenAccMp += passives.regenMpPerSec * 64 * static_cast<int>(elapsedMs);
			const int gain = regenAccMp / 1000;
			regenAccMp -= gain * 1000;
			if (gain > 0) {
				MyPlayer->_pMana = std::min(MyPlayer->_pMaxMana, MyPlayer->_pMana + gain);
				MyPlayer->_pManaBase = std::min(MyPlayer->_pMaxManaBase, MyPlayer->_pManaBase + gain);
			}
		}
		if (passives.novaCards > 0 && MyPlayer->_pHitPoints > 0 && nowMs - lastNovaMs >= 4500) {
			lastNovaMs = nowMs;
			const int damage = (10 + MyPlayer->getCharacterLevel() * 2 + passives.novaCards * 8) << 6;
			const Point at = MyPlayer->position.tile;
			for (size_t i = 0; i < MaxMonsters; i++) {
				Monster &monster = Monsters[i];
				// The keeper and the hero's own friends are never nova targets.
				if (monster.isInvalid || monster.hitPoints <= 0 || (monster.flags & MFLAG_ARENA_NPC) != 0 || monster.isPlayerMinion())
					continue;
				const int dx = std::abs(monster.position.tile.x - at.x);
				const int dy = std::abs(monster.position.tile.y - at.y);
				if (std::max(dx, dy) <= 3)
					ApplyMonsterDamage(DamageType::Fire, monster, damage, MyPlayer);
			}
		}
	}
	// Arena: the last handful of hall monsters calls the boss. Nine or fewer standing
	// monsters is the tell (the same count that used to open the stairs): the wave rises
	// around the hero and its loot becomes the hall's only loot.
	if (!gArenaBossSummoned && ArenaLiveMonsters() < ArenaLootThreshold) {
		const int summoned = ArenaSummonBoss();
		if (summoned >= 0 || summoned == -1) {
			gArenaBossSummoned = true;
			bot::TraceFmt("arena: hall %d (depth %d) boss wave summoned (type %d)", currlevel, gArenaRunHall, summoned);
		}
	}
	// Arena: no staircase any more -- the red portal below is the way down. The last
	// hall monsters are simply left standing; the boss wave ends the hall.
	// Arena: once the boss wave is dead the red portal to the next hall opens beside
	// the hero. The cleared-hall key keeps its old job: a town trip must not rebuild
	// a swept hall.
	if (gArenaBossSummoned && !gbArenaPortalUp && ArenaWaveAlive() == 0) {
		ArenaOpenPortal();
		gArenaClearedKey = currlevel * 100 + static_cast<int>(sgGameInitInfo.nDifficulty);
		if (gbArenaPortalUp)
			bot::TraceFmt("arena: hall %d boss dead, red portal at %d,%d", currlevel, gArenaPortalPos.x, gArenaPortalPos.y);
	}
	if (gArenaBossSummoned && gbArenaPortalUp && MyPlayer->_pmode == PM_STAND && MyPlayer->position.tile == gArenaPortalPos) {
		// Arena: stepping into the red portal moves on to the next hall of the endless
		// run. The physical hall cycles 1..15 and the difficulty climbs its three steps
		// (the hall monsters and uniques scale with both), but the depth counter just
		// grows: boss ladder and loot key off it for ever.
		gArenaRunHall++;
		const int difficulty = std::min(static_cast<int>(DIFF_HELL), (gArenaRunHall - 1) / ArenaFloors);
		sgGameInitInfo.nDifficulty = static_cast<_difficulty>(difficulty);
		const int nextHall = (gArenaRunHall - 1) % ArenaFloors + 1;
		bot::TraceFmt("arena: red portal entered, depth %d hall %d difficulty %d", gArenaRunHall, nextHall, difficulty);
		StartNewLvl(*MyPlayer, interface_mode::WM_DIABNEXTLVL, nextHall);
		return;
	}
}

/** Arena: true while the hero stands in a hall whose monsters are already dead
 *  (the staircase is placed and only the town trip is left). */
bool ArenaFloorCleared()
{
	return gArenaClearedKey == currlevel * 100 + static_cast<int>(sgGameInitInfo.nDifficulty);
}

void ArenaOnNewFloor()
{
	gbArenaPortalUp = false;
	gbArenaStairsUp = false;
	gArenaBossSummoned = false;
	gArenaNpcIndex = -1;
	gArenaShopPending = false;
}

/** Arena: put the way back into Portals[] before the town level lays its pads down.
 *  A trip that started from the hall proper already has a live portal entry, and
 *  rebuilding it would move the pad under the hero's feet; only a missing or stale
 *  entry is replaced. Without this the town has no pad at all and the run is over. */
void ArenaReturnToHall()
{
	if (gArenaReturnLevel <= 0)
		return;
	for (int i = 0; i < MAXPORTAL; i++) {
		if (!Portals[i].open || Portals[i].level != gArenaReturnLevel)
			continue;
		if (Portals[i].ltype == gArenaReturnLtype || Portals[i].setlvl)
			return;
	}
	ActivatePortal(*MyPlayer, gArenaPortalPos, gArenaReturnLevel, gArenaReturnLtype, false);
	bot::TraceFmt("arena: town portal back to hall %d registered", gArenaReturnLevel);
}

Point ArenaPortalTarget()
{
	// In town the hall tile is meaningless. In the hall the bot only ever walks to the
	// red portal once it stands open -- never to a town portal: the arena has none.
	if (leveltype == DTYPE_TOWN || !gbArenaMode)
		return { -1, -1 };
	return gbArenaPortalUp ? gArenaPortalPos : Point { -1, -1 };
}

int ArenaRunHall()
{
	return gArenaRunHall;
}

void ArenaLoadProgressFrom(int depth)
{
	if (gArenaDeathRestart) {
		// Death ended the run: the depth restarts at the first hall (the boons stay -
		// they are kept in the saved base stats and their own archive member).
		gArenaDeathRestart = false;
		depth = 1;
		gArenaDraftedDepth = 0;
	} else {
		// A plain load resumes mid-run: no draft for the hall already entered.
		gArenaDraftedDepth = depth;
	}
	gArenaRunHall = depth;
	if (gbArenaMode)
		bot::StartRuntimeBot();
}

int ArenaBoostCountOf(int boost)
{
	return (boost >= 0 && boost < ArenaBoostCount) ? gArenaBoostCounts[boost] : 0;
}

void ArenaResetBoosts()
{
	for (int &count : gArenaBoostCounts)
		count = 0;
	gArenaCheatUsed = 0;
}

void ArenaLoadBoosts(const std::byte *data, int count, int cheatUsed)
{
	// Counts only: the hero's saved base stats already carry the boosts themselves.
	// Zero first: a shorter member (an older save) must not leave a previous hero's
	// later cards standing.
	for (int &count : gArenaBoostCounts)
		count = 0;
	const auto *bytes = reinterpret_cast<const unsigned char *>(data);
	const int n = std::min(count, static_cast<int>(ArenaBoostCount));
	for (int i = 0; i < n; i++) {
		const unsigned char *p = bytes + i * 4;
		gArenaBoostCounts[i] = static_cast<int>((p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]);
	}
	gArenaCheatUsed = std::max(0, cheatUsed);
}

int ArenaCheatUsedOf()
{
	return gArenaCheatUsed;
}

ArenaPassives ArenaGetPassives()
{
	ArenaPassives passives;
	const auto &count = [](ArenaBoost boost) { return gArenaBoostCounts[boost]; };
	passives.flatDam = count(ArenaBoostFlatDam) * 2 + count(ArenaBoostFlatDamBig) * 4;
	passives.dmgAmpPct = count(ArenaBoostDmgAmp) * 12;
	passives.critPct = count(ArenaBoostCrit) * 6;
	passives.lifestealPct = count(ArenaBoostLifesteal) * 4;
	passives.reductionPct = std::min(60, count(ArenaBoostReduce) * 8);
	passives.bloodHunter = count(ArenaBoostCrit) >= 1 && count(ArenaBoostLifesteal) >= 1;
	passives.inferno = count(ArenaBoostDmgAmp) >= 1 && count(ArenaBoostBoomKill) >= 1;
	passives.immortalCombo = count(ArenaBoostPhoenix) >= 1 && count(ArenaBoostRegenHp) >= 1;
	const bool archmage = count(ArenaBoostSpell) >= 2 && count(ArenaBoostFreeCast) >= 1;
	passives.freeCastPct = std::min(80, count(ArenaBoostFreeCast) * 15 + (archmage ? 5 : 0));
	passives.potionDropBonusPct = std::min(55, count(ArenaBoostPotionDrop) * 12);
	passives.boomPct = count(ArenaBoostBoomKill) * 18 + (passives.inferno ? 10 : 0);
	passives.novaCards = count(ArenaBoostNova);
	passives.regenHpPerSec = count(ArenaBoostRegenHp) * 2;
	passives.regenMpPerSec = count(ArenaBoostRegenMp) * 2;
	passives.resistAll = count(ArenaBoostResWard) * 3 + count(ArenaBoostAegis) * 10;
	passives.midasCards = count(ArenaBoostMidas);
	passives.cheatCharges = std::max(0, count(ArenaBoostPhoenix) - gArenaCheatUsed);
	return passives;
}

void ArenaApplyStatPassives(Player &player)
{
	const ArenaPassives passives = ArenaGetPassives();
	player._pDamageMod += passives.flatDam;
	const int resist = std::min(passives.resistAll, 75);
	if (resist > 0) {
		player._pMagResist = std::min(75, player._pMagResist + resist);
		player._pFireResist = std::min(75, player._pFireResist + resist);
		player._pLghtResist = std::min(75, player._pLghtResist + resist);
	}
}

bool ArenaConsumeCheatDeath()
{
	if (ArenaGetPassives().cheatCharges <= 0)
		return false;
	gArenaCheatUsed++;
	bot::TraceFmt("arena: a phoenix feather burns (%d left)", ArenaGetPassives().cheatCharges);
	return true;
}

void ArenaOnKillExplosion(const Monster &monster, const Player &player)
{
	if (!gbArenaMode || &player != MyPlayer)
		return;
	static int boomDepth = 0;
	if (boomDepth > 0)
		return; // an explosion's kills do not chain - one loud bang per corpse
	const ArenaPassives passives = ArenaGetPassives();
	if (passives.boomPct <= 0 || GenerateRnd(100) >= passives.boomPct)
		return;
	boomDepth++;
	const int damage = (10 + MyPlayer->getCharacterLevel() * 2 + std::max(static_cast<int>(currlevel), ArenaRunHall()) * 6) << 6;
	const Point at = monster.position.tile;
	for (size_t i = 0; i < MaxMonsters; i++) {
		Monster &other = Monsters[i];
		// The keeper and the hero's own friends are never splash targets.
		if (other.isInvalid || other.hitPoints <= 0 || &other == &monster || (other.flags & MFLAG_ARENA_NPC) != 0 || other.isPlayerMinion())
			continue;
		const int dx = std::abs(other.position.tile.x - at.x);
		const int dy = std::abs(other.position.tile.y - at.y);
		if (std::max(dx, dy) <= 2)
			ApplyMonsterDamage(DamageType::Fire, other, damage, MyPlayer);
	}
	boomDepth--;
}

std::string ArenaBoonsSummary()
{
	const int str = gArenaBoostCounts[ArenaBoostStr] * 2 + gArenaBoostCounts[ArenaBoostAll] * 2 + gArenaBoostCounts[ArenaBoostAllBig] * 4 + gArenaBoostCounts[ArenaBoostElixirStr] * 3;
	const int dex = gArenaBoostCounts[ArenaBoostDex] * 2 + gArenaBoostCounts[ArenaBoostAll] * 2 + gArenaBoostCounts[ArenaBoostAllBig] * 4 + gArenaBoostCounts[ArenaBoostElixirDex] * 3;
	const int mag = gArenaBoostCounts[ArenaBoostMag] * 2 + gArenaBoostCounts[ArenaBoostAll] * 2 + gArenaBoostCounts[ArenaBoostAllBig] * 4 + gArenaBoostCounts[ArenaBoostElixirMag] * 3;
	const int vit = gArenaBoostCounts[ArenaBoostVit] * 2 + gArenaBoostCounts[ArenaBoostAll] * 2 + gArenaBoostCounts[ArenaBoostAllBig] * 4 + gArenaBoostCounts[ArenaBoostElixirVit] * 3;
	const int hp = gArenaBoostCounts[ArenaBoostHp] * 15 + gArenaBoostCounts[ArenaBoostHpBig] * 40 + gArenaBoostCounts[ArenaBoostHpHuge] * 80;
	const int mp = gArenaBoostCounts[ArenaBoostMp] * 15 + gArenaBoostCounts[ArenaBoostMpBig] * 40;
	const int spl = gArenaBoostCounts[ArenaBoostSpell];
	const int wpn = gArenaBoostCounts[ArenaBoostWeapon] + gArenaBoostCounts[ArenaBoostWeaponBig];
	const ArenaPassives passives = ArenaGetPassives();
	if (str == 0 && dex == 0 && mag == 0 && vit == 0 && hp == 0 && mp == 0 && spl == 0 && wpn == 0
	    && passives.flatDam == 0 && passives.dmgAmpPct == 0 && passives.critPct == 0 && passives.lifestealPct == 0
	    && passives.reductionPct == 0 && passives.freeCastPct == 0 && passives.potionDropBonusPct == 0
	    && passives.boomPct == 0 && passives.novaCards == 0 && passives.regenHpPerSec == 0 && passives.regenMpPerSec == 0
	    && passives.resistAll == 0 && passives.midasCards == 0 && passives.cheatCharges == 0)
		return "";
	std::string out = "Boons";
	const auto add = [&out](const char *tag, int value) {
		if (value != 0)
			out += fmt::format(" {}+{}", tag, value);
	};
	add("STR", str);
	add("DEX", dex);
	add("MAG", mag);
	add("VIT", vit);
	add("HP", hp);
	add("MP", mp);
	add("SPL", spl);
	add("WPN", wpn);
	if (passives.flatDam > 0)
		out += fmt::format(" DMG+{}", passives.flatDam);
	if (passives.dmgAmpPct > 0)
		out += fmt::format(" AMP+{}%", passives.dmgAmpPct);
	if (passives.critPct > 0)
		out += fmt::format(" CRT+{}%", passives.critPct);
	if (passives.lifestealPct > 0)
		out += fmt::format(" LS+{}%", passives.lifestealPct);
	if (passives.reductionPct > 0)
		out += fmt::format(" RED-{}%", passives.reductionPct);
	if (passives.boomPct > 0)
		out += fmt::format(" BOM+{}%", passives.boomPct);
	if (passives.novaCards > 0)
		out += fmt::format(" NOVA{}", passives.novaCards);
	if (passives.regenHpPerSec > 0)
		out += fmt::format(" REG+{}/s", passives.regenHpPerSec);
	if (passives.freeCastPct > 0)
		out += fmt::format(" FRE+{}%", passives.freeCastPct);
	if (passives.cheatCharges > 0)
		out += fmt::format(" PHX{}", passives.cheatCharges);
	if (passives.midasCards > 0)
		out += fmt::format(" MIDS{}", passives.midasCards);
	if (out.size() > 52)
		out.resize(52);
	return out;
}

bool ArenaDraftOpen()
{
	return gArenaDraftOpen;
}

void ArenaDraftDraw(const Surface &out)
{
	ArenaDraftDrawImpl(out);
}

Point ArenaNpcTile()
{
	if (gArenaNpcIndex < 0 || gArenaNpcIndex >= MaxMonsters)
		return { -1, -1 };
	const Monster &keeper = Monsters[gArenaNpcIndex];
	if (keeper.isInvalid || keeper.hitPoints <= 0)
		return { -1, -1 };
	return keeper.position.tile;
}

void ArenaArmNpcShop()
{
	gArenaShopPending = true;
}

uint32_t DungeonSeeds[NUMLEVELS];
std::optional<uint32_t> LevelSeeds[NUMLEVELS];
Point MousePosition;
bool gbSkipMenu;
uint32_t gbSeed;
bool gbSeedNeedSet;
bool gbRunGame;
bool gbRunGameResult;
bool ReturnToMainMenu;
/** Enable updating of player character, set to false once Diablo dies */
bool gbProcessPlayers;
bool gbLoadGame;
bool cineflag;
int PauseMode;
clicktype sgbMouseDown;
uint16_t gnTickDelay = 50;
char gszProductName[64] = "DevilutionX vUnknown";

#ifdef _DEBUG
bool DebugDisableNetworkTimeout = false;
std::vector<std::string> DebugCmdsFromCommandLine;
#endif
GameLogicStep gGameLogicStep = GameLogicStep::None;

/** This and the following mouse variables are for handling in-game click-and-hold actions */
MouseActionType LastMouseButtonAction = MouseActionType::None;

// Controller support: Actions to run after updating the cursor state.
// Defined in SourceX/controls/plctrls.cpp.
extern void plrctrls_after_check_curs_move();
extern void plrctrls_every_frame();
extern void plrctrls_after_game_logic();

namespace {

char gszVersionNumber[64] = "internal version unknown";

bool gbGameLoopStartup;
bool forceSpawn;
bool forceDiablo;
int sgnTimeoutCurs;
bool gbShowIntro = true;
/** To know if these things have been done when we get to the diablo_deinit() function */
bool was_archives_init = false;
/** To know if surfaces have been initialized or not */
bool was_window_init = false;
bool was_ui_init = false;

void StartGame(interface_mode uMsg)
{
	CalcViewportGeometry();
	cineflag = false;
	InitCursor();
#ifdef _DEBUG
	LoadDebugGFX();
#endif
	assert(HeadlessMode || ghMainWnd);
	music_stop();
	InitMonsterHealthBar();
	InitXPBar();
	ShowProgress(uMsg);
	TraceStage("game: progress shown");
	gmenu_init_menu();
	InitLevelCursor();
	TraceStage("game: menu+cursor ready");
	sgnTimeoutCurs = CURSOR_NONE;
	sgbMouseDown = CLICK_NONE;
	LastMouseButtonAction = MouseActionType::None;
}

void FreeGame()
{
	FreeMonsterHealthBar();
	FreeXPBar();
	FreeControlPan();
	FreeInvGFX();
	FreeGMenu();
	FreeQuestText();
	FreeInfoBoxGfx();
	FreeStoreMem();

	for (Player &player : Players)
		ResetPlayerGFX(player);

	FreeCursor();
#ifdef _DEBUG
	FreeDebugGFX();
#endif
	FreeGameMem();
	stream_stop();
	music_stop();
}

bool ProcessInput()
{
	if (PauseMode == 2) {
		return false;
	}

	plrctrls_every_frame();

	if (!gbIsMultiplayer && gmenu_is_active()) {
		RedrawViewport();
		return false;
	}

	if (!gmenu_is_active() && sgnTimeoutCurs == CURSOR_NONE) {
#ifdef __vita__
		FinishSimulatedMouseClicks(MousePosition);
#endif
		CheckCursMove();
		plrctrls_after_check_curs_move();
		RepeatMouseAction();
	}

	return true;
}

void LeftMouseCmd(bool bShift)
{
	bool bNear;

	assert(!GetMainPanel().contains(MousePosition));

	if (leveltype == DTYPE_TOWN) {
		CloseGoldWithdraw();
		CloseStash();
		if (pcursitem != -1 && pcurs == CURSOR_HAND)
			NetSendCmdLocParam1(true, invflag ? CMD_GOTOGETITEM : CMD_GOTOAGETITEM, cursPosition, pcursitem);
		if (pcursmonst != -1)
			NetSendCmdLocParam1(true, CMD_TALKXY, cursPosition, pcursmonst);
		if (pcursitem == -1 && pcursmonst == -1 && PlayerUnderCursor == nullptr) {
			LastMouseButtonAction = MouseActionType::Walk;
			NetSendCmdLoc(MyPlayerId, true, CMD_WALKXY, cursPosition);
		}
		return;
	}

	Player &myPlayer = *MyPlayer;
	bNear = myPlayer.position.tile.WalkingDistance(cursPosition) < 2;
	if (pcursitem != -1 && pcurs == CURSOR_HAND && !bShift) {
		NetSendCmdLocParam1(true, invflag ? CMD_GOTOGETITEM : CMD_GOTOAGETITEM, cursPosition, pcursitem);
	} else if (ObjectUnderCursor != nullptr && !ObjectUnderCursor->IsDisabled() && (!bShift || (bNear && ObjectUnderCursor->_oBreak == 1))) {
		LastMouseButtonAction = MouseActionType::OperateObject;
		NetSendCmdLoc(MyPlayerId, true, pcurs == CURSOR_DISARM ? CMD_DISARMXY : CMD_OPOBJXY, cursPosition);
	} else if (myPlayer.UsesRangedWeapon()) {
		if (bShift) {
			LastMouseButtonAction = MouseActionType::Attack;
			NetSendCmdLoc(MyPlayerId, true, CMD_RATTACKXY, cursPosition);
		} else if (pcursmonst != -1) {
			if (CanTalkToMonst(Monsters[pcursmonst])) {
				NetSendCmdParam1(true, CMD_ATTACKID, pcursmonst);
			} else {
				LastMouseButtonAction = MouseActionType::AttackMonsterTarget;
				NetSendCmdParam1(true, CMD_RATTACKID, pcursmonst);
			}
		} else if (PlayerUnderCursor != nullptr && !myPlayer.friendlyMode) {
			LastMouseButtonAction = MouseActionType::AttackPlayerTarget;
			NetSendCmdParam1(true, CMD_RATTACKPID, PlayerUnderCursor->getId());
		}
	} else {
		if (bShift) {
			if (pcursmonst != -1) {
				if (CanTalkToMonst(Monsters[pcursmonst])) {
					NetSendCmdParam1(true, CMD_ATTACKID, pcursmonst);
				} else {
					LastMouseButtonAction = MouseActionType::Attack;
					NetSendCmdLoc(MyPlayerId, true, CMD_SATTACKXY, cursPosition);
				}
			} else {
				LastMouseButtonAction = MouseActionType::Attack;
				NetSendCmdLoc(MyPlayerId, true, CMD_SATTACKXY, cursPosition);
			}
		} else if (pcursmonst != -1) {
			LastMouseButtonAction = MouseActionType::AttackMonsterTarget;
			NetSendCmdParam1(true, CMD_ATTACKID, pcursmonst);
		} else if (PlayerUnderCursor != nullptr && !myPlayer.friendlyMode) {
			LastMouseButtonAction = MouseActionType::AttackPlayerTarget;
			NetSendCmdParam1(true, CMD_ATTACKPID, PlayerUnderCursor->getId());
		}
	}
	if (!bShift && pcursitem == -1 && ObjectUnderCursor == nullptr && pcursmonst == -1 && PlayerUnderCursor == nullptr) {
		LastMouseButtonAction = MouseActionType::Walk;
		NetSendCmdLoc(MyPlayerId, true, CMD_WALKXY, cursPosition);
	}
}

bool TryOpenDungeonWithMouse()
{
	if (leveltype != DTYPE_TOWN)
		return false;

	Item &holdItem = MyPlayer->HoldItem;
	if (holdItem.IDidx == IDI_RUNEBOMB && OpensHive(cursPosition))
		OpenHive();
	else if (holdItem.IDidx == IDI_MAPOFDOOM && OpensGrave(cursPosition))
		OpenGrave();
	else
		return false;

	NewCursor(CURSOR_HAND);
	return true;
}

void LeftMouseDown(uint16_t modState)
{
	LastMouseButtonAction = MouseActionType::None;

	if (gmenu_left_mouse(true))
		return;

	if (CheckMuteButton())
		return;

	if (sgnTimeoutCurs != CURSOR_NONE)
		return;

	if (MyPlayerIsDead) {
		CheckMainPanelButtonDead();
		return;
	}

	if (PauseMode == 2) {
		return;
	}
	// The bot status field is clickable: it opens the event log panel, and while that panel is
	// open it takes the clicks (the Copy button, or a click outside to close it).
	if (bot::HandleLogPanelClick(MousePosition))
		return;
	if (bot::HandleFloorHudClick(MousePosition))
		return;
	if (bot::IsInfoFieldClick(MousePosition)) {
		bot::ToggleLogPanel();
		return;
	}
	if (DoomFlag) {
		doom_close();
		return;
	}

	if (SpellSelectFlag) {
		SetSpell();
		return;
	}

	if (ActiveStore != TalkID::None) {
		CheckStoreBtn();
		return;
	}

	const bool isShiftHeld = (modState & KMOD_SHIFT) != 0;
	const bool isCtrlHeld = (modState & KMOD_CTRL) != 0;

	if (!GetMainPanel().contains(MousePosition)) {
		if (!gmenu_is_active() && !TryIconCurs()) {
			if (QuestLogIsOpen && GetLeftPanel().contains(MousePosition)) {
				QuestlogESC();
			} else if (qtextflag) {
				qtextflag = false;
				stream_stop();
			} else if (CharFlag && GetLeftPanel().contains(MousePosition)) {
				CheckChrBtns();
			} else if (invflag && GetRightPanel().contains(MousePosition)) {
				if (!DropGoldFlag)
					CheckInvItem(isShiftHeld, isCtrlHeld);
			} else if (IsStashOpen && GetLeftPanel().contains(MousePosition)) {
				if (!IsWithdrawGoldOpen)
					CheckStashItem(MousePosition, isShiftHeld, isCtrlHeld);
				CheckStashButtonPress(MousePosition);
			} else if (SpellbookFlag && GetRightPanel().contains(MousePosition)) {
				CheckSBook();
			} else if (!MyPlayer->HoldItem.isEmpty()) {
				if (!TryOpenDungeonWithMouse()) {
					Point currentPosition = MyPlayer->position.tile;
					std::optional<Point> itemTile = FindAdjacentPositionForItem(currentPosition, GetDirection(currentPosition, cursPosition));
					if (itemTile) {
						NetSendCmdPItem(true, CMD_PUTITEM, *itemTile, MyPlayer->HoldItem);
						NewCursor(CURSOR_HAND);
					}
				}
			} else {
				CheckLevelButton();
				if (!LevelButtonDown)
					LeftMouseCmd(isShiftHeld);
			}
		}
	} else {
		if (!ChatFlag && !DropGoldFlag && !IsWithdrawGoldOpen && !gmenu_is_active())
			CheckInvScrn(isShiftHeld, isCtrlHeld);
		CheckMainPanelButton();
		CheckStashButtonPress(MousePosition);
		if (pcurs > CURSOR_HAND && pcurs < CURSOR_FIRSTITEM)
			NewCursor(CURSOR_HAND);
	}
}

void LeftMouseUp(uint16_t modState)
{
	gmenu_left_mouse(false);
	CheckMuteButtonUp();
	if (MainPanelButtonDown)
		CheckMainPanelButtonUp();
	CheckStashButtonRelease(MousePosition);
	if (CharPanelButtonActive) {
		const bool isShiftHeld = (modState & KMOD_SHIFT) != 0;
		ReleaseChrBtns(isShiftHeld);
	}
	if (LevelButtonDown)
		CheckLevelButtonUp();
	if (ActiveStore != TalkID::None)
		ReleaseStoreBtn();
}

void RightMouseDown(bool isShiftHeld)
{
	LastMouseButtonAction = MouseActionType::None;

	if (gmenu_is_active() || sgnTimeoutCurs != CURSOR_NONE || PauseMode == 2 || MyPlayer->_pInvincible) {
		return;
	}

	if (qtextflag) {
		qtextflag = false;
		stream_stop();
		return;
	}

	if (DoomFlag) {
		doom_close();
		return;
	}
	if (ActiveStore != TalkID::None)
		return;
	if (SpellSelectFlag) {
		SetSpell();
		return;
	}
	if (SpellbookFlag && GetRightPanel().contains(MousePosition))
		return;
	if (TryIconCurs())
		return;
	if (pcursinvitem != -1 && UseInvItem(pcursinvitem))
		return;
	if (pcursstashitem != StashStruct::EmptyCell && UseStashItem(pcursstashitem))
		return;
	if (pcurs == CURSOR_HAND) {
		CheckPlrSpell(isShiftHeld);
	} else if (pcurs > CURSOR_HAND && pcurs < CURSOR_FIRSTITEM) {
		NewCursor(CURSOR_HAND);
	}
}

void ReleaseKey(SDL_Keycode vkey)
{
	remap_keyboard_key(&vkey);
	if (sgnTimeoutCurs != CURSOR_NONE)
		return;
	GetOptions().Keymapper.KeyReleased(vkey);
}

void ClosePanels()
{
	if (CanPanelsCoverView()) {
		if (!IsLeftPanelOpen() && IsRightPanelOpen() && MousePosition.x < 480 && MousePosition.y < GetMainPanel().position.y) {
			SetCursorPos(MousePosition + Displacement { 160, 0 });
		} else if (!IsRightPanelOpen() && IsLeftPanelOpen() && MousePosition.x > 160 && MousePosition.y < GetMainPanel().position.y) {
			SetCursorPos(MousePosition - Displacement { 160, 0 });
		}
	}
	CloseInventory();
	CloseCharPanel();
	SpellbookFlag = false;
	QuestLogIsOpen = false;
}

void PressKey(SDL_Keycode vkey, uint16_t modState)
{
	Options &options = GetOptions();
	remap_keyboard_key(&vkey);

	if (vkey == SDLK_UNKNOWN)
		return;

	if (gmenu_presskeys(vkey) || CheckKeypress(vkey)) {
		printf(">> %s:%d, not handled\n", __func__, __LINE__);
		return;
	}

	if (MyPlayerIsDead) {
		if (sgnTimeoutCurs != CURSOR_NONE) {
			return;
		}
		options.Keymapper.KeyPressed(vkey);
		if (vkey == SDLK_RETURN || vkey == SDLK_KP_ENTER) {
			if ((modState & KMOD_ALT) != 0) {
				options.Graphics.fullscreen.SetValue(!IsFullScreen());
				SaveOptions();
			} else {
				TypeChatMessage();
			}
		}
		if (vkey != SDLK_ESCAPE) {
			return;
		}
	}
	if (vkey == SDLK_ESCAPE) {
		if (!PressEscKey()) {
			LastMouseButtonAction = MouseActionType::None;
			gamemenu_on();
		}
		return;
	}

	if (DropGoldFlag) {
		control_drop_gold(vkey);
		return;
	}
	if (IsWithdrawGoldOpen) {
		WithdrawGoldKeyPress(vkey);
		return;
	}

	if (sgnTimeoutCurs != CURSOR_NONE) {
		return;
	}

	options.Keymapper.KeyPressed(vkey);

	if (PauseMode == 2) {
		if ((vkey == SDLK_RETURN || vkey == SDLK_KP_ENTER) && (modState & KMOD_ALT) != 0) {
			options.Graphics.fullscreen.SetValue(!IsFullScreen());
			SaveOptions();
		}
		return;
	}

	if (DoomFlag) {
		doom_close();
		return;
	}

	switch (vkey) {
	case SDLK_PLUS:
	case SDLK_KP_PLUS:
	case SDLK_EQUALS:
	case SDLK_KP_EQUALS:
		if (AutomapActive) {
			AutomapZoomIn();
		}
		return;
	case SDLK_MINUS:
	case SDLK_KP_MINUS:
	case SDLK_UNDERSCORE:
		if (AutomapActive) {
			AutomapZoomOut();
		}
		return;
#ifdef _DEBUG
	case SDLK_v:
		if ((modState & KMOD_SHIFT) != 0)
			NextDebugMonster();
		else
			GetDebugMonster();
		return;
#endif
	case SDLK_RETURN:
	case SDLK_KP_ENTER:
		if ((modState & KMOD_ALT) != 0) {
			options.Graphics.fullscreen.SetValue(!IsFullScreen());
			SaveOptions();
		} else if (ActiveStore != TalkID::None) {
			StoreEnter();
		} else if (QuestLogIsOpen) {
			QuestlogEnter();
		} else {
			TypeChatMessage();
		}
		return;
	case SDLK_UP:
		if (ActiveStore != TalkID::None) {
			StoreUp();
		} else if (QuestLogIsOpen) {
			QuestlogUp();
		} else if (HelpFlag) {
			HelpScrollUp();
		} else if (ChatLogFlag) {
			ChatLogScrollUp();
		} else if (AutomapActive) {
			AutomapUp();
		} else if (IsStashOpen) {
			Stash.PreviousPage();
		}
		return;
	case SDLK_DOWN:
		if (ActiveStore != TalkID::None) {
			StoreDown();
		} else if (QuestLogIsOpen) {
			QuestlogDown();
		} else if (HelpFlag) {
			HelpScrollDown();
		} else if (ChatLogFlag) {
			ChatLogScrollDown();
		} else if (AutomapActive) {
			AutomapDown();
		} else if (IsStashOpen) {
			Stash.NextPage();
		}
		return;
	case SDLK_PAGEUP:
		if (ActiveStore != TalkID::None) {
			StorePrior();
		} else if (ChatLogFlag) {
			ChatLogScrollTop();
		}
		return;
	case SDLK_PAGEDOWN:
		if (ActiveStore != TalkID::None) {
			StoreNext();
		} else if (ChatLogFlag) {
			ChatLogScrollBottom();
		}
		return;
	case SDLK_LEFT:
		if (AutomapActive && !ChatFlag)
			AutomapLeft();
		return;
	case SDLK_RIGHT:
		if (AutomapActive && !ChatFlag)
			AutomapRight();
		return;
	default:
		break;
	}
}

void HandleMouseButtonDown(Uint8 button, uint16_t modState)
{
	if (ActiveStore != TalkID::None && (button == SDL_BUTTON_X1
#if !SDL_VERSION_ATLEAST(2, 0, 0)
	        || button == 8
#endif
	        )) {
		StoreESC();
		return;
	}

	if (sgbMouseDown == CLICK_NONE) {
		switch (button) {
		case SDL_BUTTON_LEFT:
			sgbMouseDown = CLICK_LEFT;
			LeftMouseDown(modState);
			break;
		case SDL_BUTTON_RIGHT:
			sgbMouseDown = CLICK_RIGHT;
			RightMouseDown((modState & KMOD_SHIFT) != 0);
			break;
		default:
			GetOptions().Keymapper.KeyPressed(button | KeymapperMouseButtonMask);
			break;
		}
	}
}

void HandleMouseButtonUp(Uint8 button, uint16_t modState)
{
	if (sgbMouseDown == CLICK_LEFT && button == SDL_BUTTON_LEFT) {
		LastMouseButtonAction = MouseActionType::None;
		sgbMouseDown = CLICK_NONE;
		LeftMouseUp(modState);
	} else if (sgbMouseDown == CLICK_RIGHT && button == SDL_BUTTON_RIGHT) {
		LastMouseButtonAction = MouseActionType::None;
		sgbMouseDown = CLICK_NONE;
	} else {
		GetOptions().Keymapper.KeyReleased(static_cast<SDL_Keycode>(button | KeymapperMouseButtonMask));
	}
}

[[maybe_unused]] void LogUnhandledEvent(const char *name, int value)
{
	LogVerbose("Unhandled SDL event: {} {}", name, value);
}

void GameEventHandler(const SDL_Event &event, uint16_t modState)
{
	[[maybe_unused]] Options &options = GetOptions();
	StaticVector<ControllerButtonEvent, 4> ctrlEvents = ToControllerButtonEvents(event);
	for (ControllerButtonEvent ctrlEvent : ctrlEvents) {
		GameAction action;
		if (HandleControllerButtonEvent(event, ctrlEvent, action) && action.type == GameActionType_SEND_KEY) {
			if ((action.send_key.vk_code & KeymapperMouseButtonMask) != 0) {
				const unsigned button = action.send_key.vk_code & ~KeymapperMouseButtonMask;
				if (!action.send_key.up)
					HandleMouseButtonDown(static_cast<Uint8>(button), modState);
				else
					HandleMouseButtonUp(static_cast<Uint8>(button), modState);
			} else {
				if (!action.send_key.up)
					PressKey(static_cast<SDL_Keycode>(action.send_key.vk_code), modState);
				else
					ReleaseKey(static_cast<SDL_Keycode>(action.send_key.vk_code));
			}
		}
	}
	if (ctrlEvents.size() > 0 && ctrlEvents[0].button != ControllerButton_NONE) {
		return;
	}

#ifdef _DEBUG
	if (ConsoleHandleEvent(event)) {
		return;
	}
#endif

	if (IsChatActive() && HandleTalkTextInputEvent(event)) {
		return;
	}
	if (DropGoldFlag && HandleGoldDropTextInputEvent(event)) {
		return;
	}
	if (IsWithdrawGoldOpen && HandleGoldWithdrawTextInputEvent(event)) {
		return;
	}

	switch (event.type) {
	case SDL_KEYDOWN:
		PressKey(event.key.keysym.sym, modState);
		return;
	case SDL_KEYUP:
		ReleaseKey(event.key.keysym.sym);
		return;
	case SDL_MOUSEMOTION:
		if (ControlMode == ControlTypes::KeyboardAndMouse && invflag)
			InvalidateInventorySlot();
		MousePosition = { event.motion.x, event.motion.y };
		gmenu_on_mouse_move();
		return;
	case SDL_MOUSEBUTTONDOWN:
		MousePosition = { event.button.x, event.button.y };
		HandleMouseButtonDown(event.button.button, modState);
		return;
	case SDL_MOUSEBUTTONUP:
		MousePosition = { event.button.x, event.button.y };
		HandleMouseButtonUp(event.button.button, modState);
		return;
#if SDL_VERSION_ATLEAST(2, 0, 0)
	case SDL_MOUSEWHEEL:
		if (event.wheel.y > 0) { // Up
			if (ActiveStore != TalkID::None) {
				StoreUp();
			} else if (QuestLogIsOpen) {
				QuestlogUp();
			} else if (HelpFlag) {
				HelpScrollUp();
			} else if (ChatLogFlag) {
				ChatLogScrollUp();
			} else if (IsStashOpen) {
				Stash.PreviousPage();
			} else {
				options.Keymapper.KeyPressed(MouseScrollUpButton);
			}
		} else if (event.wheel.y < 0) { // down
			if (ActiveStore != TalkID::None) {
				StoreDown();
			} else if (QuestLogIsOpen) {
				QuestlogDown();
			} else if (HelpFlag) {
				HelpScrollDown();
			} else if (ChatLogFlag) {
				ChatLogScrollDown();
			} else if (IsStashOpen) {
				Stash.NextPage();
			} else {
				options.Keymapper.KeyPressed(MouseScrollDownButton);
			}
		} else if (event.wheel.x > 0) { // left
			options.Keymapper.KeyPressed(MouseScrollLeftButton);
		} else if (event.wheel.x < 0) { // right
			options.Keymapper.KeyPressed(MouseScrollRightButton);
		}
		break;
#endif
	default:
		if (IsCustomEvent(event.type)) {
			if (gbIsMultiplayer)
				pfile_write_hero();
			nthread_ignore_mutex(true);
			PaletteFadeOut(8);
			sound_stop();
			ShowProgress(GetCustomEvent(event));

			RedrawEverything();
			if (!HeadlessMode) {
				while (IsRedrawEverything()) {
					// In direct rendering mode with double/triple buffering, we need
					// to prepare all buffers before fading in.
					DrawAndBlit();
				}
			}

			LoadPWaterPalette();
			if (gbRunGame)
				PaletteFadeIn(8);
			nthread_ignore_mutex(false);
			gbGameLoopStartup = true;
			return;
		}
		MainWndProc(event);
		break;
	}
}

static _cmd_id AttributeToCmd(CharacterAttribute attr)
{
	switch (attr) {
	case CharacterAttribute::Strength:  return CMD_ADDSTR;
	case CharacterAttribute::Magic:     return CMD_ADDMAG;
	case CharacterAttribute::Dexterity: return CMD_ADDDEX;
	case CharacterAttribute::Vitality:  return CMD_ADDVIT;
	}
	app_fatal("AttributeToCmd: unknown attribute");
}

static bool
inject_sdl_events(uint32_t *old_keys, uint32_t new_keys,
				  uint32_t data1, uint32_t data2)
{
	unsigned int sdl_type, sdl_sym;
	SDL_Scancode sdl_scan;
	unsigned int diff, i;
	SDL_Event event;

	bool injected = false;

	diff = *old_keys ^ new_keys;
	*old_keys = new_keys;

	for (i = 0; i < sizeof(diff) * 8; i++) {
		unsigned int bit = (1 << i);
		if (!(diff & bit))
			continue;

		sdl_type = (new_keys & bit ? SDL_KEYDOWN : SDL_KEYUP);

		if (bit == RING_ENTRY_KEY_LEFT) {
			sdl_sym  = SDLK_LEFT;
			sdl_scan = SDL_SCANCODE_LEFT;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received LEFT\n", __func__);

		} else if (bit == RING_ENTRY_KEY_RIGHT) {
			sdl_sym  = SDLK_RIGHT;
			sdl_scan = SDL_SCANCODE_RIGHT;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received RIGHT\n", __func__);

		} else if (bit == RING_ENTRY_KEY_UP) {
			sdl_sym  = SDLK_UP;
			sdl_scan = SDL_SCANCODE_UP;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received UP\n", __func__);
		} else if (bit == RING_ENTRY_KEY_DOWN) {
			sdl_sym  = SDLK_DOWN;
			sdl_scan = SDL_SCANCODE_DOWN;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received DOWN\n", __func__);

		} else if (bit == RING_ENTRY_KEY_X) {
			sdl_sym  = SDLK_x;
			sdl_scan = SDL_SCANCODE_X;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received X\n", __func__);

		} else if (bit == RING_ENTRY_KEY_Y) {
			sdl_sym  = SDLK_y;
			sdl_scan = SDL_SCANCODE_Y;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received Y\n", __func__);

		} else if (bit == RING_ENTRY_KEY_A) {
			sdl_sym  = SDLK_a;
			sdl_scan = SDL_SCANCODE_A;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received A\n", __func__);

		} else if (bit == RING_ENTRY_KEY_B) {
			sdl_sym  = SDLK_b;
			sdl_scan = SDL_SCANCODE_B;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received B\n", __func__);

		} else if (bit == RING_ENTRY_KEY_SAVE) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN) {
				SaveGame();
				printf(">> %s: SAVE done\n", __func__);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_NEW) {
			// Pretend the NEW key was injected
			injected = true;
			if (sdl_type == SDL_KEYDOWN) {
				// Exit current game loop if new game is requested
				gbRunGame = false;
				gbSkipMenu = true;
				if (data1 & 1) {
					gbSeed = data2;
					gbSeedNeedSet = true;
				}
				gEpisodeDungeonLevel = static_cast<uint8_t>((data1 >> 1) & 0x1f);
			}
			if (sdl_type == SDL_KEYDOWN) {
				if (data1 & 1)
					printf(">> %s: received NEW with seed '%u', dungeon_level=%u\n", __func__, data2, gEpisodeDungeonLevel);
				else
					printf(">> %s: received NEW\n", __func__);
			}

			continue;
		} else if (bit == RING_ENTRY_KEY_LOAD) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN) {
				gamemenu_load_game(false);
				printf(">> %s: LOAD done\n", __func__);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_PAUSE) {
			sdl_sym  = SDLK_PAUSE;
			sdl_scan = SDL_SCANCODE_PAUSE;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received PAUSE\n", __func__);

		} else if (bit == RING_ENTRY_KEY_NOOP) {
			// Pretend the NOOP key was injected
			injected = true;
			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received NOOP\n", __func__);

			continue;

		} else if (bit == RING_ENTRY_KEY_SET_GOAL) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN)
				AddPortalMissile(*MyPlayer, { (int)data1, (int)data2 }, false);

			if (sdl_type == SDL_KEYDOWN)
				printf(">> %s: received SET GOAL (%d, %d)\n",
					   __func__, data1, data2);

			continue;

		} else if (bit == RING_ENTRY_KEY_INV_USE_ITEM) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				bool ok = UseInvItem(static_cast<int>(data1));
				printf(">> %s: INV_USE_ITEM cii=%u, ok=%d\n", __func__, data1, ok);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_INV_MOVE_ITEM) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				const int src = static_cast<int>(data1);
				const int dst = static_cast<int>(data2);
				// Use swap semantics for body-slot destinations: displaces the
				// current equipped item to inventory before equipping the new one.
				// For inventory/belt destinations use the standard move.
				const bool isBodySlot = (dst < INVITEM_INV_FIRST);
				bool ok = isBodySlot
				    ? InvSwapBodyItem(*MyPlayer, src, dst)
				    : InvMoveItem(*MyPlayer, src, dst);
				printf(">> %s: INV_MOVE_ITEM(%s) src=%d dst=%d ok=%d\n", __func__,
				       isBodySlot ? "swap" : "move", src, dst, ok);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_INV_DROP_ITEM) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				const int cii = static_cast<int>(data1);
				if (data2 & 2) {
					// Destroy mode (test harness): remove from inventory without
					// placing on the floor. Avoids exhausting adjacent floor tiles
					// when the hero is stationary during inventory logic testing.
					Player &player = *MyPlayer;
					if (cii < INVITEM_INV_FIRST) {
						RemoveEquipment(player, static_cast<inv_body_loc>(cii), false);
					} else if (cii <= INVITEM_INV_LAST) {
						player.RemoveInvItem(cii - INVITEM_INV_FIRST);
					} else {
						player.RemoveSpdBarItem(cii - INVITEM_BELT_FIRST);
					}
					CalcPlrInv(player, false);
					printf(">> %s: INV_DROP_ITEM cii=%u DESTROYED\n", __func__, cii);
				} else {
					bool ok = InvDropItem(*MyPlayer, cii);
					// data2 bit 0: AI agent requests masking. ItemLimbo holds the dropped
					// item pending placement; OnPutItem will std::move(ItemLimbo) to the
					// floor item, carrying _iMasked through. All pickup paths check this.
					if (ok && (data2 & 1))
						ItemLimbo._iMasked = true;
					printf(">> %s: INV_DROP_ITEM cii=%u mask=%u ok=%d\n", __func__, cii, data2 & 1, ok);
				}
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_INV_REORGANIZE) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				printf(">> %s: INV_REORGANIZE\n", __func__);
				ReorganizeInventory(*MyPlayer);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_INV_REPAIR_ITEM) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				int cii = static_cast<int>(data1);
				printf(">> %s: INV_REPAIR_ITEM cii=%d\n", __func__, cii);
				DoRepair(*MyPlayer, cii);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_INV_IDENTIFY_ITEM) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				int scroll_cii = static_cast<int>(data1);
				int target_cii = static_cast<int>(data2);
				printf(">> %s: INV_IDENTIFY_ITEM scroll_cii=%d target_cii=%d\n", __func__, scroll_cii, target_cii);
				CheckIdentify(*MyPlayer, target_cii);
				if (scroll_cii >= INVITEM_INV_FIRST && scroll_cii <= INVITEM_INV_LAST)
					MyPlayer->RemoveInvItem(scroll_cii - INVITEM_INV_FIRST);
				else if (scroll_cii >= INVITEM_BELT_FIRST && scroll_cii <= INVITEM_BELT_LAST)
					MyPlayer->RemoveSpdBarItem(scroll_cii - INVITEM_BELT_FIRST);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_INV_GIFT_ITEM) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				Player &player = *MyPlayer;
				GiftItem._iCreateInfo &= ~CF_PREGEN;
				GiftItem.updateRequiredStatsCacheForPlayer(player);
				bool done = AutoEquipEnabled(player, GiftItem)
				    && AutoEquip(player, GiftItem, true, true);
				if (!done) done = AutoPlaceItemInInventory(player, GiftItem, true);
				if (!done && !GiftItem.isEquipment())
					done = AutoPlaceItemInBelt(player, GiftItem, true, true);
				printf(">> %s: INV_GIFT_ITEM '%s' done=%d\n", __func__,
				       GiftItem._iName, done);
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_CAST_SPELL) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				SpellID spellID = static_cast<SpellID>(data1);
				if (!IsValidSpell(spellID)) {
					printf(">> %s: CAST_SPELL invalid spell=%u\n", __func__, data1);
				} else {
					const SpellType spellType = ResolveSpellSource(*MyPlayer, spellID);
					if (spellType == SpellType::Invalid) {
						printf(">> %s: CAST_SPELL unavailable spell=%u '%s'\n",
						       __func__, data1, GetSpellData(spellID).sNameText.c_str());
					} else {
						// Same path as gamepad QuickCast: refresh target (falls back
						// to _pdir for untargeted/wall spells), then validate + cast.
						UpdateSpellTarget(spellID);
						CheckPlrSpell(false, spellID, spellType);
						printf(">> %s: CAST_SPELL spell=%u '%s' type=%u\n",
						       __func__, data1,
						       GetSpellData(spellID).sNameText.c_str(),
						       static_cast<unsigned>(spellType));
					}
				}
			}
			continue;

		} else if (bit == RING_ENTRY_KEY_STAT_ASSIGN) {
			injected = true;
			if (sdl_type == SDL_KEYDOWN && MyPlayer) {
				Player &p = *MyPlayer;
				struct { CharacterAttribute attr; int pts; } assigns[] = {
					{ CharacterAttribute::Strength,  (int)(data1 >>  0) & 0xFF },
					{ CharacterAttribute::Magic,     (int)(data1 >>  8) & 0xFF },
					{ CharacterAttribute::Dexterity, (int)(data1 >> 16) & 0xFF },
					{ CharacterAttribute::Vitality,  (int)(data1 >> 24) & 0xFF },
				};
				for (auto &a : assigns) {
					if (a.pts <= 0) continue;
					int pts = std::min(a.pts,
					    p.GetMaximumAttributeValue(a.attr) - p.GetBaseAttributeValue(a.attr));
					pts = std::min(pts, p._pStatPts);
					if (pts <= 0) continue;
					NetSendCmdParam1(true, AttributeToCmd(a.attr), pts);
					p._pStatPts -= pts;
				}
				printf(">> %s: STAT_ASSIGN str=%u mag=%u dex=%u vit=%u pStatPts=%d\n",
				       __func__,
				       (data1 >>  0) & 0xFF, (data1 >>  8) & 0xFF,
				       (data1 >> 16) & 0xFF, (data1 >> 24) & 0xFF,
				       p._pStatPts);
			}
			continue;

		} else {
			// Unknown key
			continue;
		}

		event.type = sdl_type;
		event.key.keysym.sym = sdl_sym;
		event.key.keysym.scancode = sdl_scan;
		event.key.keysym.mod = KMOD_NONE;
		event.key.repeat = 0;

		if (SDL_PushEvent(&event) < 0) {
			printf("Failed to push event: %s\n", SDL_GetError());
		} else {
			injected = true;
		}
	}

	return injected;
}

static struct ring_entry *receive_ring_event(int timeout_ms)
{
	if (timeout_ms != 0)
		ring_queue_wait_any_submitted(&shared::input_queue, timeout_ms);
	return ring_queue_get_entry_to_retrieve(&shared::input_queue);
}

static bool receive_and_inject_input(bool receive_new,
									 int timeout_ms,
									 uint32_t *request_tag)
{
	static bool should_release_keys;
	static uint32_t keys_state;
	// Carry data1/data2 from a single-tick input across to the deferred
	// release event so external observers (TUI debug overlay, replay tools)
	// can see which slot / spell id was acted on. Movement-style events
	// leave these zero -- the released_keys mask carries all the info there.
	static uint32_t pending_data1;
	static uint32_t pending_data2;

	struct ring_entry *entry;
	uint32_t released_keys = 0;
	bool injected = false;

	// On early start, the game state is not completely initialized,
	// so incoming keys may not work. Delay keys processing. The
	// number of ticks to delay was chosen empirically.
	if (shared::game_ticks < 5)
		return false;

	if (should_release_keys) {
		should_release_keys = false;
		released_keys = keys_state;
		injected = inject_sdl_events(&keys_state, 0, 0, 0);
	} else if (receive_new && (entry = receive_ring_event(timeout_ms))) {
		uint32_t keys = entry->en_type;
		uint32_t data1 = entry->en_data1;
		uint32_t data2 = entry->en_data2;

		should_release_keys = (keys & RING_ENTRY_F_SINGLE_TICK_PRESS);
		keys &= ~RING_ENTRY_FLAGS;

		if (should_release_keys) {
			pending_data1 = data1;
			pending_data2 = data2;
		} else {
			released_keys = (keys_state ^ keys) & ~keys;
		}

		injected = inject_sdl_events(&keys_state, keys, data1, data2);
		if (injected && request_tag)
			*request_tag = entry->en_tag;
		ring_queue_retrieve(&shared::input_queue);
	}

	if (released_keys) {
		// Reply with release key event
		entry = ring_queue_get_entry_to_submit(&shared::events_queue);
		entry->en_type = released_keys;
		entry->en_tag = request_tag ? *request_tag : 0;
		entry->en_data1 = pending_data1;
		entry->en_data2 = pending_data2;
		ring_queue_submit(&shared::events_queue);
		pending_data1 = 0;
		pending_data2 = 0;
	}

	return injected;
}

static void update_shared_state()
{
	if (MyPlayer)
		// Do a static cast to avoid compiler warning that writing to
		// an object with no trivial copy-assignment is not
		// allowed. Please, FIXME.
		memcpy(static_cast<void *>(&shared::player), MyPlayer, sizeof(shared::player));

	// Compile barrier
	std::atomic_signal_fence(std::memory_order_seq_cst);
	shared::game_ticks++;
}

void RunGameLoop(interface_mode uMsg)
{
	demo::NotifyGameLoopStart();

	nthread_ignore_mutex(true);
	StartGame(uMsg);
	TraceStage("loop: StartGame(uMsg) done");
	assert(HeadlessMode || ghMainWnd);
	EventHandler newHandler = { GameEventHandler, SDL_PollEvent };
	EventHandler previousHandler = SetEventHandler(newHandler);
	run_delta_info();
	gbRunGame = true;
	gbProcessPlayers = IsDiabloAlive(true);
	gbRunGameResult = true;

	printf(">> %s\n", __func__);

	RedrawEverything();
	if (!HeadlessMode) {
		while (IsRedrawEverything()) {
			// In direct rendering mode with double/triple buffering, we need
			// to prepare all buffers before fading in.
			DrawAndBlit();
		}
	}

	TraceStage("loop: first redraw done");
	LoadPWaterPalette();
	PaletteFadeIn(8);
	InitBackbufferState();
	RedrawEverything();
	gbGameLoopStartup = true;
	nthread_ignore_mutex(false);

	discord_manager::StartGame();
	LuaEvent("GameStart");
#ifdef GPERF_HEAP_FIRST_GAME_ITERATION
	unsigned run_game_iteration = 0;
#endif

	/* Start at the resolved dungeon level (set in StartGame before RunGameLoop). */
	if (uMsg == WM_DIABNEWGAME && gEpisodeDungeonLevel > 0)
		StartNewLvl(*MyPlayer, interface_mode::WM_DIABNEXTLVL, static_cast<int>(gEpisodeDungeonLevel));
	TraceStage("loop: StartNewLvl done, entering main loop");

	while (gbRunGame) {

#ifdef _DEBUG
		if (!gbGameLoopStartup && !DebugCmdsFromCommandLine.empty()) {
			InitConsole();
			for (const std::string &cmd : DebugCmdsFromCommandLine) {
				RunInConsole(cmd);
			}
			DebugCmdsFromCommandLine.clear();
		}
#endif

		SDL_Event event;
		uint16_t modState;
		while (FetchMessage(&event, &modState)) {
			if (event.type == SDL_QUIT) {
				gbRunGameResult = false;
				gbRunGame = false;
				break;
			}
			HandleMessage(event, modState);
		}
		if (!gbRunGame)
			break;

		//
		// Injected events and throttling logic
		//

		// Wait for the next request in step mode
		static const int DEFAULT_WAIT_MS =
			*GetOptions().Gameplay.stepMode ? -1 : 0;
		static int timeout_ms = DEFAULT_WAIT_MS;
		static bool running_loop_N_ticks;
		static size_t run_ticks;
		static uint32_t request_tag;
		bool drawGame = !HeadlessMode;

		// DEVX_PRESENT_EVERY: drawing a 1920x1080 frame costs far more than a game tick, so show
		// every Nth frame while the ticks keep coming; 1 (the default) draws always.
		static const int presentEvery = [] {
			const char *env = std::getenv("DEVX_PRESENT_EVERY");
			int n = bot::ParseBotEnvInt(env, 1);
			if (n < 1)
				n = 1;
			if (n > 120)
				n = 120;
			return n;
		}();
		static int presentCountdown = 0;
		// DEVX_PROF: report how much wall time the draws take, so speed work does not guess.
		static uint64_t profDrawCount = 0;
		static uint64_t profDrawNanos = 0;
		static uint64_t profIters = 0;
		static uint64_t profLastReport = SDL_GetTicks64();

		if (running_loop_N_ticks && !run_ticks) {
			// Reply that all ticks have been executed to completion
			running_loop_N_ticks = false;
			timeout_ms = DEFAULT_WAIT_MS;

			// Reply with step finished event
			struct ring_entry *entry;
			entry = ring_queue_get_entry_to_submit(&shared::events_queue);
			entry->en_type = RING_ENTRY_EVENT_STEP_FINISHED;
			entry->en_tag = request_tag;
			ring_queue_submit(&shared::events_queue);
		}

		// Receive a new event when the loop is idle
		bool receive_new = !running_loop_N_ticks;
		bool injected = receive_and_inject_input(receive_new, timeout_ms,
												 &request_tag);
		if (!running_loop_N_ticks && injected) {
			run_ticks = *GetOptions().Gameplay.gameTicksPerStep;
			if (run_ticks) {
				// We were requested to skip some ticks
				running_loop_N_ticks = true;
				timeout_ms = 0;
			}
		}

		if (injected) {
			// Process injected input immediately. Also, if something
			// is injected, we don't throttle even if we are in
			// real-time mode (the following `!stepMode` else-if
			// branch), we fallback to the game loop. If we don't do
			// so, the engine skips injected input and the game does
			// not progress (sigh)
			ProcessInput();
		} else if (!*GetOptions().Gameplay.stepMode) {
			bool processInput = true;
			bool runGameLoop = demo::IsRunning() ?
				demo::GetRunGameLoop(drawGame, processInput) :
				nthread_has_500ms_passed(&drawGame);
			if (demo::IsRecording())
				demo::RecordGameLoopResult(runGameLoop);

			discord_manager::UpdateGame();

			if (!runGameLoop) {
				if (processInput)
					ProcessInput();
				if (!drawGame)
					continue;
				// No tick was due, but redrawing the whole viewport here is what made the
				// frame expensive; honour the present gate.
				if (--presentCountdown > 0)
					continue;
				presentCountdown = presentEvery;
				uint64_t drawStart = SDL_GetPerformanceCounter();
				RedrawViewport();
				DrawAndBlit();
				profDrawNanos += SDL_GetPerformanceCounter() - drawStart;
				profDrawCount++;
				continue;
			}
		}
		if (running_loop_N_ticks)
			run_ticks -= 1;

		// DEVX_TICKS_PER_FRAME: run several game ticks per rendered frame so the bot can play
		// faster than the renderer; 1 (the default) is the stock behaviour.
		static const int ticksPerFrame = [] {
			const char *env = std::getenv("DEVX_TICKS_PER_FRAME");
			int n = bot::ParseBotEnvInt(env, 1);
			if (n < 1)
				n = 1;
			if (n > 60)
				n = 60;
			fprintf(stderr, "loop: ticksPerFrame=%d\n", n);
			fflush(stderr);
			return n;
		}();

		update_shared_state();

		multi_process_network_packets();
		// The bot must think exactly once per game tick: one order per iteration, and the
		// engine gets to consume it before the next decision. It used to be called on every
		// render-loop iteration, so it ran ~3x faster than the game (138 ticks/s against
		// ~50/s), its own timers expired early and the stale-action guard below cancelled
		// most of the attack and door orders before game_loop ever saw them.
		bot::Tick();
		if (game_loop(gbGameLoopStartup))
			diablo_color_cyc_logic();
		gbGameLoopStartup = false;
		bool colorCycled = false;
		for (int extraTick = 1; extraTick < ticksPerFrame; extraTick++) {
			bot::Tick();
			update_shared_state();
			if (game_loop(gbGameLoopStartup))
				colorCycled = true;
			gbGameLoopStartup = false;
		}
		if (drawGame && --presentCountdown <= 0) {
			presentCountdown = presentEvery;
			uint64_t drawStart = SDL_GetPerformanceCounter();
			// Palette cycling repaints the whole screen on every animation step, so run it with
			// the frame rather than with every tick.
			if (colorCycled)
				diablo_color_cyc_logic();
			DrawAndBlit();
			profDrawNanos += SDL_GetPerformanceCounter() - drawStart;
			profDrawCount++;
		}
		profIters++;
		if (std::getenv("DEVX_PROF") != nullptr) {
			uint64_t nowTicks = SDL_GetTicks64();
			if (nowTicks - profLastReport >= 2000) {
				double secs = (nowTicks - profLastReport) / 1000.0;
				fprintf(stderr, "prof: iters/s=%.1f draws/s=%.1f ms/draw=%.1f drawTime=%.0f%%\n",
				    profIters / secs, profDrawCount / secs,
				    profDrawCount != 0 ? profDrawNanos / (double)profDrawCount / 1e6 : 0.0,
				    100.0 * profDrawNanos / (SDL_GetPerformanceFrequency() * secs));
				fflush(stderr);
				profIters = 0;
				profDrawCount = 0;
				profDrawNanos = 0;
				profLastReport = nowTicks;
			}
		}
#ifdef GPERF_HEAP_FIRST_GAME_ITERATION
		if (run_game_iteration++ == 0)
			HeapProfilerDump("first_game_iteration");
#endif
	}

	demo::NotifyGameLoopEnd();

	if (gbIsMultiplayer) {
		pfile_write_hero(/*writeGameData=*/false);
		sfile_write_stash();
	}

	PaletteFadeOut(8);
	NewCursor(CURSOR_NONE);
	ClearScreenBuffer();
	RedrawEverything();
	scrollrt_draw_game_screen();
	previousHandler = SetEventHandler(previousHandler);
	assert(HeadlessMode || previousHandler.handle == GameEventHandler);
	FreeGame();

	if (cineflag) {
		cineflag = false;
		DoEnding();
	}
}

void PrintWithRightPadding(std::string_view str, size_t width)
{
	printInConsole(str);
	if (str.size() >= width)
		return;
	printInConsole(std::string(width - str.size(), ' '));
}

void PrintHelpOption(std::string_view flags, std::string_view description)
{
	printInConsole("    ");
	PrintWithRightPadding(flags, 20);
	printInConsole(" ");
	PrintWithRightPadding(description, 30);
	printNewlineInConsole();
}

[[noreturn]] void PrintHelpAndExit()
{
	printInConsole((/* TRANSLATORS: Commandline Option */ "Options:"));
	printNewlineInConsole();
	PrintHelpOption("-h, --help", _(/* TRANSLATORS: Commandline Option */ "Print this message and exit"));
	PrintHelpOption("--version", _(/* TRANSLATORS: Commandline Option */ "Print the version and exit"));
	PrintHelpOption("--data-dir", _(/* TRANSLATORS: Commandline Option */ "Specify the folder of diabdat.mpq"));
	PrintHelpOption("--save-dir", _(/* TRANSLATORS: Commandline Option */ "Specify the folder of save files"));
	PrintHelpOption("--config-dir", _(/* TRANSLATORS: Commandline Option */ "Specify the location of diablo.ini"));
	PrintHelpOption("--lang", _(/* TRANSLATORS: Commandline Option */ "Specify the language code (e.g. en or pt_BR)"));
	PrintHelpOption("-n", _(/* TRANSLATORS: Commandline Option */ "Skip startup videos"));
	PrintHelpOption("-f", _(/* TRANSLATORS: Commandline Option */ "Display frames per second"));
	PrintHelpOption("--verbose", _(/* TRANSLATORS: Commandline Option */ "Enable verbose logging"));
#ifndef DISABLE_DEMOMODE
	PrintHelpOption("--record <#>", _(/* TRANSLATORS: Commandline Option */ "Record a demo file"));
	PrintHelpOption("--demo <#>", _(/* TRANSLATORS: Commandline Option */ "Play a demo file"));
	PrintHelpOption("--timedemo", _(/* TRANSLATORS: Commandline Option */ "Disable all frame limiting during demo playback"));
#endif
	printNewlineInConsole();
	printInConsole(_(/* TRANSLATORS: Commandline Option */ "Game selection:"));
	printNewlineInConsole();
	PrintHelpOption("--spawn", _(/* TRANSLATORS: Commandline Option */ "Force Shareware mode"));
	PrintHelpOption("--diablo", _(/* TRANSLATORS: Commandline Option */ "Force Diablo mode"));
	PrintHelpOption("--hellfire", _(/* TRANSLATORS: Commandline Option */ "Force Hellfire mode"));
	printInConsole(_(/* TRANSLATORS: Commandline Option */ "Hellfire options:"));
	printNewlineInConsole();
#ifdef _DEBUG
	printNewlineInConsole();
	printInConsole("Debug options:");
	printNewlineInConsole();
	PrintHelpOption("-i", "Ignore network timeout");
	PrintHelpOption("+<internal command>", "Pass commands to the engine");
#endif
	printNewlineInConsole();
	printInConsole(_("Report bugs at https://github.com/diasurgical/devilutionX/"));
	printNewlineInConsole();
	diablo_quit(0);
}

void PrintFlagMessage(std::string_view flag, std::string_view message)
{
	printInConsole(flag);
	printInConsole(message);
	printNewlineInConsole();
}

void PrintFlagRequiresArgument(std::string_view flag)
{
	PrintFlagMessage(flag, " requires an argument");
}

void DiabloParseFlags(int argc, char **argv)
{
#ifdef _DEBUG
	int argumentIndexOfLastCommandPart = -1;
	std::string currentCommand;
#endif
#ifndef DISABLE_DEMOMODE
	bool timedemo = false;
	int demoNumber = -1;
	int recordNumber = -1;
	bool createDemoReference = false;
#endif
	for (int i = 1; i < argc; i++) {
		const std::string_view arg = argv[i];
		if (arg == "-h" || arg == "--help") {
			PrintHelpAndExit();
		} else if (arg == "--version") {
			printInConsole(PROJECT_NAME);
			printInConsole(" v");
			printInConsole(PROJECT_VERSION);
			printNewlineInConsole();
			diablo_quit(0);
		} else if (arg == "--data-dir") {
			if (i + 1 == argc) {
				PrintFlagRequiresArgument("--data-dir");
				diablo_quit(64);
			}
			paths::SetBasePath(argv[++i]);
		} else if (arg == "--save-dir") {
			if (i + 1 == argc) {
				PrintFlagRequiresArgument("--save-dir");
				diablo_quit(64);
			}
			paths::SetPrefPath(argv[++i]);
		} else if (arg == "--config-dir") {
			if (i + 1 == argc) {
				PrintFlagRequiresArgument("--config-dir");
				diablo_quit(64);
			}
			paths::SetConfigPath(argv[++i]);
		} else if (arg == "--lang") {
			if (i + 1 == argc) {
				PrintFlagRequiresArgument("--lang");
				diablo_quit(64);
			}
			forceLocale = argv[++i];
#ifndef DISABLE_DEMOMODE
		} else if (arg == "--demo") {
			if (i + 1 == argc) {
				PrintFlagRequiresArgument("--demo");
				diablo_quit(64);
			}
			ParseIntResult<int> parsedParam = ParseInt<int>(argv[++i]);
			if (!parsedParam.has_value()) {
				PrintFlagMessage("--demo", " must be a number");
				diablo_quit(64);
			}
			demoNumber = parsedParam.value();
			gbShowIntro = false;
		} else if (arg == "--timedemo") {
			timedemo = true;
		} else if (arg == "--record") {
			if (i + 1 == argc) {
				PrintFlagRequiresArgument("--record");
				diablo_quit(64);
			}
			ParseIntResult<int> parsedParam = ParseInt<int>(argv[++i]);
			if (!parsedParam.has_value()) {
				PrintFlagMessage("--record", " must be a number");
				diablo_quit(64);
			}
			recordNumber = parsedParam.value();
		} else if (arg == "--create-reference") {
			createDemoReference = true;
#else
		} else if (arg == "--demo" || arg == "--timedemo" || arg == "--record" || arg == "--create-reference") {
			printInConsole("Binary compiled without demo mode support.");
			printNewlineInConsole();
			diablo_quit(1);
#endif
		} else if (arg == "-n") {
			gbShowIntro = false;
		} else if (arg == "-f") {
			EnableFrameCount();
		} else if (arg == "--spawn") {
			forceSpawn = true;
		} else if (arg == "--diablo") {
			forceDiablo = true;
		} else if (arg == "--hellfire") {
			forceHellfire = true;
		} else if (arg == "--vanilla") {
			gbVanilla = true;
		} else if (arg == "--verbose") {
			SDL_LogSetAllPriority(SDL_LOG_PRIORITY_VERBOSE);
#ifdef _DEBUG
		} else if (arg == "-i") {
			DebugDisableNetworkTimeout = true;
		} else if (arg[0] == '+') {
			if (!currentCommand.empty())
				DebugCmdsFromCommandLine.push_back(currentCommand);
			argumentIndexOfLastCommandPart = i;
			currentCommand = arg.substr(1);
		} else if (arg[0] != '-' && (argumentIndexOfLastCommandPart + 1) == i) {
			currentCommand.append(" ");
			currentCommand.append(arg);
			argumentIndexOfLastCommandPart = i;
#endif
		} else {
			printInConsole("unrecognized option '");
			printInConsole(argv[i]);
			printInConsole("'");
			printNewlineInConsole();
			PrintHelpAndExit();
		}
	}

#ifdef _DEBUG
	if (!currentCommand.empty())
		DebugCmdsFromCommandLine.push_back(currentCommand);
#endif

#ifndef DISABLE_DEMOMODE
	if (demoNumber != -1)
		demo::InitPlayBack(demoNumber, timedemo);
	if (recordNumber != -1)
		demo::InitRecording(recordNumber, createDemoReference);
#endif
}

void DiabloInitScreen()
{
	MousePosition = { gnScreenWidth / 2, gnScreenHeight / 2 };
	if (ControlMode == ControlTypes::KeyboardAndMouse)
		SetCursorPos(MousePosition);

	ClrDiabloMsg();
}

void SetApplicationVersions()
{
	*BufCopy(gszProductName, PROJECT_NAME, " v", PROJECT_VERSION) = '\0';
	*BufCopy(gszVersionNumber, "version ", PROJECT_VERSION) = '\0';
}

void CheckArchivesUpToDate()
{
	const bool devilutionxMpqOutOfDate = IsDevilutionXMpqOutOfDate();
	const bool fontsMpqOutOfDate = AreExtraFontsOutOfDate();

	// DEVX: the fork's build sometimes ships with an asset archive that only differs in its
	// version stamp, and the player's own package is fine to play with. play.cmd sets this so
	// the game opens instead of stopping on the modal warning.
	if (std::getenv("DEVX_SKIP_ASSET_CHECK") != nullptr) {
		if (devilutionxMpqOutOfDate || fontsMpqOutOfDate)
			Log("assets: version check skipped by DEVX_SKIP_ASSET_CHECK (mpq {} fonts {})",
			    devilutionxMpqOutOfDate ? "old" : "ok", fontsMpqOutOfDate ? "old" : "ok");
		return;
	}

	// DEVX_BOT: keep the demo running with the assets we have instead of blocking on a modal box.
	if (std::getenv("DEVX_BOT") != nullptr) {
		if (const char *tracePath = std::getenv("DEVX_BOT_TRACE")) {
			if (FILE *f = std::fopen(tracePath, "a")) {
				std::fprintf(f, "diablo: assets check mpqOutOfDate=%d fontsOutOfDate=%d\n", int(devilutionxMpqOutOfDate), int(fontsMpqOutOfDate));
				std::fclose(f);
			}
		}
		return;
	}

	if (devilutionxMpqOutOfDate && fontsMpqOutOfDate) {
		app_fatal(_("Please update devilutionx.mpq and fonts.mpq to the latest version"));
	} else if (devilutionxMpqOutOfDate) {
		app_fatal(_("Failed to load UI resources.\n"
		            "\n"
		            "Make sure devilutionx.mpq is in the game folder and that it is up to date."));
	} else if (fontsMpqOutOfDate) {
		app_fatal(_("Please update fonts.mpq to the latest version"));
	}
}

void ApplicationInit()
{
	if (*GetOptions().Graphics.showFPS)
		EnableFrameCount();

	if (!HeadlessMode) {
		init_create_window();
		was_window_init = true;
	} else {
#ifdef USE_SDL1
		// Unfortunately no way to init only events queue for SDL1.2
		SDL_Init(SDL_INIT_VIDEO);
#else
		SDL_Init(SDL_INIT_EVENTS);
#if defined(__linux__)
		// SDL2 unconditionally opens D-Bus connections during SDL_Init which
		// leaves Unix stream sockets open. Close them so CRIU can checkpoint
		// the process. We scan /proc/self/fd and close any AF_UNIX sockets
		// that appeared after SDL_Init.
		if (DIR *fdDir = opendir("/proc/self/fd")) {
			while (const dirent *entry = readdir(fdDir)) {
				char *end;
				const int fd = static_cast<int>(strtol(entry->d_name, &end, 10));
				if (*end != '\0' || fd <= 2) continue;
				sockaddr_un addr {};
				socklen_t len = sizeof(addr);
				if (getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) == 0
				        && addr.sun_family == AF_UNIX)
					close(fd);
			}
			closedir(fdDir);
		}
#endif
#endif
	}

	InitializeScreenReader();
	LanguageInitialize();

	SetApplicationVersions();

	ReadOnlyTest();
}

void DiabloInit()
{
	if (forceSpawn || *GetOptions().GameMode.shareware)
		gbIsSpawn = true;
	if (forceDiablo || *GetOptions().GameMode.gameMode == StartUpGameMode::Diablo)
		gbIsHellfire = false;
	if (forceHellfire)
		gbIsHellfire = true;

	gbIsHellfireSaveGame = gbIsHellfire;

	for (size_t i = 0; i < QuickMessages.size(); i++) {
		auto &messages = GetOptions().Chat.szHotKeyMsgs[i];
		if (messages.empty()) {
			messages.emplace_back(_(QuickMessages[i].message));
		}
	}

#ifndef USE_SDL1
	InitializeVirtualGamepad();
#endif

	UiInitialize();
	was_ui_init = true;
	TraceStage("DiabloInit: UiInitialize done");

	if (gbIsHellfire && !forceHellfire && *GetOptions().GameMode.gameMode == StartUpGameMode::Ask) {
		UiSelStartUpGameOption();
		if (!gbIsHellfire) {
			// Reinitialize the UI Elements because we changed the game
			UnloadUiGFX();
			UiInitialize();
			if (IsHardwareCursor())
				SetHardwareCursor(CursorInfo::UnknownCursor());
		}
	}

	DiabloInitScreen();
	TraceStage("DiabloInit: screen done");

	if (!HeadlessMode) {
		snd_init();
		ui_sound_init();
	}
	TraceStage("DiabloInit: sound done");

	// Item graphics are loaded early, they already get touched during hero selection.
	InitItemGFX();
	TraceStage("DiabloInit: itemgfx done");

	// Always available.
	LoadSmallSelectionSpinner();
	TraceStage("DiabloInit: spinner done");

	CheckArchivesUpToDate();
	TraceStage("DiabloInit: archives check done");
}

void DiabloSplash()
{
	if (!gbShowIntro)
		return;

	if (*GetOptions().StartUp.splash == StartUpSplash::LogoAndTitleDialog)
		play_movie("gendata\\logo.smk", true);

	auto &intro = gbIsHellfire ? GetOptions().StartUp.hellfireIntro : GetOptions().StartUp.diabloIntro;

	if (*intro != StartUpIntro::Off) {
		if (gbIsHellfire)
			play_movie("gendata\\Hellfire.smk", true);
		else
			play_movie("gendata\\diablo1.smk", true);
		if (*intro == StartUpIntro::Once) {
			intro.SetValue(StartUpIntro::Off);
			SaveOptions();
		}
	}

	if (IsAnyOf(*GetOptions().StartUp.splash, StartUpSplash::TitleDialog, StartUpSplash::LogoAndTitleDialog))
		UiTitleDialog();
}

void DiabloDeinit()
{
	FreeItemGFX();

	LuaShutdown();
	ShutDownScreenReader();

	if (gbSndInited)
		effects_cleanup_sfx();
	snd_deinit();
	if (was_ui_init)
		UiDestroy();
	if (was_archives_init)
		init_cleanup();
	if (was_window_init)
		dx_cleanup(); // Cleanup SDL surfaces stuff, so we have to do it before SDL_Quit().
	UnloadFonts();
	if (SDL_WasInit(SDL_INIT_EVERYTHING & ~SDL_INIT_HAPTIC) != 0)
		SDL_Quit();
}

tl::expected<void, std::string> LoadLvlGFX()
{
	assert(pDungeonCels == nullptr);
	constexpr int SpecialCelWidth = 64;

	const auto loadAll = [](const char *cel, const char *til, const char *special) -> tl::expected<void, std::string> {
		ASSIGN_OR_RETURN(pDungeonCels, LoadFileInMemWithStatus(cel));
		ASSIGN_OR_RETURN(pMegaTiles, LoadFileInMemWithStatus<MegaTile>(til));
		ASSIGN_OR_RETURN(pSpecialCels, LoadCelWithStatus(special, SpecialCelWidth));
		return {};
	};

	switch (leveltype) {
	case DTYPE_TOWN:
		if (gbIsHellfire) {
			return loadAll(
			    "nlevels\\towndata\\town.cel",
			    "nlevels\\towndata\\town.til",
			    "levels\\towndata\\towns");
		}
		return loadAll(
		    "levels\\towndata\\town.cel",
		    "levels\\towndata\\town.til",
		    "levels\\towndata\\towns");
	case DTYPE_CATHEDRAL:
		return loadAll(
		    "levels\\l1data\\l1.cel",
		    "levels\\l1data\\l1.til",
		    "levels\\l1data\\l1s");
	case DTYPE_CATACOMBS:
		return loadAll(
		    "levels\\l2data\\l2.cel",
		    "levels\\l2data\\l2.til",
		    "levels\\l2data\\l2s");
	case DTYPE_CAVES:
		return loadAll(
		    "levels\\l3data\\l3.cel",
		    "levels\\l3data\\l3.til",
		    "levels\\l1data\\l1s");
	case DTYPE_HELL:
		return loadAll(
		    "levels\\l4data\\l4.cel",
		    "levels\\l4data\\l4.til",
		    "levels\\l2data\\l2s");
	case DTYPE_NEST:
		return loadAll(
		    "nlevels\\l6data\\l6.cel",
		    "nlevels\\l6data\\l6.til",
		    "levels\\l1data\\l1s");
	case DTYPE_CRYPT:
		return loadAll(
		    "nlevels\\l5data\\l5.cel",
		    "nlevels\\l5data\\l5.til",
		    "nlevels\\l5data\\l5s");
	default:
		return tl::make_unexpected("LoadLvlGFX");
	}
}

tl::expected<void, std::string> LoadAllGFX()
{
	IncProgress();
#if !defined(USE_SDL1) && !defined(__vita__)
	InitVirtualGamepadGFX();
#endif
	IncProgress();
	RETURN_IF_ERROR(InitObjectGFX());
	IncProgress();
	RETURN_IF_ERROR(InitMissileGFX(gbIsHellfire));
	IncProgress();
	return {};
}

/**
 * @param entry Where is the player entering from
 */
void CreateLevel(lvl_entry entry)
{
	CreateDungeon(DungeonSeeds[currlevel], entry);

	switch (leveltype) {
	case DTYPE_TOWN:
		InitTownTriggers();
		break;
	case DTYPE_CATHEDRAL:
		InitL1Triggers();
		break;
	case DTYPE_CATACOMBS:
		InitL2Triggers();
		break;
	case DTYPE_CAVES:
		InitL3Triggers();
		break;
	case DTYPE_HELL:
		InitL4Triggers();
		break;
	case DTYPE_NEST:
		InitHiveTriggers();
		break;
	case DTYPE_CRYPT:
		InitCryptTriggers();
		break;
	default:
		app_fatal("CreateLevel");
	}

	if (leveltype != DTYPE_TOWN) {
		Freeupstairs();
	}
	LoadRndLvlPal(leveltype);
}

void UnstuckChargers()
{
	if (gbIsMultiplayer) {
		for (Player &player : Players) {
			if (!player.plractive)
				continue;
			if (player._pLvlChanging)
				continue;
			if (!player.isOnActiveLevel())
				continue;
			if (&player == MyPlayer)
				continue;
			return;
		}
	}
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		Monster &monster = Monsters[ActiveMonsters[i]];
		if (monster.mode == MonsterMode::Charge)
			monster.mode = MonsterMode::Stand;
	}
}

void UpdateMonsterLights()
{
	for (size_t i = 0; i < ActiveMonsterCount; i++) {
		Monster &monster = Monsters[ActiveMonsters[i]];

		if ((monster.flags & MFLAG_BERSERK) != 0) {
			int lightRadius = leveltype == DTYPE_NEST ? 9 : 3;
			monster.lightId = AddLight(monster.position.tile, lightRadius);
		}

		if (monster.lightId != NO_LIGHT) {
			if (monster.lightId == MyPlayer->lightId) { // Fix old saves where some monsters had 0 instead of NO_LIGHT
				monster.lightId = NO_LIGHT;
				continue;
			}

			Light &light = Lights[monster.lightId];
			if (monster.position.tile != light.position.tile) {
				ChangeLightXY(monster.lightId, monster.position.tile);
			}
		}
	}
}

void GameLogic()
{
	if (gArenaDraftOpen) {
		// Arena: the boon draft owns the frame - the world stays frozen while the cards
		// are drawn by the renderer and polled here.
		ArenaDraftUpdate();
		return;
	}
	if (!ProcessInput()) {
		return;
	}
	if (gbProcessPlayers) {
		gGameLogicStep = GameLogicStep::ProcessPlayers;
		ProcessPlayers();
	}
	if (leveltype != DTYPE_TOWN) {
		gGameLogicStep = GameLogicStep::ProcessMonsters;
#ifdef _DEBUG
		if (!DebugInvisible)
#endif
			ProcessMonsters();
		gGameLogicStep = GameLogicStep::ProcessObjects;
		ProcessObjects();
		gGameLogicStep = GameLogicStep::ProcessMissiles;
		ProcessMissiles();
		gGameLogicStep = GameLogicStep::ProcessItems;
		ProcessItems();
		ProcessLightList();
		ProcessVisionList();
	} else {
		gGameLogicStep = GameLogicStep::ProcessTowners;
		ProcessTowners();
		gGameLogicStep = GameLogicStep::ProcessItemsTown;
		ProcessItems();
		gGameLogicStep = GameLogicStep::ProcessMissilesTown;
		ProcessMissiles();
	}
	ArenaTick();
	gGameLogicStep = GameLogicStep::None;

#ifdef _DEBUG
	if (DebugScrollViewEnabled && (SDL_GetModState() & KMOD_SHIFT) != 0) {
		ScrollView();
	}
#endif

	sound_update();
	CheckTriggers();
	CheckQuests();
	RedrawViewport();
	pfile_update(false);

	plrctrls_after_game_logic();
}

void TimeoutCursor(bool bTimeout)
{
	if (bTimeout) {
		if (sgnTimeoutCurs == CURSOR_NONE && sgbMouseDown == CLICK_NONE) {
			sgnTimeoutCurs = pcurs;
			multi_net_ping();
			InfoString = StringOrView {};
			AddInfoBoxString(_("-- Network timeout --"));
			AddInfoBoxString(_("-- Waiting for players --"));
			NewCursor(CURSOR_HOURGLASS);
			RedrawEverything();
		}
		scrollrt_draw_game_screen();
	} else if (sgnTimeoutCurs != CURSOR_NONE) {
		// Timeout is gone, we should restore the previous cursor.
		// But the timeout cursor could already be changed by the now processed messages (for example item cursor from CMD_GETITEM).
		// Changing the item cursor back to the previous (hand) cursor could result in deleted items, because this resets Player.HoldItem (see NewCursor).
		if (pcurs == CURSOR_HOURGLASS)
			NewCursor(sgnTimeoutCurs);
		sgnTimeoutCurs = CURSOR_NONE;
		InfoString = StringOrView {};
		RedrawEverything();
	}
}

void HelpKeyPressed()
{
	if (HelpFlag) {
		HelpFlag = false;
	} else if (ActiveStore != TalkID::None) {
		InfoString = StringOrView {};
		AddInfoBoxString(_("No help available")); /// BUGFIX: message isn't displayed
		AddInfoBoxString(_("while in stores"));
		LastMouseButtonAction = MouseActionType::None;
	} else {
		CloseInventory();
		CloseCharPanel();
		SpellbookFlag = false;
		SpellSelectFlag = false;
		if (qtextflag && leveltype == DTYPE_TOWN) {
			qtextflag = false;
			stream_stop();
		}
		QuestLogIsOpen = false;
		CancelCurrentDiabloMsg();
		gamemenu_off();
		DisplayHelp();
		doom_close();
	}
}

void InventoryKeyPressed()
{
	if (ActiveStore != TalkID::None)
		return;
	invflag = !invflag;
	if (!IsLeftPanelOpen() && CanPanelsCoverView()) {
		if (!invflag) { // We closed the inventory
			if (MousePosition.x < 480 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition + Displacement { 160, 0 });
			}
		} else if (!SpellbookFlag) { // We opened the inventory
			if (MousePosition.x > 160 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition - Displacement { 160, 0 });
			}
		}
	}
	SpellbookFlag = false;
	CloseGoldWithdraw();
	CloseStash();
}

void CharacterSheetKeyPressed()
{
	if (ActiveStore != TalkID::None)
		return;
	if (!IsRightPanelOpen() && CanPanelsCoverView()) {
		if (CharFlag) { // We are closing the character sheet
			if (MousePosition.x > 160 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition - Displacement { 160, 0 });
			}
		} else if (!QuestLogIsOpen) { // We opened the character sheet
			if (MousePosition.x < 480 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition + Displacement { 160, 0 });
			}
		}
	}
	ToggleCharPanel();
}

void QuestLogKeyPressed()
{
	if (ActiveStore != TalkID::None)
		return;
	if (!QuestLogIsOpen) {
		StartQuestlog();
	} else {
		QuestLogIsOpen = false;
	}
	if (!IsRightPanelOpen() && CanPanelsCoverView()) {
		if (!QuestLogIsOpen) { // We closed the quest log
			if (MousePosition.x > 160 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition - Displacement { 160, 0 });
			}
		} else if (!CharFlag) { // We opened the character quest log
			if (MousePosition.x < 480 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition + Displacement { 160, 0 });
			}
		}
	}
	CloseCharPanel();
	CloseGoldWithdraw();
	CloseStash();
}

void DisplaySpellsKeyPressed()
{
	if (ActiveStore != TalkID::None)
		return;
	CloseCharPanel();
	QuestLogIsOpen = false;
	CloseInventory();
	SpellbookFlag = false;
	if (!SpellSelectFlag) {
		DoSpeedBook();
	} else {
		SpellSelectFlag = false;
	}
	LastMouseButtonAction = MouseActionType::None;
}

void SpellBookKeyPressed()
{
	if (ActiveStore != TalkID::None)
		return;
	SpellbookFlag = !SpellbookFlag;
	if (!IsLeftPanelOpen() && CanPanelsCoverView()) {
		if (!SpellbookFlag) { // We closed the inventory
			if (MousePosition.x < 480 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition + Displacement { 160, 0 });
			}
		} else if (!invflag) { // We opened the inventory
			if (MousePosition.x > 160 && MousePosition.y < GetMainPanel().position.y) {
				SetCursorPos(MousePosition - Displacement { 160, 0 });
			}
		}
	}
	CloseInventory();
}

void CycleSpellHotkeys(bool next)
{
	StaticVector<size_t, NumHotkeys> validHotKeyIndexes;
	std::optional<size_t> currentIndex;
	for (size_t slot = 0; slot < NumHotkeys; slot++) {
		if (!IsValidSpeedSpell(slot))
			continue;
		if (MyPlayer->_pRSpell == MyPlayer->_pSplHotKey[slot] && MyPlayer->_pRSplType == MyPlayer->_pSplTHotKey[slot]) {
			// found current
			currentIndex = validHotKeyIndexes.size();
		}
		validHotKeyIndexes.emplace_back(slot);
	}
	if (validHotKeyIndexes.size() == 0)
		return;

	size_t newIndex;
	if (!currentIndex) {
		newIndex = next ? 0 : (validHotKeyIndexes.size() - 1);
	} else if (next) {
		newIndex = (*currentIndex == validHotKeyIndexes.size() - 1) ? 0 : (*currentIndex + 1);
	} else {
		newIndex = *currentIndex == 0 ? (validHotKeyIndexes.size() - 1) : (*currentIndex - 1);
	}
	ToggleSpell(validHotKeyIndexes[newIndex]);
}

bool IsPlayerDead()
{
	return MyPlayer->_pmode == PM_DEATH || MyPlayerIsDead;
}

bool IsGameRunning()
{
	return PauseMode != 2;
}

bool CanPlayerTakeAction()
{
	return !IsPlayerDead() && IsGameRunning();
}

bool CanAutomapBeToggledOff()
{
	// check if every window is closed - if yes, automap can be toggled off
	if (!QuestLogIsOpen && !IsWithdrawGoldOpen && !IsStashOpen && !CharFlag
	    && !SpellbookFlag && !invflag && !isGameMenuOpen && !qtextflag && !SpellSelectFlag
	    && !ChatLogFlag && !HelpFlag)
		return true;

	return false;
}

} // namespace

void InitKeymapActions()
{
	Options &options = GetOptions();
	for (uint32_t i = 0; i < 8; ++i) {
		options.Keymapper.AddAction(
		    "BeltItem{}",
		    N_("Belt item {}"),
		    N_("Use Belt item."),
		    '1' + i,
		    [i] {
			    Player &myPlayer = *MyPlayer;
			    if (!myPlayer.SpdList[i].isEmpty() && myPlayer.SpdList[i]._itype != ItemType::Gold) {
				    UseInvItem(INVITEM_BELT_FIRST + i);
			    }
		    },
		    nullptr,
		    CanPlayerTakeAction,
		    i + 1);
	}
	for (uint32_t i = 0; i < NumHotkeys; ++i) {
		options.Keymapper.AddAction(
		    "QuickSpell{}",
		    N_("Quick spell {}"),
		    N_("Hotkey for skill or spell."),
		    i < 4 ? static_cast<uint32_t>(SDLK_F5) + i : static_cast<uint32_t>(SDLK_UNKNOWN),
		    [i]() {
			    if (SpellSelectFlag) {
				    SetSpeedSpell(i);
				    return;
			    }
			    if (!*GetOptions().Gameplay.quickCast)
				    ToggleSpell(i);
			    else
				    QuickCast(i);
		    },
		    nullptr,
		    CanPlayerTakeAction,
		    i + 1);
	}
	options.Keymapper.AddAction(
	    "QuickSpellPrevious",
	    N_("Previous quick spell"),
	    N_("Selects the previous quick spell (cycles)."),
	    MouseScrollUpButton,
	    [] { CycleSpellHotkeys(false); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "QuickSpellNext",
	    N_("Next quick spell"),
	    N_("Selects the next quick spell (cycles)."),
	    MouseScrollDownButton,
	    [] { CycleSpellHotkeys(true); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "UseHealthPotion",
	    N_("Use health potion"),
	    N_("Use health potions from belt."),
	    SDLK_UNKNOWN,
	    [] { UseBeltItem(BeltItemType::Healing); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "UseManaPotion",
	    N_("Use mana potion"),
	    N_("Use mana potions from belt."),
	    SDLK_UNKNOWN,
	    [] { UseBeltItem(BeltItemType::Mana); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "DisplaySpells",
	    N_("Speedbook"),
	    N_("Open Speedbook."),
	    'S',
	    DisplaySpellsKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "QuickSave",
	    N_("Quick save"),
	    N_("Saves the game."),
	    SDLK_F2,
	    [] { gamemenu_save_game(false); },
	    nullptr,
	    [&]() { return !gbIsMultiplayer && CanPlayerTakeAction(); });
	options.Keymapper.AddAction(
	    "QuickLoad",
	    N_("Quick load"),
	    N_("Loads the game."),
	    SDLK_F3,
	    [] { gamemenu_load_game(false); },
	    nullptr,
	    [&]() { return !gbIsMultiplayer && gbValidSaveFile && ActiveStore == TalkID::None && IsGameRunning(); });
#ifndef NOEXIT
	options.Keymapper.AddAction(
	    "QuitGame",
	    N_("Quit game"),
	    N_("Closes the game."),
	    SDLK_UNKNOWN,
	    [] { gamemenu_quit_game(false); });
#endif
	options.Keymapper.AddAction(
	    "StopHero",
	    N_("Stop hero"),
	    N_("Stops walking and cancel pending actions."),
	    SDLK_UNKNOWN,
	    [] { MyPlayer->Stop(); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "Item Highlighting",
	    N_("Item highlighting"),
	    N_("Show/hide items on ground."),
	    SDLK_LALT,
	    [] { HighlightKeyPressed(true); },
	    [] { HighlightKeyPressed(false); });
	options.Keymapper.AddAction(
	    "Toggle Item Highlighting",
	    N_("Toggle item highlighting"),
	    N_("Permanent show/hide items on ground."),
	    SDLK_RCTRL,
	    nullptr,
	    [] { ToggleItemLabelHighlight(); });
	options.Keymapper.AddAction(
	    "Toggle Automap",
	    N_("Toggle automap"),
	    N_("Toggles if automap is displayed."),
	    SDLK_TAB,
	    DoAutoMap,
	    nullptr,
	    IsGameRunning);
	options.Keymapper.AddAction(
	    "CycleAutomapType",
	    N_("Cycle map type"),
	    N_("Opaque -> Transparent -> Minimap -> None"),
	    SDLK_m,
	    CycleAutomapType,
	    nullptr,
	    IsGameRunning);

	options.Keymapper.AddAction(
	    "Inventory",
	    N_("Inventory"),
	    N_("Open Inventory screen."),
	    'I',
	    InventoryKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "Character",
	    N_("Character"),
	    N_("Open Character screen."),
	    'C',
	    CharacterSheetKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "QuestLog",
	    N_("Quest log"),
	    N_("Open Quest log."),
	    'Q',
	    QuestLogKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "SpellBook",
	    N_("Spellbook"),
	    N_("Open Spellbook."),
	    'B',
	    SpellBookKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	for (uint32_t i = 0; i < QuickMessages.size(); ++i) {
		options.Keymapper.AddAction(
		    "QuickMessage{}",
		    N_("Quick Message {}"),
		    N_("Use Quick Message in chat."),
		    (i < 4) ? static_cast<uint32_t>(SDLK_F9) + i : static_cast<uint32_t>(SDLK_UNKNOWN),
		    [i]() { DiabloHotkeyMsg(i); },
		    nullptr,
		    nullptr,
		    i + 1);
	}
	options.Keymapper.AddAction(
	    "Hide Info Screens",
	    N_("Hide Info Screens"),
	    N_("Hide all info screens."),
	    SDLK_SPACE,
	    [] {
		    if (CanAutomapBeToggledOff())
			    AutomapActive = false;

		    ClosePanels();
		    HelpFlag = false;
		    ChatLogFlag = false;
		    SpellSelectFlag = false;
		    if (qtextflag && leveltype == DTYPE_TOWN) {
			    qtextflag = false;
			    stream_stop();
		    }

		    CancelCurrentDiabloMsg();
		    gamemenu_off();
		    doom_close();
	    },
	    nullptr,
	    IsGameRunning);
	options.Keymapper.AddAction(
	    "Zoom",
	    N_("Zoom"),
	    N_("Zoom Game Screen."),
	    'Z',
	    [] {
		    GetOptions().Graphics.zoom.SetValue(!*GetOptions().Graphics.zoom);
		    CalcViewportGeometry();
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "Pause Game",
	    N_("Pause Game"),
	    N_("Pauses the game."),
	    'P',
	    diablo_pause_game);
	options.Keymapper.AddAction(
	    "Pause Game (Alternate)",
	    N_("Pause Game (Alternate)"),
	    N_("Pauses the game."),
	    SDLK_PAUSE,
	    diablo_pause_game);
	options.Keymapper.AddAction(
	    "DecreaseGamma",
	    N_("Decrease Gamma"),
	    N_("Reduce screen brightness."),
	    'G',
	    DecreaseGamma,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "IncreaseGamma",
	    N_("Increase Gamma"),
	    N_("Increase screen brightness."),
	    'F',
	    IncreaseGamma,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "Help",
	    N_("Help"),
	    N_("Open Help Screen."),
	    SDLK_F1,
	    HelpKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "Screenshot",
	    N_("Screenshot"),
	    N_("Takes a screenshot."),
	    SDLK_PRINTSCREEN,
	    nullptr,
	    CaptureScreen);
	options.Keymapper.AddAction(
	    "GameInfo",
	    N_("Game info"),
	    N_("Displays game infos."),
	    'V',
	    [] {
		    EventPlrMsg(fmt::format(
		                    fmt::runtime(_(/* TRANSLATORS: {:s} means: Character Name, Game Version, Game Difficulty. */ "{:s} {:s}")),
		                    PROJECT_NAME,
		                    PROJECT_VERSION),
		        UiFlags::ColorWhite);
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Keymapper.AddAction(
	    "ChatLog",
	    N_("Chat Log"),
	    N_("Displays chat log."),
	    'L',
	    [] {
		    ToggleChatLog();
	    });
	options.Keymapper.AddAction(
	    "SortInv",
	    N_("Sort Inventory"),
	    N_("Sorts the inventory."),
	    'R',
	    [] {
		    ReorganizeInventory(*MyPlayer);
	    });
#ifdef _DEBUG
	options.Keymapper.AddAction(
	    "OpenConsole",
	    N_("Console"),
	    N_("Opens Lua console."),
	    SDLK_BACKQUOTE,
	    OpenConsole);
	options.Keymapper.AddAction(
	    "DebugToggle",
	    "Debug toggle",
	    "Programming is like magic.",
	    'X',
	    [] {
		    DebugToggle = !DebugToggle;
	    });
#endif
	options.Keymapper.CommitActions();
}

void InitPadmapActions()
{
	Options &options = GetOptions();
	for (int i = 0; i < 8; ++i) {
		options.Padmapper.AddAction(
		    "BeltItem{}",
		    N_("Belt item {}"),
		    N_("Use Belt item."),
		    ControllerButton_NONE,
		    [i] {
			    Player &myPlayer = *MyPlayer;
			    if (!myPlayer.SpdList[i].isEmpty() && myPlayer.SpdList[i]._itype != ItemType::Gold) {
				    UseInvItem(INVITEM_BELT_FIRST + i);
			    }
		    },
		    nullptr,
		    CanPlayerTakeAction,
		    i + 1);
	}
	for (uint32_t i = 0; i < NumHotkeys; ++i) {
		options.Padmapper.AddAction(
		    "QuickSpell{}",
		    N_("Quick spell {}"),
		    N_("Hotkey for skill or spell."),
		    ControllerButton_NONE,
		    [i]() {
			    if (SpellSelectFlag) {
				    SetSpeedSpell(i);
				    return;
			    }
			    if (!*GetOptions().Gameplay.quickCast)
				    ToggleSpell(i);
			    else
				    QuickCast(i);
		    },
		    nullptr,
		    CanPlayerTakeAction,
		    i + 1);
	}
	options.Padmapper.AddAction(
	    "PrimaryAction",
	    N_("Primary action"),
	    N_("Attack monsters, talk to towners, lift and place inventory items."),
	    ControllerButton_BUTTON_B,
	    [] {
		    ControllerActionHeld = GameActionType_PRIMARY_ACTION;
		    LastMouseButtonAction = MouseActionType::None;
		    PerformPrimaryAction();
	    },
	    [] {
		    ControllerActionHeld = GameActionType_NONE;
		    LastMouseButtonAction = MouseActionType::None;
	    },
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "SecondaryAction",
	    N_("Secondary action"),
	    N_("Open chests, interact with doors, pick up items."),
	    ControllerButton_BUTTON_Y,
	    [] {
		    ControllerActionHeld = GameActionType_SECONDARY_ACTION;
		    LastMouseButtonAction = MouseActionType::None;
		    PerformSecondaryAction();
	    },
	    [] {
		    ControllerActionHeld = GameActionType_NONE;
		    LastMouseButtonAction = MouseActionType::None;
	    },
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "SpellAction",
	    N_("Spell action"),
	    N_("Cast the active spell."),
	    ControllerButton_BUTTON_X,
	    [] {
		    ControllerActionHeld = GameActionType_CAST_SPELL;
		    LastMouseButtonAction = MouseActionType::None;
		    PerformSpellAction();
	    },
	    [] {
		    ControllerActionHeld = GameActionType_NONE;
		    LastMouseButtonAction = MouseActionType::None;
	    },
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "CancelAction",
	    N_("Cancel action"),
	    N_("Close menus."),
	    ControllerButton_BUTTON_A,
	    [] {
		    if (DoomFlag) {
			    doom_close();
			    return;
		    }

		    GameAction action;
		    if (SpellSelectFlag)
			    action = GameAction(GameActionType_TOGGLE_QUICK_SPELL_MENU);
		    else if (invflag)
			    action = GameAction(GameActionType_TOGGLE_INVENTORY);
		    else if (SpellbookFlag)
			    action = GameAction(GameActionType_TOGGLE_SPELL_BOOK);
		    else if (QuestLogIsOpen)
			    action = GameAction(GameActionType_TOGGLE_QUEST_LOG);
		    else if (CharFlag)
			    action = GameAction(GameActionType_TOGGLE_CHARACTER_INFO);
		    ProcessGameAction(action);
	    },
	    nullptr,
	    [] { return DoomFlag || SpellSelectFlag || invflag || SpellbookFlag || QuestLogIsOpen || CharFlag; });
	options.Padmapper.AddAction(
	    "MoveUp",
	    N_("Move up"),
	    N_("Moves the player character up."),
	    ControllerButton_BUTTON_DPAD_UP,
	    [] {});
	options.Padmapper.AddAction(
	    "MoveDown",
	    N_("Move down"),
	    N_("Moves the player character down."),
	    ControllerButton_BUTTON_DPAD_DOWN,
	    [] {});
	options.Padmapper.AddAction(
	    "MoveLeft",
	    N_("Move left"),
	    N_("Moves the player character left."),
	    ControllerButton_BUTTON_DPAD_LEFT,
	    [] {});
	options.Padmapper.AddAction(
	    "MoveRight",
	    N_("Move right"),
	    N_("Moves the player character right."),
	    ControllerButton_BUTTON_DPAD_RIGHT,
	    [] {});
	options.Padmapper.AddAction(
	    "StandGround",
	    N_("Stand ground"),
	    N_("Hold to prevent the player from moving."),
	    ControllerButton_NONE,
	    [] {});
	options.Padmapper.AddAction(
	    "ToggleStandGround",
	    N_("Toggle stand ground"),
	    N_("Toggle whether the player moves."),
	    ControllerButton_NONE,
	    [] { StandToggle = !StandToggle; },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "UseHealthPotion",
	    N_("Use health potion"),
	    N_("Use health potions from belt."),
	    ControllerButton_BUTTON_LEFTSHOULDER,
	    [] { UseBeltItem(BeltItemType::Healing); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "UseManaPotion",
	    N_("Use mana potion"),
	    N_("Use mana potions from belt."),
	    ControllerButton_BUTTON_RIGHTSHOULDER,
	    [] { UseBeltItem(BeltItemType::Mana); },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "Character",
	    N_("Character"),
	    N_("Open Character screen."),
	    ControllerButton_AXIS_TRIGGERLEFT,
	    [] {
		    ProcessGameAction(GameAction { GameActionType_TOGGLE_CHARACTER_INFO });
	    });
	options.Padmapper.AddAction(
	    "Inventory",
	    N_("Inventory"),
	    N_("Open Inventory screen."),
	    ControllerButton_AXIS_TRIGGERRIGHT,
	    [] {
		    ProcessGameAction(GameAction { GameActionType_TOGGLE_INVENTORY });
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "QuestLog",
	    N_("Quest log"),
	    N_("Open Quest log."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_AXIS_TRIGGERLEFT },
	    [] {
		    ProcessGameAction(GameAction { GameActionType_TOGGLE_QUEST_LOG });
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "SpellBook",
	    N_("Spellbook"),
	    N_("Open Spellbook."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_AXIS_TRIGGERRIGHT },
	    [] {
		    ProcessGameAction(GameAction { GameActionType_TOGGLE_SPELL_BOOK });
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "DisplaySpells",
	    N_("Speedbook"),
	    N_("Open Speedbook."),
	    ControllerButton_BUTTON_A,
	    [] {
		    ProcessGameAction(GameAction { GameActionType_TOGGLE_QUICK_SPELL_MENU });
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "Toggle Automap",
	    N_("Toggle automap"),
	    N_("Toggles if automap is displayed."),
	    ControllerButton_BUTTON_LEFTSTICK,
	    DoAutoMap);
	options.Padmapper.AddAction(
	    "MouseUp",
	    N_("Move mouse up"),
	    N_("Simulates upward mouse movement."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_DPAD_UP },
	    [] {});
	options.Padmapper.AddAction(
	    "MouseDown",
	    N_("Move mouse down"),
	    N_("Simulates downward mouse movement."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_DPAD_DOWN },
	    [] {});
	options.Padmapper.AddAction(
	    "MouseLeft",
	    N_("Move mouse left"),
	    N_("Simulates leftward mouse movement."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_DPAD_LEFT },
	    [] {});
	options.Padmapper.AddAction(
	    "MouseRight",
	    N_("Move mouse right"),
	    N_("Simulates rightward mouse movement."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_DPAD_RIGHT },
	    [] {});
	auto leftMouseDown = [] {
		ControllerButtonCombo standGroundCombo = GetOptions().Padmapper.ButtonComboForAction("StandGround");
		bool standGround = StandToggle || IsControllerButtonComboPressed(standGroundCombo);
		sgbMouseDown = CLICK_LEFT;
		LeftMouseDown(standGround ? KMOD_SHIFT : KMOD_NONE);
	};
	auto leftMouseUp = [] {
		ControllerButtonCombo standGroundCombo = GetOptions().Padmapper.ButtonComboForAction("StandGround");
		bool standGround = StandToggle || IsControllerButtonComboPressed(standGroundCombo);
		LastMouseButtonAction = MouseActionType::None;
		sgbMouseDown = CLICK_NONE;
		LeftMouseUp(standGround ? KMOD_SHIFT : KMOD_NONE);
	};
	options.Padmapper.AddAction(
	    "LeftMouseClick1",
	    N_("Left mouse click"),
	    N_("Simulates the left mouse button."),
	    ControllerButton_BUTTON_RIGHTSTICK,
	    leftMouseDown,
	    leftMouseUp);
	options.Padmapper.AddAction(
	    "LeftMouseClick2",
	    N_("Left mouse click"),
	    N_("Simulates the left mouse button."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_LEFTSHOULDER },
	    leftMouseDown,
	    leftMouseUp);
	auto rightMouseDown = [] {
		ControllerButtonCombo standGroundCombo = GetOptions().Padmapper.ButtonComboForAction("StandGround");
		bool standGround = StandToggle || IsControllerButtonComboPressed(standGroundCombo);
		LastMouseButtonAction = MouseActionType::None;
		sgbMouseDown = CLICK_RIGHT;
		RightMouseDown(standGround);
	};
	auto rightMouseUp = [] {
		LastMouseButtonAction = MouseActionType::None;
		sgbMouseDown = CLICK_NONE;
	};
	options.Padmapper.AddAction(
	    "RightMouseClick1",
	    N_("Right mouse click"),
	    N_("Simulates the right mouse button."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_RIGHTSTICK },
	    rightMouseDown,
	    rightMouseUp);
	options.Padmapper.AddAction(
	    "RightMouseClick2",
	    N_("Right mouse click"),
	    N_("Simulates the right mouse button."),
	    { ControllerButton_BUTTON_BACK, ControllerButton_BUTTON_RIGHTSHOULDER },
	    rightMouseDown,
	    rightMouseUp);
	options.Padmapper.AddAction(
	    "PadHotspellMenu",
	    N_("Gamepad hotspell menu"),
	    N_("Hold to set or use spell hotkeys."),
	    ControllerButton_BUTTON_BACK,
	    [] { PadHotspellMenuActive = true; },
	    [] { PadHotspellMenuActive = false; });
	options.Padmapper.AddAction(
	    "PadMenuNavigator",
	    N_("Gamepad menu navigator"),
	    N_("Hold to access gamepad menu navigation."),
	    ControllerButton_BUTTON_START,
	    [] { PadMenuNavigatorActive = true; },
	    [] { PadMenuNavigatorActive = false; });
	auto toggleGameMenu = [] {
		bool inMenu = gmenu_is_active();
		PressEscKey();
		LastMouseButtonAction = MouseActionType::None;
		PadHotspellMenuActive = false;
		PadMenuNavigatorActive = false;
		if (!inMenu)
			gamemenu_on();
	};
	options.Padmapper.AddAction(
	    "ToggleGameMenu1",
	    N_("Toggle game menu"),
	    N_("Opens the game menu."),
	    {
	        ControllerButton_BUTTON_BACK,
	        ControllerButton_BUTTON_START,
	    },
	    toggleGameMenu);
	options.Padmapper.AddAction(
	    "ToggleGameMenu2",
	    N_("Toggle game menu"),
	    N_("Opens the game menu."),
	    {
	        ControllerButton_BUTTON_START,
	        ControllerButton_BUTTON_BACK,
	    },
	    toggleGameMenu);
	options.Padmapper.AddAction(
	    "QuickSave",
	    N_("Quick save"),
	    N_("Saves the game."),
	    ControllerButton_NONE,
	    [] { gamemenu_save_game(false); },
	    nullptr,
	    [&]() { return !gbIsMultiplayer && CanPlayerTakeAction(); });
	options.Padmapper.AddAction(
	    "QuickLoad",
	    N_("Quick load"),
	    N_("Loads the game."),
	    ControllerButton_NONE,
	    [] { gamemenu_load_game(false); },
	    nullptr,
	    [&]() { return !gbIsMultiplayer && gbValidSaveFile && ActiveStore == TalkID::None && IsGameRunning(); });
	options.Padmapper.AddAction(
	    "Item Highlighting",
	    N_("Item highlighting"),
	    N_("Show/hide items on ground."),
	    ControllerButton_NONE,
	    [] { HighlightKeyPressed(true); },
	    [] { HighlightKeyPressed(false); });
	options.Padmapper.AddAction(
	    "Toggle Item Highlighting",
	    N_("Toggle item highlighting"),
	    N_("Permanent show/hide items on ground."),
	    ControllerButton_NONE,
	    nullptr,
	    [] { ToggleItemLabelHighlight(); });
	options.Padmapper.AddAction(
	    "Hide Info Screens",
	    N_("Hide Info Screens"),
	    N_("Hide all info screens."),
	    ControllerButton_NONE,
	    [] {
		    if (CanAutomapBeToggledOff())
			    AutomapActive = false;

		    ClosePanels();
		    HelpFlag = false;
		    ChatLogFlag = false;
		    SpellSelectFlag = false;
		    if (qtextflag && leveltype == DTYPE_TOWN) {
			    qtextflag = false;
			    stream_stop();
		    }

		    CancelCurrentDiabloMsg();
		    gamemenu_off();
		    doom_close();
	    },
	    nullptr,
	    IsGameRunning);
	options.Padmapper.AddAction(
	    "Zoom",
	    N_("Zoom"),
	    N_("Zoom Game Screen."),
	    ControllerButton_NONE,
	    [] {
		    GetOptions().Graphics.zoom.SetValue(!*GetOptions().Graphics.zoom);
		    CalcViewportGeometry();
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "Pause Game",
	    N_("Pause Game"),
	    N_("Pauses the game."),
	    ControllerButton_NONE,
	    diablo_pause_game);
	options.Padmapper.AddAction(
	    "DecreaseGamma",
	    N_("Decrease Gamma"),
	    N_("Reduce screen brightness."),
	    ControllerButton_NONE,
	    DecreaseGamma,
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "IncreaseGamma",
	    N_("Increase Gamma"),
	    N_("Increase screen brightness."),
	    ControllerButton_NONE,
	    IncreaseGamma,
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "Help",
	    N_("Help"),
	    N_("Open Help Screen."),
	    ControllerButton_NONE,
	    HelpKeyPressed,
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "Screenshot",
	    N_("Screenshot"),
	    N_("Takes a screenshot."),
	    ControllerButton_NONE,
	    nullptr,
	    CaptureScreen);
	options.Padmapper.AddAction(
	    "GameInfo",
	    N_("Game info"),
	    N_("Displays game infos."),
	    ControllerButton_NONE,
	    [] {
		    EventPlrMsg(fmt::format(
		                    fmt::runtime(_(/* TRANSLATORS: {:s} means: Character Name, Game Version, Game Difficulty. */ "{:s} {:s}")),
		                    PROJECT_NAME,
		                    PROJECT_VERSION),
		        UiFlags::ColorWhite);
	    },
	    nullptr,
	    CanPlayerTakeAction);
	options.Padmapper.AddAction(
	    "SortInv",
	    N_("Sort Inventory"),
	    N_("Sorts the inventory."),
	    ControllerButton_NONE,
	    [] {
		    ReorganizeInventory(*MyPlayer);
	    });
	options.Padmapper.AddAction(
	    "ChatLog",
	    N_("Chat Log"),
	    N_("Displays chat log."),
	    ControllerButton_NONE,
	    [] {
		    ToggleChatLog();
	    });
	options.Padmapper.CommitActions();
}

void SetCursorPos(Point position)
{
	if (ControlDevice != ControlTypes::KeyboardAndMouse) {
		MousePosition = position;
		return;
	}

	LogicalToOutput(&position.x, &position.y);
	if (!demo::IsRunning())
		SDL_WarpMouseInWindow(ghMainWnd, position.x, position.y);
}

void FreeGameMem()
{
	pDungeonCels = nullptr;
	pMegaTiles = nullptr;
	pSpecialCels = std::nullopt;

	FreeMonsters();
	FreeMissileGFX();
	FreeObjectGFX();
	FreeTownerGFX();
	FreeStashGFX();
#ifndef USE_SDL1
	DeactivateVirtualGamepad();
	FreeVirtualGamepadGFX();
#endif
}

bool StartGame(bool bNewGame, bool bSinglePlayer)
{
	gbSelectProvider = true;
	ReturnToMainMenu = false;

	int initialSeed = *GetOptions().Gameplay.gameAndPlayerSeed;
	bool fixedSeed = *GetOptions().Gameplay.fixedSeed;

	if (initialSeed != -1) {
		gbSeed = (uint32_t)initialSeed;
		gbSeedNeedSet = true;
	}

	printf(">> %s: newgame=%d, single=%d\n", __func__, bNewGame, bSinglePlayer);

	do {
		if (gbSeedNeedSet) {
			// Initialize the seed once the initial seed is
			// provided. If the seed is fixed, repeat seed
			// initialization on each loop.
			InitSeedSequence(gbSeed);
			SetRndSeed(gbSeed);
			gbSeedNeedSet = fixedSeed;

			printf(">> %s: set seed=%d, fixedSeed=%d\n", __func__, gbSeed, fixedSeed);
		}

		// Arena: the hall always lives on dungeon level 1, whatever the ini option says.
		if (gbArenaMode) {
			gEpisodeDungeonLevel = 1;
			// A fresh run (start or a death restart) begins with hall 1 uncleared; a town
			// trip must keep that as it is. The depth starts at the first hall and the bot
			// is always on in the arena, whatever the ini says.
			if (bNewGame) {
				gArenaClearedKey = -1;
				gArenaReturnLevel = 0;
				gArenaRunHall = 1;
				gArenaDraftedDepth = 0;
				ArenaResetBoosts();
				bot::StartRuntimeBot();
			}
		} else if (gEpisodeDungeonLevel == 0) {
			int iniLevel = *GetOptions().Gameplay.gameLevel;
			if (iniLevel > 0)
				gEpisodeDungeonLevel = static_cast<uint8_t>(iniLevel);
		}
		gApplyHeroConfig = (gEpisodeDungeonLevel >= 2);
		// The panel's bot starts its runs at depth 1, where the gate above left the hero a
		// plain Warrior with an empty mana pool: every spell branch in bot/combat.cpp is then
		// unreachable and the "mage" run cast exactly zero times. Only the unattended bot
		// forces the config on; a hand-started training run keeps the depth gate.
		if (std::getenv("DEVX_BOT") != nullptr || std::getenv("DEVX_BOT_TRACE") != nullptr)
			gApplyHeroConfig = true;
		if (gApplyHeroConfig)
			GenerateEpisodeHeroConfig(gEpisodeDungeonLevel, gbSeed);
		// A fresh run gets the configured starting pools once; the InitPlayer() calls on
		// every later level entry must not hand them out again (free mana on each descent).
		ResetHeroConfigPools();

		gbLoadGame = false;

		// A death ends the run loop and asks for a fresh world (RequestAutoNewGame); this
		// do/while is the loop that actually repeats, so the request has to be honoured
		// here. With the stale bNewGame parameter the restart just reloaded the save that
		// the death frame had written - the same tile, the same crowd, death again, forever.
		const bool restartRequested = bot::ConsumeGameRestart() || bot::ConsumeAutoNewGame();
		if (restartRequested)
			bNewGame = true;

		// DEVX_BOT=normal (the unattended launcher): every (re)start continues the hero's own
		// save file, so a death only has to bounce this loop. It keys on the environment, not on
		// IsNormalMode(): the panel's Start bot also sets the runtime flag, and with it a
		// "New Game" from the ESC menu reloaded the old save instead of starting a new game -
		// the two modes behaved differently for the same button.
		if (std::getenv("DEVX_BOT") != nullptr && bot::IsNormalMode()) {
			gbSkipMenu = true;
			// A death restart asks for a *new* game (bNewGame), and that must not be turned
			// back into a load: forcing the load here put the hero back on the tile she died
			// on, in the same crowd, and she died there again - the endless loop.
			gbLoadGame = !bNewGame;
		}
		// The in-game panel's Start bot (StartRuntimeBot) flips runtimeNormalMode but never sets
		// DEVX_BOT, so the env-gated skip above missed it: after a death the loop fell into
		// mainmenu_select_hero_dialog and stood there forever - the reported "death stops the game
		// at hero select". A restart the bot asked for itself must skip the menu the same way the
		// unattended launcher does, however the bot was started.
		if (!gbSkipMenu && restartRequested && bot::IsNormalMode() && bot::IsEnabled()) {
			gbSkipMenu = true;
			gbLoadGame = !bNewGame;
			bot::Trace("diablo: death restart, hero menu skipped");
		}
		// A restart after a death (play.cmd sets this for its second launch): no menu, the hero is
		// read from the save, and the world is rebuilt - a new game with the same character.
		if (std::getenv("DEVX_NEWGAME_FLAG") != nullptr) {
			// Continue the save: building a fresh world here crashed the engine before the first
			// frame (the hero swap needs the world, the world needs the hero). Reloading the
			// checkpoint is the path that is known to work.
			gbSkipMenu = true;
			gbLoadGame = true;
		}

		TraceStage("start: NetInit...");
		if (!NetInit(bSinglePlayer, gbSkipMenu)) {
			gbRunGameResult = true;
			break;
		}
		TraceStage("start: NetInit done");
		gbSkipMenu = false;

		// Save 2.8 MiB of RAM by freeing all main menu resources
		// before starting the game.
		UiDestroy();
		TraceStage("start: UiDestroy done");

		gbSelectProvider = false;

		bot::TraceFmt("diablo: start bNewGame=%d load=%d difficulty=%d", bNewGame ? 1 : 0, gbLoadGame ? 1 : 0, static_cast<int>(sgGameInitInfo.nDifficulty));

		if (bNewGame) {
			// A brand-new world must not inherit bot state from the previous run. The arena's
			// "back from town" shortcut (skipSweepAfterTown, savedLevel, wentToTown) used to
			// survive into a normal new game: the hero then skipped level 1 entirely and dived
			// straight for the stairs - it read as the arena teleport leaking into a normal game.
			bot::RequestStateReset();
		}
		// A loaded game's mode comes from the save itself (the stream tail in LoadGame):
		// an arena hero saved in a hall comes back in the arena at her depth, a campaign
		// hero in the campaign. The menu flag only seeds a brand-new game.

		if (bNewGame || !gbValidSaveFile) {
			// The hero comes from the save and still carries the floor she died on; the world
			// starts in town (InitLevels). If the two disagree the bot ticks "not on the active
			// level" and stands on the spawn: put the hero on the floor the world is building.
			if (bNewGame && MyPlayer != nullptr)
				// Arena: the hero must never stand in town, not even for the frames between
				// the menu and the first hall -- she is placed on hall 1 and InitLevels
				// builds that hall around her.
				MyPlayer->setLevel(gbArenaMode ? 1 : 0);
			InitLevels();
			InitQuests();
			InitPortals();
			InitDungMsgs(*MyPlayer);
			DeltaSyncJunk();
		}
		giNumberOfLevels = gbIsHellfire ? 25 : 17;
		interface_mode uMsg = WM_DIABNEWGAME;
		if (gbValidSaveFile && gbLoadGame) {
			uMsg = WM_DIABLOADGAME;
		}
		TraceStage("start: entering RunGameLoop");
		RunGameLoop(uMsg);
		bot::TraceFmt("diablo: run loop returned (result=%d returnToMenu=%d autoNewGame=%d)", gbRunGameResult ? 1 : 0, ReturnToMainMenu ? 1 : 0,
		    bot::AutoNewGamePending() ? 1 : 0);
		NetClose();
		UnloadFonts();

		// If the player left the game into the main menu,
		// initialize main menu resources.
		if (gbRunGameResult)
			UiInitialize();
		if (ReturnToMainMenu)
			return true;
	} while (gbRunGameResult);

	SNetDestroy();
	return gbRunGameResult;
}

void diablo_quit(int exitStatus)
{
	FreeGameMem();
	music_stop();
	DiabloDeinit();
	// Same MinGW CRT teardown crash as in DiabloMain: everything is freed/flushed, leave
	// directly so closing the window is a clean exit instead of 0xC0000005.
	std::fflush(nullptr);
	std::_Exit(exitStatus);
}

#ifdef __UWP__
void (*onInitialized)() = NULL;

void setOnInitialized(void (*callback)())
{
	onInitialized = callback;
}
#endif

int DiabloMain(int argc, char **argv)
{
#ifdef _WIN32
	setvbuf(stdout, nullptr, _IOLBF, 0);
#else
	setlinebuf(stdout);
#endif

#ifdef _DEBUG
	SDL_LogSetAllPriority(SDL_LOG_PRIORITY_DEBUG);
#endif

	// DEVX_BOT_TRACE: the bot build is a GUI subsystem binary, so diagnostics go to a file.
	const char *const tracePath = std::getenv("DEVX_BOT_TRACE");
	auto traceStep = [tracePath](const char *what) {
		if (tracePath == nullptr)
			return;
		if (FILE *traceFile = std::fopen(tracePath, "a")) {
			std::fprintf(traceFile, "diablo: %s\n", what);
			std::fclose(traceFile);
		}
	};

	traceStep("start: flags");
	DiabloParseFlags(argc, argv);
	InitKeymapActions();
	InitPadmapActions();
	traceStep("done: flags");

	// Need to ensure devilutionx.mpq (and fonts.mpq if available) are loaded before attempting to read translation settings
	LoadCoreArchives();
	was_archives_init = true;
	traceStep("done: LoadCoreArchives");

	// Read settings including translation next. This will use the presence of fonts.mpq and look for assets in devilutionx.mpq
	LoadOptions();
	// The game speed option was only wired into multiplayer: a solo game always ran at the
	// built-in 20 Hz default, so [Gameplay] Speed did nothing outside of multiplayer.
	{
		const int tickRate = *GetOptions().Gameplay.tickRate;
		if (tickRate > 0)
			gnTickDelay = static_cast<uint16_t>(std::max(1000 / tickRate, 1));
	}
	// Then look for a voice pack file based on the selected translation
	LoadLanguageArchive();
	traceStep("done: LoadOptions/LoadLanguageArchive");

	ApplicationInit();
	traceStep("done: ApplicationInit");
	LuaInitialize();
	traceStep("done: LuaInitialize");
	SaveOptions();
	traceStep("done: SaveOptions");

	if (!(*GetOptions().Gameplay.shareGameStateFilename).empty()) {
		// Share whole diablo state
		shared::share_diablo_state(paths::ConfigPath() + "/" +
					   *GetOptions().Gameplay.shareGameStateFilename);
	}

	// Finally load game data
	LoadGameArchives();

	// Load dynamic data before we go into the menu as we need to initialise player characters in memory pretty early.
	LoadPlayerDataFiles();

	// TODO: We can probably load this much later (when the game is starting).
	LoadSpellData();
	LoadMissileData();
	LoadMonsterData();
	LoadItemData();
	LoadObjectData();
	traceStep("done: data tables");

	DiabloInit();
	// DEVX_BOT_TRACE: the bot build is a GUI subsystem binary, so diagnostics go to a file.
	if (const char *tracePath = std::getenv("DEVX_BOT_TRACE")) {
		if (FILE *traceFile = std::fopen(tracePath, "a")) {
			std::fprintf(traceFile, "diablo: DiabloInit done\n");
			std::fclose(traceFile);
		}
	}
#ifdef __UWP__
	onInitialized();
#endif
	SaveOptions();

	DiabloSplash();
	// Test hook: the in-game panel's Start bot flips the runtime flags but never sets an
	// environment variable, so the death-restart path could not be exercised without a human
	// clicking the button. DEVX_BOT_PANEL reproduces exactly that state.
	const char *botMode = std::getenv("DEVX_BOT");
	const bool panelSim = botMode == nullptr && std::getenv("DEVX_BOT_PANEL") != nullptr;
	if (panelSim) {
		bot::runtimeBotActive = true;
		bot::runtimeNormalMode = true;
	}
	if (botMode != nullptr || panelSim) {
		// Unattended demo: start a fresh single-player game straight away.
		// DEVX_BOT=<dungeon level>, falling back to the ini option, then level 1.
		// DEVX_BOT=normal is the full game: the hero is taken from the menu and the bot
		// keeps its own save file, so no dungeon level is forced here.
		if (!bot::IsNormalMode()) {
			int botLevel = bot::ParseBotEnvInt(botMode, -1);
			// Out-of-range values (DEVX_BOT=999) used to truncate into uint8_t below:
			// the episode level became 999 % 256 instead of a sane dungeon level.
			if (botLevel < 1 || botLevel > 24)
				botLevel = *GetOptions().Gameplay.gameLevel;
			if (botLevel < 1 || botLevel > 24)
				botLevel = 1;
			gEpisodeDungeonLevel = static_cast<uint8_t>(botLevel);
			printf(">> bot mode: starting single player at dungeon level %d\n", botLevel);
			if (const char *tracePath = std::getenv("DEVX_BOT_TRACE")) {
				if (FILE *traceFile = std::fopen(tracePath, "a")) {
					std::fprintf(traceFile, "diablo: bot mode, starting game at level %d\n", botLevel);
					std::fclose(traceFile);
				}
			}
		} else if (const char *tracePath = std::getenv("DEVX_BOT_TRACE")) {
			if (FILE *traceFile = std::fopen(tracePath, "a")) {
				std::fprintf(traceFile, "diablo: bot normal mode, continuing from the save\n");
				std::fclose(traceFile);
			}
		}
		// The game's own front end decides: a normal start goes through the menu, and the
		// engine loads or starts exactly what the player picked there. The loop serves the
		// unattended run: a death sets RequestGameRestart(), the game returns here, and the next
		// StartGame() builds a fresh world with the same hero (gbLoadGame false re-creates levels,
		// quests and monsters instead of loading them).
		// The menu path takes the hero slot from the ini (LastSinglePlayerHero); skipping the
		// menu left gSaveNumber at its default 0, so the engine silently created a level-1
		// Warrior in slot 0 instead of continuing the character the previous run played.
		// Take the same slot the menu would have offered, then let DEVX_BOT_HERO override it.
		gSaveNumber = gbIsHellfire ? *GetOptions().Hellfire.lastSinglePlayerHero : *GetOptions().Diablo.lastSinglePlayerHero;
		if (const char *heroSlot = std::getenv("DEVX_BOT_HERO")) {
			const int slot = bot::ParseBotEnvInt(heroSlot, -1);
			if (slot >= 0 && slot < MAX_CHARACTERS)
				gSaveNumber = static_cast<uint32_t>(slot);
		}
		bot::TraceFmt("diablo: bot normal, hero slot %u", gSaveNumber);
		for (;;) {
			// Arena test hook: DEVX_ARENA=1 starts the detached hall without the menu,
			// exactly as the Arena menu entry would. Set both ways: the loop restarts the
			// world after a death, and a flag left set from an arena run would turn the
			// next normal new game into the arena as well.
			const bool arenaWanted = std::getenv("DEVX_ARENA") != nullptr;
			gbArenaMode = arenaWanted;
			if (arenaWanted)
				gbIsMultiplayer = false;
			// The arena is always a new game: the hall is generated, not loaded, and the
			// save-load path explicitly turns gbArenaMode off ("loading a save is never an
			// arena run"). Without this an unattended DEVX_ARENA=1 launch just continued the
			// hero's normal save and played a regular dungeon with no arena in sight.
			bool freshWorld = bot::ConsumeGameRestart() || arenaWanted;
			// A death asks for a new game with the saved hero (RequestAutoNewGame from the
			// death frame): the same answers the hero dialog would give. Consuming only the
			// restart flag left the restart reloading the save written on the death frame -
			// the same crowd, the same tile, the same death, forever.
			if (bot::ConsumeAutoNewGame())
				freshWorld = true;
			gbSkipMenu = true;
			gbLoadGame = !freshWorld;
			StartGame(freshWorld || !(std::getenv("DEVX_BOT") != nullptr && bot::IsNormalMode()), true);
			if (!bot::ConsumeGameRestart() && !bot::AutoNewGamePending())
				break;
		}
	} else if (std::getenv("DEVX_NEWGAME_FLAG") != nullptr) {
		// Not used any more: the relaunch after a death goes through DEVX_BOT=normal instead, the
		// startup path that is known to load the saved hero correctly (this one started a level-1
		// stranger, and reading the hero by hand here crashed the engine).
		StartGame(false, true);
	} else {
		mainmenu_loop();
	}
	DiabloDeinit();
	// This MinGW build segfaults in the CRT static destructors on the way out (free inside
	// _initterm_e, seen as 0xC0000005). Everything of ours is already flushed, so leave the
	// process directly: a normal quit must not look like an access violation to the launcher.
	std::fflush(nullptr);
	std::_Exit(0);
	return 0;
}

bool TryIconCurs()
{
	if (pcurs == CURSOR_RESURRECT) {
		if (PlayerUnderCursor != nullptr) {
			NetSendCmdParam1(true, CMD_RESURRECT, PlayerUnderCursor->getId());
			NewCursor(CURSOR_HAND);
			return true;
		}

		return false;
	}

	if (pcurs == CURSOR_HEALOTHER) {
		if (PlayerUnderCursor != nullptr) {
			NetSendCmdParam1(true, CMD_HEALOTHER, PlayerUnderCursor->getId());
			NewCursor(CURSOR_HAND);
			return true;
		}

		return false;
	}

	if (pcurs == CURSOR_TELEKINESIS) {
		DoTelekinesis();
		return true;
	}

	Player &myPlayer = *MyPlayer;

	if (pcurs == CURSOR_IDENTIFY) {
		if (pcursinvitem != -1 && !IsInspectingPlayer())
			CheckIdentify(myPlayer, pcursinvitem);
		else if (pcursstashitem != StashStruct::EmptyCell) {
			Item &item = Stash.stashList[pcursstashitem];
			item._iIdentified = true;
		}
		NewCursor(CURSOR_HAND);
		return true;
	}

	if (pcurs == CURSOR_REPAIR) {
		if (pcursinvitem != -1 && !IsInspectingPlayer())
			DoRepair(myPlayer, pcursinvitem);
		else if (pcursstashitem != StashStruct::EmptyCell) {
			Item &item = Stash.stashList[pcursstashitem];
			RepairItem(item, myPlayer.getCharacterLevel());
		}
		NewCursor(CURSOR_HAND);
		return true;
	}

	if (pcurs == CURSOR_RECHARGE) {
		if (pcursinvitem != -1 && !IsInspectingPlayer())
			DoRecharge(myPlayer, pcursinvitem);
		else if (pcursstashitem != StashStruct::EmptyCell) {
			Item &item = Stash.stashList[pcursstashitem];
			RechargeItem(item, myPlayer);
		}
		NewCursor(CURSOR_HAND);
		return true;
	}

	if (pcurs == CURSOR_OIL) {
		bool changeCursor = true;
		if (pcursinvitem != -1 && !IsInspectingPlayer())
			changeCursor = DoOil(myPlayer, pcursinvitem);
		else if (pcursstashitem != StashStruct::EmptyCell) {
			Item &item = Stash.stashList[pcursstashitem];
			changeCursor = ApplyOilToItem(item, myPlayer);
		}
		if (changeCursor)
			NewCursor(CURSOR_HAND);
		return true;
	}

	if (pcurs == CURSOR_TELEPORT) {
		const SpellID spellID = myPlayer.inventorySpell;
		const SpellType spellType = SpellType::Scroll;
		const int spellFrom = myPlayer.spellFrom;
		if (IsWallSpell(spellID)) {
			Direction sd = GetDirection(myPlayer.position.tile, cursPosition);
			NetSendCmdLocParam4(true, CMD_SPELLXYD, cursPosition, static_cast<int8_t>(spellID), static_cast<uint8_t>(spellType), static_cast<uint16_t>(sd), spellFrom);
		} else if (pcursmonst != -1) {
			NetSendCmdParam4(true, CMD_SPELLID, pcursmonst, static_cast<int8_t>(spellID), static_cast<uint8_t>(spellType), spellFrom);
		} else if (PlayerUnderCursor != nullptr && !myPlayer.friendlyMode) {
			NetSendCmdParam4(true, CMD_SPELLPID, PlayerUnderCursor->getId(), static_cast<int8_t>(spellID), static_cast<uint8_t>(spellType), spellFrom);
		} else {
			NetSendCmdLocParam3(true, CMD_SPELLXY, cursPosition, static_cast<int8_t>(spellID), static_cast<uint8_t>(spellType), spellFrom);
		}
		NewCursor(CURSOR_HAND);
		return true;
	}

	if (pcurs == CURSOR_DISARM && ObjectUnderCursor == nullptr) {
		NewCursor(CURSOR_HAND);
		return true;
	}

	return false;
}

void diablo_pause_game()
{
	if (!gbIsMultiplayer) {
		if (PauseMode != 0) {
			PauseMode = 0;
			printf(">> %s: resumed\n", __func__);
		} else {
			PauseMode = 2;
			printf(">> %s: paused\n", __func__);
			sound_stop();
			qtextflag = false;
			LastMouseButtonAction = MouseActionType::None;
		}

		RedrawEverything();
	}
}

bool GameWasAlreadyPaused = false;
bool MinimizePaused = false;

bool diablo_is_focused()
{
#ifndef USE_SDL1
	return SDL_GetKeyboardFocus() == ghMainWnd;
#else
	Uint8 appState = SDL_GetAppState();
	return (appState & SDL_APPINPUTFOCUS) != 0;
#endif
}

void diablo_focus_pause()
{
	if (!movie_playing && (gbIsMultiplayer || MinimizePaused)) {
		return;
	}

	GameWasAlreadyPaused = PauseMode != 0;

	if (!GameWasAlreadyPaused) {
		PauseMode = 2;
		sound_stop();
		LastMouseButtonAction = MouseActionType::None;
	}

	SVidMute();
	music_mute();

	MinimizePaused = true;
}

void diablo_focus_unpause()
{
	if (!GameWasAlreadyPaused) {
		PauseMode = 0;
	}

	SVidUnmute();
	music_unmute();

	MinimizePaused = false;
}

bool PressEscKey()
{
	bool rv = false;

	if (DoomFlag) {
		doom_close();
		rv = true;
	}

	if (HelpFlag) {
		HelpFlag = false;
		rv = true;
	}

	if (ChatLogFlag) {
		ChatLogFlag = false;
		rv = true;
	}

	if (qtextflag) {
		qtextflag = false;
		stream_stop();
		rv = true;
	}

	if (ActiveStore != TalkID::None) {
		StoreESC();
		rv = true;
	}

	if (IsDiabloMsgAvailable()) {
		CancelCurrentDiabloMsg();
		rv = true;
	}

	if (ChatFlag) {
		ResetChat();
		rv = true;
	}

	if (DropGoldFlag) {
		control_drop_gold(SDLK_ESCAPE);
		rv = true;
	}

	if (IsWithdrawGoldOpen) {
		WithdrawGoldKeyPress(SDLK_ESCAPE);
		rv = true;
	}

	if (SpellSelectFlag) {
		SpellSelectFlag = false;
		rv = true;
	}

	if (IsLeftPanelOpen() || IsRightPanelOpen()) {
		ClosePanels();
		rv = true;
	}

	return rv;
}

void DisableInputEventHandler(const SDL_Event &event, uint16_t modState)
{
	switch (event.type) {
	case SDL_MOUSEMOTION:
		MousePosition = { event.motion.x, event.motion.y };
		return;
	case SDL_MOUSEBUTTONDOWN:
		if (sgbMouseDown != CLICK_NONE)
			return;
		switch (event.button.button) {
		case SDL_BUTTON_LEFT:
			sgbMouseDown = CLICK_LEFT;
			return;
		case SDL_BUTTON_RIGHT:
			sgbMouseDown = CLICK_RIGHT;
			return;
		default:
			return;
		}
	case SDL_MOUSEBUTTONUP:
		sgbMouseDown = CLICK_NONE;
		return;
	}

	MainWndProc(event);
}

void LoadGameLevelStopMusic(_music_id neededTrack)
{
	if (neededTrack != sgnMusicTrack)
		music_stop();
}

void LoadGameLevelStartMusic(_music_id neededTrack)
{
	if (sgnMusicTrack != neededTrack)
		music_start(neededTrack);

	if (MinimizePaused) {
		music_mute();
	}
}

void LoadGameLevelResetCursor()
{
	if (pcurs > CURSOR_HAND && pcurs < CURSOR_FIRSTITEM) {
		NewCursor(CURSOR_HAND);
	}
}

void SetRndSeedForDungeonLevel()
{
	if (setlevel) {
		// Maps are not randomly generated, but the monsters max hitpoints are.
		// So we need to ensure that we have a stable seed when generating quest/set-maps.
		// For this purpose we reuse the normal dungeon seeds.
		SetRndSeed(DungeonSeeds[static_cast<size_t>(setlvlnum)]);
	} else {
		SetRndSeed(DungeonSeeds[currlevel]);
	}
}

void LoadGameLevelFirstFlagEntry()
{
	CloseInventory();
	qtextflag = false;
	ClearUniqueItemFlags();
	if (!HeadlessMode) {
		InitInv();
		InitQuestText();
		InitInfoBoxGfx();
		InitHelp();
	}
	InitStores();
	InitAutomapOnce();
}

void LoadGameLevelStores()
{
	if (leveltype == DTYPE_TOWN) {
		SetupTownStores();
	} else {
		FreeStoreMem();
	}
}

void LoadGameLevelStash()
{
	bool isHellfireSaveGame = gbIsHellfireSaveGame;

	gbIsHellfireSaveGame = gbIsHellfire;
	LoadStash();
	gbIsHellfireSaveGame = isHellfireSaveGame;

	DevxFillStashFromEnv();
	DevxRerollStashFromEnv();
}

tl::expected<void, std::string> LoadGameLevelDungeon(bool firstflag, lvl_entry lvldir, const Player &myPlayer)
{
	if (gbArenaMode) {
		// The bot's difficulty hook runs from its own tick, after this function has already
		// spawned the hall: the first hall was built on whatever difficulty the new game
		// started with, so a forced hell run began on normal. Read the hook here instead,
		// before InitMonsters(), and every hall of the arena starts on the asked difficulty.
		if (const char *diffName = std::getenv("DEVX_BOT_TESTDIFF"); diffName != nullptr) {
			if (std::strcmp(diffName, "hell") == 0)
				sgGameInitInfo.nDifficulty = DIFF_HELL;
			else if (std::strcmp(diffName, "nightmare") == 0)
				sgGameInitInfo.nDifficulty = DIFF_NIGHTMARE;
			else
				sgGameInitInfo.nDifficulty = DIFF_NORMAL;
		}
		// Arena: an empty hall. No objects, items or monsters; uniform maximum light.
		// The hall is rebuilt from scratch every time (InitItems is skipped on this path),
		// so the item slots have to be cleared here or they pile up hall after hall: the
		// counter only ever goes up and once it reaches MAXITEMS every monster dies empty.
		ResetItemState();
		HoldThemeRooms();
		InitGolems();
		InitMissiles();
		RETURN_IF_ERROR(InitMonsters());
		// InitCorpses reads the death animations that InitMonsters loads, so it must run after it
		// (the standard path has the same order); otherwise every corpse is stored without sprites.
		InitCorpses();
		// Arena: a hall the hero comes back to must look the way it was left - the loot on the
		// floor, the corpses and the monsters still alive are all in the level file that
		// pfile_save_level() wrote when the town portal was stepped into. GenerateArena() lays
		// down the same fixed square every time, so LoadLevel() drops the saved hall back onto
		// identical tiles. Only a hall entered afresh is built empty.
		if (!firstflag && lvldir == ENTRY_WARPLVL && !gbIsMultiplayer && TempLevelFileExists()) {
			RETURN_IF_ERROR(LoadLevel());
			// The staircase and the portal are map and missile state, not part of the level file:
			// drop the flags so ArenaTick() puts both back for a hall that is already swept.
			gbArenaStairsUp = false;
			gbArenaPortalUp = false;
			memset(dLight, 0, sizeof(dLight)); // 0 is the brightest value in the light map
			SavePreLighting();
			bot::TraceFmt("arena: hall %d restored from the level file: monsters=%d items=%d", currlevel, static_cast<int>(ActiveMonsterCount), static_cast<int>(ActiveItemCount));
			IncProgress();
			IncProgress();
			IncProgress();
			return {};
		}
		ArenaOnNewFloor();
		{
			int marked = 0;
			for (int x = 0; x < MAXDUNX; x++)
				for (int y = 0; y < MAXDUNY; y++)
					if (dMonster[x][y] != 0)
						marked++;
			bot::TraceFmt("arena: hall %d (difficulty %d) active=%d marked=%d items=%d", currlevel, static_cast<int>(sgGameInitInfo.nDifficulty), static_cast<int>(ActiveMonsterCount), marked, static_cast<int>(ActiveItemCount));
			for (int i = 0; i < 6; i++)
				bot::TraceFmt("arena: mob[%d] type=%d pos=(%d,%d) hp=%d flags=0x%x", i, static_cast<int>(Monsters[i].type().type), Monsters[i].position.tile.x, Monsters[i].position.tile.y, static_cast<int>(Monsters[i].hitPoints), static_cast<unsigned>(Monsters[i].flags));
		}
		memset(dLight, 0, sizeof(dLight)); // 0 is the brightest value in the light map
		SavePreLighting();
		IncProgress();
		IncProgress();
		IncProgress();
		return {};
	}

	if (firstflag || lvldir == ENTRY_LOAD || !myPlayer._pLvlVisited[currlevel] || gbIsMultiplayer) {
		HoldThemeRooms();
		[[maybe_unused]] uint32_t mid1Seed = GetLCGEngineState();
		InitGolems();
		InitObjects();
		[[maybe_unused]] uint32_t mid2Seed = GetLCGEngineState();

		IncProgress();

		RETURN_IF_ERROR(InitMonsters());
		InitItems();
		CreateThemeRooms();

		IncProgress();

		[[maybe_unused]] uint32_t mid3Seed = GetLCGEngineState();
		InitMissiles();
		InitCorpses();
#ifdef _DEBUG
		SetDebugLevelSeedInfos(mid1Seed, mid2Seed, mid3Seed, GetLCGEngineState());
#endif
		SavePreLighting();

		IncProgress();

		if (gbIsMultiplayer)
			DeltaLoadLevel();
	} else {
		HoldThemeRooms();
		InitGolems();
		RETURN_IF_ERROR(InitMonsters());
		InitMissiles();
		InitCorpses();

		IncProgress();

		RETURN_IF_ERROR(LoadLevel());

		IncProgress();
	}
	return {};
}

void LoadGameLevelSyncPlayerEntry(lvl_entry lvldir)
{
	for (Player &player : Players) {
		if (player.plractive && player.isOnActiveLevel() && (!player._pLvlChanging || &player == MyPlayer)) {
			if (player._pHitPoints > 0) {
				if (lvldir != ENTRY_LOAD)
					SyncInitPlrPos(player);
			} else {
				dFlags[player.position.tile.x][player.position.tile.y] |= DungeonFlag::DeadPlayer;
			}
		}
	}
}

void LoadGameLevelLightVision()
{
	if (leveltype != DTYPE_TOWN) {
		memcpy(dLight, dPreLight, sizeof(dLight));                                     // resets the light on entering a level to get rid of incorrect light
		ChangeLightXY(Players[MyPlayerId].lightId, Players[MyPlayerId].position.tile); // forces player light refresh
		ProcessLightList();
		ProcessVisionList();
	}
}

void LoadGameLevelReturn()
{
	ViewPosition = GetMapReturnPosition();
	if (Quests[Q_BETRAYER]._qactive == QUEST_DONE)
		Quests[Q_BETRAYER]._qvar2 = 2;
}

void LoadGameLevelInitPlayers(bool firstflag, lvl_entry lvldir)
{
	for (Player &player : Players) {
		if (player.plractive && player.isOnActiveLevel()) {
			InitPlayerGFX(player);
			if (lvldir != ENTRY_LOAD)
				InitPlayer(player, firstflag);
		}
	}
}

void LoadGameLevelSetVisited()
{
	bool visited = false;
	for (const Player &player : Players) {
		if (player.plractive)
			visited = visited || player._pLvlVisited[currlevel];
	}
}

tl::expected<void, std::string> LoadGameLevelTown(bool firstflag, lvl_entry lvldir, const Player &myPlayer)
{
	for (int i = 0; i < MAXDUNX; i++) { // NOLINT(modernize-loop-convert)
		for (int j = 0; j < MAXDUNY; j++) {
			dFlags[i][j] |= DungeonFlag::Lit;
		}
	}

	InitTowners();
	InitStash();
	InitItems();
	InitMissiles();

	IncProgress();

	if (!firstflag && lvldir != ENTRY_LOAD && myPlayer._pLvlVisited[currlevel] && !gbIsMultiplayer)
		RETURN_IF_ERROR(LoadLevel());
	if (gbIsMultiplayer)
		DeltaLoadLevel();

	IncProgress();

	for (int x = 0; x < DMAXX; x++)
		for (int y = 0; y < DMAXY; y++)
			UpdateAutomapExplorer({ x, y }, MAP_EXP_SELF);
	return {};
}

tl::expected<void, std::string> LoadGameLevelSetLevel(bool firstflag, lvl_entry lvldir, const Player &myPlayer)
{
	LoadSetMap();
	IncProgress();
	RETURN_IF_ERROR(GetLevelMTypes());
	IncProgress();
	InitGolems();
	RETURN_IF_ERROR(InitMonsters());
	IncProgress();
	if (!HeadlessMode) {
#if !defined(USE_SDL1) && !defined(__vita__)
		InitVirtualGamepadGFX();
#endif
		RETURN_IF_ERROR(InitMissileGFX(gbIsHellfire));
		IncProgress();
	}
	InitCorpses();
	IncProgress();

	if (lvldir == ENTRY_WARPLVL)
		GetPortalLvlPos();
	IncProgress();

	for (Player &player : Players) {
		if (player.plractive && player.isOnActiveLevel()) {
			InitPlayerGFX(player);
			if (lvldir != ENTRY_LOAD)
				InitPlayer(player, firstflag);
		}
	}
	IncProgress();
	InitMultiView();
	IncProgress();

	if (firstflag || lvldir == ENTRY_LOAD || !myPlayer._pSLvlVisited[setlvlnum] || gbIsMultiplayer) {
		InitItems();
		SavePreLighting();
	} else {
		RETURN_IF_ERROR(LoadLevel());
	}
	if (gbIsMultiplayer) {
		DeltaLoadLevel();
		if (!UseMultiplayerQuests())
			ResyncQuests();
	}

	PlayDungMsgs();
	InitMissiles();
	IncProgress();
	return {};
}

tl::expected<void, std::string> LoadGameLevelStandardLevel(bool firstflag, lvl_entry lvldir, const Player &myPlayer)
{
	CreateLevel(lvldir);

	// Dungeon layout (RNG) was consumed above; now strip quest state so that
	// quest-specific monsters, objects, and staircase sealing are all skipped.
	if (*GetOptions().Gameplay.noQuests) {
		for (auto &quest : Quests) {
			quest._qactive = QUEST_NOTAVAIL;
		}
	}

	IncProgress();

	SetRndSeedForDungeonLevel();

	if (leveltype != DTYPE_TOWN) {
		RETURN_IF_ERROR(GetLevelMTypes());
		InitThemes();
		if (!HeadlessMode)
			RETURN_IF_ERROR(LoadAllGFX());
	} else if (!HeadlessMode) {
		IncProgress();

#if !defined(USE_SDL1) && !defined(__vita__)
		InitVirtualGamepadGFX();
#endif

		IncProgress();

		RETURN_IF_ERROR(InitMissileGFX(gbIsHellfire));

		IncProgress();
		IncProgress();
	}

	IncProgress();

	if (lvldir == ENTRY_RTNLVL) {
		LoadGameLevelReturn();
	}

	if (lvldir == ENTRY_WARPLVL)
		GetPortalLvlPos();

	IncProgress();

	LoadGameLevelInitPlayers(firstflag, lvldir);
	InitMultiView();

	IncProgress();

	LoadGameLevelSetVisited();

	SetRndSeedForDungeonLevel();

	if (leveltype == DTYPE_TOWN) {
		LoadGameLevelTown(firstflag, lvldir, myPlayer);
	} else {
		LoadGameLevelDungeon(firstflag, lvldir, myPlayer);
	}

	PlayDungMsgs();

	if (UseMultiplayerQuests())
		ResyncMPQuests();
	else
		ResyncQuests();
		bot::TraceFmt("dbg: LoadGameLevel end active=%d", static_cast<int>(ActiveMonsterCount));
		return {};
		}

void LoadGameLevelCrypt()
{
	if (CornerStone.isAvailable()) {
		CornerstoneLoad(CornerStone.position);
	}
	if (Quests[Q_NAKRUL]._qactive == QUEST_DONE && currlevel == 24) {
		SyncNakrulRoom();
	}
}

void LoadGameLevelCalculateCursor()
{
	// Recalculate mouse selection of entities after level change/load
	LastMouseButtonAction = MouseActionType::None;
	sgbMouseDown = CLICK_NONE;
	ResetItemlabelHighlighted(); // level changed => item changed
	pcursmonst = -1;             // ensure pcurstemp is set to a valid value
	CheckCursMove();
}

tl::expected<void, std::string> LoadGameLevel(bool firstflag, lvl_entry lvldir)
{
	_music_id neededTrack = GetLevelMusic(leveltype);

	ClearFloatingNumbers();
	LoadGameLevelStopMusic(neededTrack);
	LoadGameLevelResetCursor();
	SetRndSeedForDungeonLevel();

	IncProgress();

	RETURN_IF_ERROR(LoadTrns());
	MakeLightTable();
	RETURN_IF_ERROR(LoadLevelSOLData());

	IncProgress();

	RETURN_IF_ERROR(LoadLvlGFX());
	SetDungeonMicros();
	ClearClxDrawCache();

	IncProgress();

	if (firstflag) {
		LoadGameLevelFirstFlagEntry();
	}

	SetRndSeedForDungeonLevel();

	LoadGameLevelStores();

	if (firstflag || lvldir == ENTRY_LOAD) {
		LoadGameLevelStash();
	}

	IncProgress();

	InitAutomap();

	if (leveltype != DTYPE_TOWN && lvldir != ENTRY_LOAD) {
		InitLighting();
	}

	InitLevelMonsters();

	IncProgress();

	Player &myPlayer = *MyPlayer;

	if (setlevel) {
		RETURN_IF_ERROR(LoadGameLevelSetLevel(firstflag, lvldir, myPlayer));
	} else {
		RETURN_IF_ERROR(LoadGameLevelStandardLevel(firstflag, lvldir, myPlayer));
	}

	// Arena: the hall is the only way forward, so its portal entry has to exist before the
	// town pads are laid from Portals[] - otherwise the town has no pad and no way back.
	if (gbArenaMode && leveltype == DTYPE_TOWN)
		ArenaReturnToHall();

	SyncPortals();
	LoadGameLevelSyncPlayerEntry(lvldir);

	IncProgress();
	IncProgress();

	if (firstflag) {
		RETURN_IF_ERROR(InitMainPanel());
	}

	IncProgress();

	UpdateMonsterLights();
	UnstuckChargers();

	LoadGameLevelLightVision();

	if (leveltype == DTYPE_CRYPT) {
		LoadGameLevelCrypt();
	}

#ifndef USE_SDL1
	ActivateVirtualGamepad();
#endif
	LoadGameLevelStartMusic(neededTrack);

	CompleteProgress();

	LoadGameLevelCalculateCursor();
	return {};
}

bool game_loop(bool bStartup)
{
	uint16_t wait = bStartup ? sgGameInitInfo.nTickRate * 3 : 3;

	for (unsigned i = 0; i < wait; i++) {
		if (!multi_handle_delta()) {
			TimeoutCursor(true);
			return false;
		}
		TimeoutCursor(false);
		GameLogic();
		ClearLastSentPlayerCmd();

		if (!gbRunGame || !gbIsMultiplayer || demo::IsRunning() || demo::IsRecording() || !nthread_has_500ms_passed())
			break;
	}

	return true;
}

void diablo_color_cyc_logic()
{
	if (!*GetOptions().Graphics.colorCycling)
		return;

	if (PauseMode != 0)
		return;

	if (leveltype == DTYPE_CAVES) {
		if (setlevel && setlvlnum == Quests[Q_PWATER]._qslvl) {
			UpdatePWaterPalette();
		} else {
			palette_update_caves();
		}
	} else if (leveltype == DTYPE_HELL) {
		lighting_color_cycling();
	} else if (leveltype == DTYPE_NEST) {
		palette_update_hive();
	} else if (leveltype == DTYPE_CRYPT) {
		palette_update_crypt();
	}
}

bool IsDiabloAlive(bool playSFX)
{
	if (Quests[Q_DIABLO]._qactive == QUEST_DONE && !gbIsMultiplayer) {
		if (playSFX)
			PlaySFX(SfxID::DiabloDeath);
		return false;
	}

	return true;
}

void PrintScreen(SDL_Keycode vkey)
{
	ReleaseKey(vkey);
}

} // namespace devilution
