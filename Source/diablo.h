/**
 * @file diablo.h
 *
 * Interface of the main game initialization functions.
 */
#pragma once

#include <cstdint>

#include <SDL.h>

#ifdef USE_SDL1
#include "utils/sdl2_to_1_2_backports.h"
#endif

#ifdef _DEBUG
#include "monstdat.h"
#endif
#include "levels/gendung.h"
#include "utils/attributes.h"
#include "utils/endian_read.hpp"

namespace devilution {

struct Player;
struct Monster;

constexpr uint32_t GameIdDiabloFull = LoadBE32("DRTL");
constexpr uint32_t GameIdDiabloSpawn = LoadBE32("DSHR");
constexpr uint32_t GameIdHellfireFull = LoadBE32("HRTL");
constexpr uint32_t GameIdHellfireSpawn = LoadBE32("HSHR");
#define GAME_ID (gbIsHellfire ? (gbIsSpawn ? GameIdHellfireSpawn : GameIdHellfireFull) : (gbIsSpawn ? GameIdDiabloSpawn : GameIdDiabloFull))

#define NUMLEVELS 25

enum clicktype : int8_t {
	CLICK_NONE,
	CLICK_LEFT,
	CLICK_RIGHT,
};

/**
 * @brief Specifies what game logic step is currently executed
 */
enum class GameLogicStep : uint8_t {
	None,
	ProcessPlayers,
	ProcessMonsters,
	ProcessObjects,
	ProcessMissiles,
	ProcessItems,
	ProcessTowners,
	ProcessItemsTown,
	ProcessMissilesTown,
};

enum class MouseActionType : uint8_t {
	None,
	Walk,
	Spell,
	SpellMonsterTarget,
	SpellPlayerTarget,
	Attack,
	AttackMonsterTarget,
	AttackPlayerTarget,
	OperateObject,
};

extern uint32_t DungeonSeeds[NUMLEVELS];
extern DVL_API_FOR_TEST std::optional<uint32_t> LevelSeeds[NUMLEVELS];
extern Point MousePosition;
extern DVL_API_FOR_TEST bool gbRunGame;
extern bool gbRunGameResult;
extern bool ReturnToMainMenu;
extern bool gbProcessPlayers;
extern DVL_API_FOR_TEST bool gbLoadGame;
extern bool cineflag;
/* These are defined in fonts.h */
extern void FontsCleanup();
extern DVL_API_FOR_TEST int PauseMode;
extern clicktype sgbMouseDown;
extern uint16_t gnTickDelay;
extern char gszProductName[64];

extern MouseActionType LastMouseButtonAction;

void InitKeymapActions();
void SetCursorPos(Point position);
void FreeGameMem();
bool StartGame(bool bNewGame, bool bSinglePlayer);
[[noreturn]] void diablo_quit(int exitStatus);
int DiabloMain(int argc, char **argv);
bool TryIconCurs();
void diablo_pause_game();
bool diablo_is_focused();
void diablo_focus_pause();
void diablo_focus_unpause();
bool PressEscKey();
void DisableInputEventHandler(const SDL_Event &event, uint16_t modState);
tl::expected<void, std::string> LoadGameLevel(bool firstflag, lvl_entry lvldir);
// Arena: the tile of the open red portal that leads to the next hall, or (-1,-1) while it is closed.
Point ArenaPortalTarget();

// Arena: the endless depth this run has reached (1 = the first hall of a fresh run). The
// descent counts this, not currlevel: the physical hall cycles fifteen floors per
// difficulty while the run itself goes on for ever. Persisted in the save stream tail.
int ArenaRunHall();

// Arena: restore the endless depth from a save (LoadGame tail). Also turns the bot on for
// an arena run loaded from a save, so the run moves from its first tick.
void ArenaLoadProgressFrom(int depth);

// Arena: the tile the keeper beside the red portal stands on, or (-1,-1) while no
// keeper has taken his place in this hall.
Point ArenaNpcTile();

// Arena: the keeper's trade line was spoken (monster.cpp) - his counter opens as soon
// as the text window closes (ArenaTick).
void ArenaArmNpcShop();

/** Arena: the permanent boons a run collects. Identical cards stack without a cap. The
 *  counts live in their own member of the save archive; the saved base stats already
 *  carry the boosts, so loading never re-applies them. */
enum ArenaBoost : int {
	ArenaBoostStr,
	ArenaBoostDex,
	ArenaBoostMag,
	ArenaBoostVit,
	ArenaBoostHp,
	ArenaBoostMp,
	ArenaBoostAll,
	ArenaBoostHpBig,
	ArenaBoostMpBig,
	ArenaBoostSpell,
	ArenaBoostWeapon,
	ArenaBoostHpHuge,
	ArenaBoostAllBig,
	ArenaBoostHealNow,
	ArenaBoostManaNow,
	ArenaBoostPotionDrop,
	ArenaBoostFlatDam,
	ArenaBoostResWard,
	ArenaBoostMidas,
	ArenaBoostSpellLearn,
	ArenaBoostRegenHp,
	ArenaBoostRegenMp,
	ArenaBoostCrit,
	ArenaBoostLifesteal,
	ArenaBoostReduce,
	ArenaBoostElixirStr,
	ArenaBoostElixirDex,
	ArenaBoostElixirMag,
	ArenaBoostElixirVit,
	ArenaBoostTrinket,
	ArenaBoostFlatDamBig,
	ArenaBoostDmgAmp,
	ArenaBoostBoomKill,
	ArenaBoostNova,
	ArenaBoostPhoenix,
	ArenaBoostGolemPal,
	ArenaBoostFreeCast,
	ArenaBoostWeaponBig,
	ArenaBoostSecondWind,
	ArenaBoostAegis,
	ArenaBoostCount,
};

int ArenaBoostCountOf(int boost);
void ArenaResetBoosts();
void ArenaLoadBoosts(const std::byte *data, int count, int cheatUsed);
std::string ArenaBoonsSummary();

// Arena: the boon draft (three cards after every descent). While it is open the world
// is frozen: GameLogic returns early and only the cards are drawn and polled.
bool ArenaDraftOpen();
void ArenaDraftDraw(const Surface &out);

/** Arena: everything the taken cards add up to, recomputed from the counts on demand.
 *  Combos are derived here too (Blood Hunter: crit+lifesteal; Inferno: amp+boom;
 *  Immortal: phoenix+regen; Archmage: spell picks+free casts). */
struct ArenaPassives {
	int flatDam = 0;            ///< added to _pDamageMod (CalcPlrInv hook)
	int dmgAmpPct = 0;          ///< % on hero-caused damage (ApplyMonsterDamage)
	int critPct = 0;            ///< % chance of a x3 hit
	int lifestealPct = 0;       ///< % of damage dealt healed back
	int reductionPct = 0;       ///< % less damage taken (ApplyPlrDamage)
	int freeCastPct = 0;        ///< % of spells cast for free
	int potionDropBonusPct = 0; ///< extra vermin potion-drop chance
	int boomPct = 0;            ///< % chance a hero kill explodes
	int novaCards = 0;          ///< cards of the periodic nova aura
	int regenHpPerSec = 0;      ///< whole life points per second
	int regenMpPerSec = 0;      ///< whole mana points per second
	int resistAll = 0;          ///< added to every resistance (capped in the hook)
	int midasCards = 0;         ///< bonus gold piles from boss-wave kills
	int cheatCharges = 0;       ///< phoenix feathers still in hand
	bool bloodHunter = false;   ///< combo: crits lifesteal double
	bool inferno = false;       ///< combo: explosions bite harder and oftener
	bool immortalCombo = false; ///< combo: the feather restores 60% instead of 40%
};

ArenaPassives ArenaGetPassives();
/// CalcPlrInv hook: fold the stat passives (flat damage, resists) into the recalc.
void ArenaApplyStatPassives(Player &player);
/// ApplyPlrDamage hook: spend a phoenix feather to refuse a death.
bool ArenaConsumeCheatDeath();
int ArenaCheatUsedOf();
/// M_StartKill hook: the Walking Bomb goes off.
void ArenaOnKillExplosion(const Monster &monster, const Player &player);
// Arena: true while the staircase down of this hall is placed and the tile belongs to its
// landing. Stepping there moves the hero on to the next hall, so a pile of loot lying on it
// can never be picked up - it must not keep the loot pass alive.
bool ArenaStairsTile(Point tile);
// Arena: the current hall was cleared and must stay empty after a town trip.
bool ArenaFloorCleared();
// Arena: a hall counts as swept while fewer than this many monsters still stand in it. The
// last stragglers hug the walls, and chasing them across an empty hall is a loop, not a fight:
// the boss wave rises and the loot pass opens at this count instead of at zero. They are still
// fought when they come into reach; nothing goes looking for them.
inline constexpr int ArenaLootThreshold = 10;
bool IsDiabloAlive(bool playSFX);
void PrintScreen(SDL_Keycode vkey);

/**
 * @param bStartup Process additional ticks before returning
 */
bool game_loop(bool bStartup);
void diablo_color_cyc_logic();

/* rdata */

#ifdef _DEBUG
extern bool DebugDisableNetworkTimeout;
#endif

/**
 * @brief Specifies what game logic step is currently executed
 */
extern GameLogicStep gGameLogicStep;

#ifdef __UWP__
void setOnInitialized(void (*)());
#endif

} // namespace devilution
