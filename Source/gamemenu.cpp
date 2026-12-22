/**
 * @file gamemenu.cpp
 *
 * Implementation of the in-game menu functions.
 */
#include "gamemenu.h"

#include "cursor.h"
#include "diablo_msg.hpp"
#include "engine/backbuffer_state.hpp"
#include "engine/events.hpp"
#include "engine/sound.h"
#include "engine/sound_defs.hpp"
#include "gmenu.h"
#include "headless_mode.hpp"
#include "loadsave.h"
#include "multi.h"
#include "bot/settings.h"
#include "options.h"
#include "pfile.h"
#include "qol/floatingnumbers.h"
#include "utils/language.h"
#include "utils/shared.h"

#ifndef USE_SDL1
#include "controls/touch/renderers.h"
#endif

namespace devilution {

bool isGameMenuOpen = false;

namespace {

// Forward-declare menu handlers, used by the global menu structs below.
void GamemenuPrevious(bool bActivate);
void GamemenuNewGame(bool bActivate);
void GamemenuRestartTown(bool bActivate);
void GamemenuOptions(bool bActivate);
void GamemenuMusicVolume(bool bActivate);
void GamemenuSoundVolume(bool bActivate);
void GamemenuGamma(bool bActivate);
void GamemenuSpeed(bool bActivate);
void GamemenuBotSettings(bool bActivate);
void GamemenuBotPrevious(bool bActivate);
void GamemenuGetBotSettings();
void GamemenuBotAutoPlay(bool bActivate);
void GamemenuBotHeal(bool bActivate);
void GamemenuBotMana(bool bActivate);
void GamemenuBotPotionStock(bool bActivate);
void GamemenuBotTargetLevel(bool bActivate);
void GamemenuBotCombatRange(bool bActivate);
void GamemenuBotPickupLoot(bool bActivate);
void GamemenuBotOpenContainers(bool bActivate);
void GamemenuBotBuyUpgrades(bool bActivate);

/** Contains the game menu items of the single player menu. */
TMenuItem sgSingleMenu[] = {
	// clang-format off
	// dwFlags,      pszStr,          fnMenu
	{ GMENU_ENABLED, N_("Save Game"), &gamemenu_save_game },
	{ GMENU_ENABLED, N_("Options"),   &GamemenuOptions    },
	{ GMENU_ENABLED, N_("New Game"),  &GamemenuNewGame    },
	{ GMENU_ENABLED, N_("Load Game"), &gamemenu_load_game },
	{ GMENU_ENABLED, N_("Quit Game"), &gamemenu_quit_game },
	{ GMENU_ENABLED, nullptr,         nullptr             }
	// clang-format on
};
/** Contains the game menu items of the multi player menu. */
TMenuItem sgMultiMenu[] = {
	// clang-format off
	// dwFlags,      pszStr,                fnMenu
	{ GMENU_ENABLED, N_("Options"),         &GamemenuOptions     },
	{ GMENU_ENABLED, N_("New Game"),        &GamemenuNewGame     },
	{ GMENU_ENABLED, N_("Restart In Town"), &GamemenuRestartTown },
	{ GMENU_ENABLED, N_("Quit Game"),       &gamemenu_quit_game  },
	{ GMENU_ENABLED, nullptr,               nullptr              },
	// clang-format on
};
TMenuItem sgOptionsMenu[] = {
	// clang-format off
	// dwFlags,                     pszStr,              fnMenu
	{ GMENU_ENABLED | GMENU_SLIDER, nullptr,             &GamemenuMusicVolume  },
	{ GMENU_ENABLED | GMENU_SLIDER, nullptr,             &GamemenuSoundVolume  },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Gamma"),         &GamemenuGamma        },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Speed"),         &GamemenuSpeed        },
	{ GMENU_ENABLED               , N_("Bot Settings"),  &GamemenuBotSettings  },
	{ GMENU_ENABLED               , N_("Previous Menu"), &GamemenuPrevious     },
	{ GMENU_ENABLED               , nullptr,             nullptr               },
	// clang-format on
};

/** @brief Indexes into sgBotMenu. */
enum BotMenuItem : int {
	BotMenuAutoPlay = 0,
	BotMenuHeal,
	BotMenuMana,
	BotMenuPotionStock,
	BotMenuTargetLevel,
	BotMenuCombatRange,
	BotMenuPickupLoot,
	BotMenuOpenContainers,
	BotMenuBuyUpgrades,
	BotMenuPrevious,
};

/**
 * Contains the bot settings reachable from the ESC menu of a running game
 * (Options -> Bot Settings). The visible core subset lives here so it can be
 * retuned mid-run; the full list is Settings -> Gameplay in the main menu.
 * Every entry writes the same Gameplay option the bot reads per tick, so a
 * change applies from the next decision, with no restart and no reload.
 */
TMenuItem sgBotMenu[] = {
	// clang-format off
	{ GMENU_ENABLED               , N_("Auto-play (bot): On"),  &GamemenuBotAutoPlay     },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Bot heal %"),           &GamemenuBotHeal         },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Bot mana %"),           &GamemenuBotMana         },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Potion stock"),         &GamemenuBotPotionStock  },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Target level"),         &GamemenuBotTargetLevel  },
	{ GMENU_ENABLED | GMENU_SLIDER, N_("Combat range"),         &GamemenuBotCombatRange  },
	{ GMENU_ENABLED               , N_("Pick up loot: On"),     &GamemenuBotPickupLoot   },
	{ GMENU_ENABLED               , N_("Open containers: On"),  &GamemenuBotOpenContainers    },
	{ GMENU_ENABLED               , N_("Buy upgrades: On"),     &GamemenuBotBuyUpgrades  },
	{ GMENU_ENABLED               , N_("Previous Menu"),        &GamemenuBotPrevious     },
	{ GMENU_ENABLED               , nullptr,                    nullptr                  }
	// clang-format on
};
/** Specifies the menu names for music enabled and disabled. */
const char *const MusicToggleNames[] = {
	N_("Music"),
	N_("Music Disabled"),
};
/** Specifies the menu names for sound enabled and disabled. */
const char *const SoundToggleNames[] = {
	N_("Sound"),
	N_("Sound Disabled"),
};

void GamemenuUpdateSingle()
{
	sgSingleMenu[3].setEnabled(gbValidSaveFile);

	bool enable = MyPlayer->_pmode != PM_DEATH && !MyPlayerIsDead;

	sgSingleMenu[0].setEnabled(enable);
}

void GamemenuUpdateMulti()
{
	sgMultiMenu[2].setEnabled(MyPlayerIsDead);
}

void GamemenuPrevious(bool /*bActivate*/)
{
	gamemenu_on();
}

void GamemenuNewGame(bool /*bActivate*/)
{
	for (Player &player : Players) {
		player._pmode = PM_QUIT;
		player._pInvincible = true;
	}

	MyPlayerIsDead = false;
	if (!HeadlessMode) {
		RedrawEverything();
		scrollrt_draw_game_screen();
	}
	CornerStone.activated = false;
	gbRunGame = false;
	gamemenu_off();
}

void GamemenuRestartTown(bool /*bActivate*/)
{
	NetSendCmd(true, CMD_RETOWN);
}

void GamemenuSoundMusicToggle(const char *const *names, TMenuItem *menuItem, int volume)
{
	if (gbSndInited) {
		menuItem->addFlags(GMENU_ENABLED | GMENU_SLIDER);
		menuItem->pszStr = names[0];
		gmenu_slider_steps(menuItem, VOLUME_STEPS);
		gmenu_slider_set(menuItem, VOLUME_MIN, VOLUME_MAX, volume);
		return;
	}

	menuItem->removeFlags(GMENU_ENABLED | GMENU_SLIDER);
	menuItem->pszStr = names[1];
}

int GamemenuSliderMusicSound(TMenuItem *menuItem)
{
	return gmenu_slider_get(menuItem, VOLUME_MIN, VOLUME_MAX);
}

void GamemenuGetMusic()
{
	GamemenuSoundMusicToggle(MusicToggleNames, sgOptionsMenu, sound_get_or_set_music_volume(1));
}

void GamemenuGetSound()
{
	GamemenuSoundMusicToggle(SoundToggleNames, &sgOptionsMenu[1], sound_get_or_set_sound_volume(1));
}

void GamemenuGetGamma()
{
	gmenu_slider_steps(&sgOptionsMenu[2], 15);
	gmenu_slider_set(&sgOptionsMenu[2], 30, 100, UpdateGamma(0));
}

void GamemenuGetSpeed()
{
	if (gbIsMultiplayer) {
		sgOptionsMenu[3].removeFlags(GMENU_ENABLED | GMENU_SLIDER);
		if (sgGameInitInfo.nTickRate >= 50)
			sgOptionsMenu[3].pszStr = _("Speed: Fastest").data();
		else if (sgGameInitInfo.nTickRate >= 40)
			sgOptionsMenu[3].pszStr = _("Speed: Faster").data();
		else if (sgGameInitInfo.nTickRate >= 30)
			sgOptionsMenu[3].pszStr = _("Speed: Fast").data();
		else if (sgGameInitInfo.nTickRate == 20)
			sgOptionsMenu[3].pszStr = _("Speed: Normal").data();
		return;
	}

	sgOptionsMenu[3].addFlags(GMENU_ENABLED | GMENU_SLIDER);

	sgOptionsMenu[3].pszStr = _("Speed").data();
	gmenu_slider_steps(&sgOptionsMenu[3], 46);
	gmenu_slider_set(&sgOptionsMenu[3], 20, 50, sgGameInitInfo.nTickRate);
}

int GamemenuSliderGamma()
{
	return gmenu_slider_get(&sgOptionsMenu[2], 30, 100);
}

/** @brief Allowed slider stops, mirroring the Gameplay option entry lists in options.cpp. */
constexpr int BotHealEntries[] = { 20, 30, 40, 50, 60, 70, 80 };
constexpr int BotManaEntries[] = { 5, 15, 25, 35, 45, 55 };
constexpr int BotPotionStockEntries[] = { 0, 5, 10, 15, 20, 25, 30 };
constexpr int BotTargetLevelEntries[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24 };
constexpr int BotCombatRangeEntries[] = { 10, 20, 30, 40, 60, 90 };

/** @brief Snap a bot slider's raw position to the option's allowed stops and store it. */
template <typename Entry>
void GamemenuBotSliderChanged(TMenuItem *item, int min, int max, Entry &option, std::span<const int> entries)
{
	option.SetValue(bot::SnapBotInt(gmenu_slider_get(item, min, max), entries));
	gmenu_slider_set(item, min, max, *option);
}

void GamemenuBotSettings(bool /*bActivate*/)
{
	GamemenuGetBotSettings();
	gmenu_set_items(sgBotMenu, nullptr);
}

void GamemenuBotPrevious(bool /*bActivate*/)
{
	GamemenuOptions(false);
}

/** @brief Refresh labels and slider positions from the live Gameplay bot options. */
void GamemenuGetBotSettings()
{
	GameplayOptions &gameplay = GetOptions().Gameplay;
	sgBotMenu[BotMenuAutoPlay].pszStr = *gameplay.botAuto ? _("Auto-play (bot): On").data() : _("Auto-play (bot): Off").data();
	sgBotMenu[BotMenuPickupLoot].pszStr = *gameplay.botPickupLoot ? _("Pick up loot: On").data() : _("Pick up loot: Off").data();
	sgBotMenu[BotMenuOpenContainers].pszStr = *gameplay.botOpenContainers ? _("Open containers: On").data() : _("Open containers: Off").data();
	sgBotMenu[BotMenuBuyUpgrades].pszStr = *gameplay.botBuyUpgrades ? _("Buy upgrades: On").data() : _("Buy upgrades: Off").data();
	gmenu_slider_steps(&sgBotMenu[BotMenuHeal], 60);
	gmenu_slider_set(&sgBotMenu[BotMenuHeal], 20, 80, bot::ClampBotRange(*gameplay.botHealPercent, 20, 80, 60));
	gmenu_slider_steps(&sgBotMenu[BotMenuMana], 50);
	gmenu_slider_set(&sgBotMenu[BotMenuMana], 5, 55, bot::ClampBotRange(*gameplay.botManaPercent, 5, 55, 25));
	gmenu_slider_steps(&sgBotMenu[BotMenuPotionStock], 30);
	gmenu_slider_set(&sgBotMenu[BotMenuPotionStock], 0, 30, bot::ClampBotRange(*gameplay.botPotionStock, 0, 30, 15));
	gmenu_slider_steps(&sgBotMenu[BotMenuTargetLevel], 23);
	gmenu_slider_set(&sgBotMenu[BotMenuTargetLevel], 1, 24, bot::ClampBotRange(*gameplay.botTargetLevel, 1, 24, 16));
	gmenu_slider_steps(&sgBotMenu[BotMenuCombatRange], 80);
	gmenu_slider_set(&sgBotMenu[BotMenuCombatRange], 10, 90, bot::ClampBotRange(*gameplay.botAttackRadius, 10, 90, 40));
}

void GamemenuBotAutoPlay(bool bActivate)
{
	if (bActivate) {
		OptionEntryBoolean &option = GetOptions().Gameplay.botAuto;
		option.SetValue(!*option);
		GamemenuGetBotSettings();
	}
}

void GamemenuBotHeal(bool bActivate)
{
	TMenuItem *item = &sgBotMenu[BotMenuHeal];
	if (!bActivate)
		GamemenuBotSliderChanged(item, 20, 80, GetOptions().Gameplay.botHealPercent, BotHealEntries);
	else
		gmenu_slider_set(item, 20, 80, bot::ClampBotRange(*GetOptions().Gameplay.botHealPercent, 20, 80, 60));
}

void GamemenuBotMana(bool bActivate)
{
	TMenuItem *item = &sgBotMenu[BotMenuMana];
	if (!bActivate)
		GamemenuBotSliderChanged(item, 5, 55, GetOptions().Gameplay.botManaPercent, BotManaEntries);
	else
		gmenu_slider_set(item, 5, 55, bot::ClampBotRange(*GetOptions().Gameplay.botManaPercent, 5, 55, 25));
}

void GamemenuBotPotionStock(bool bActivate)
{
	TMenuItem *item = &sgBotMenu[BotMenuPotionStock];
	if (!bActivate)
		GamemenuBotSliderChanged(item, 0, 30, GetOptions().Gameplay.botPotionStock, BotPotionStockEntries);
	else
		gmenu_slider_set(item, 0, 30, bot::ClampBotRange(*GetOptions().Gameplay.botPotionStock, 0, 30, 15));
}

void GamemenuBotTargetLevel(bool bActivate)
{
	TMenuItem *item = &sgBotMenu[BotMenuTargetLevel];
	if (!bActivate)
		GamemenuBotSliderChanged(item, 1, 24, GetOptions().Gameplay.botTargetLevel, BotTargetLevelEntries);
	else
		gmenu_slider_set(item, 1, 24, bot::ClampBotRange(*GetOptions().Gameplay.botTargetLevel, 1, 24, 16));
}

void GamemenuBotCombatRange(bool bActivate)
{
	TMenuItem *item = &sgBotMenu[BotMenuCombatRange];
	if (!bActivate)
		GamemenuBotSliderChanged(item, 10, 90, GetOptions().Gameplay.botAttackRadius, BotCombatRangeEntries);
	else
		gmenu_slider_set(item, 10, 90, bot::ClampBotRange(*GetOptions().Gameplay.botAttackRadius, 10, 90, 40));
}

void GamemenuBotPickupLoot(bool bActivate)
{
	if (bActivate) {
		OptionEntryBoolean &option = GetOptions().Gameplay.botPickupLoot;
		option.SetValue(!*option);
		GamemenuGetBotSettings();
	}
}

void GamemenuBotOpenContainers(bool bActivate)
{
	if (bActivate) {
		OptionEntryBoolean &option = GetOptions().Gameplay.botOpenContainers;
		option.SetValue(!*option);
		GamemenuGetBotSettings();
	}
}

void GamemenuBotBuyUpgrades(bool bActivate)
{
	if (bActivate) {
		OptionEntryBoolean &option = GetOptions().Gameplay.botBuyUpgrades;
		option.SetValue(!*option);
		GamemenuGetBotSettings();
	}
}

void GamemenuOptions(bool /*bActivate*/)
{
	GamemenuGetMusic();
	GamemenuGetSound();
	GamemenuGetGamma();
	GamemenuGetSpeed();
	gmenu_set_items(sgOptionsMenu, nullptr);
}

void GamemenuMusicVolume(bool bActivate)
{
	if (bActivate) {
		if (gbMusicOn) {
			gbMusicOn = false;
			music_stop();
			sound_get_or_set_music_volume(VOLUME_MIN);
		} else {
			gbMusicOn = true;
			sound_get_or_set_music_volume(VOLUME_MAX);
			music_start(GetLevelMusic(leveltype));
		}
	} else {
		int volume = GamemenuSliderMusicSound(&sgOptionsMenu[0]);
		sound_get_or_set_music_volume(volume);
		if (volume == VOLUME_MIN) {
			if (gbMusicOn) {
				gbMusicOn = false;
				music_stop();
			}
		} else if (!gbMusicOn) {
			gbMusicOn = true;
			music_start(GetLevelMusic(leveltype));
		}
	}

	GamemenuGetMusic();
}

void GamemenuSoundVolume(bool bActivate)
{
	if (bActivate) {
		if (gbSoundOn) {
			gbSoundOn = false;
			sound_stop();
			sound_get_or_set_sound_volume(VOLUME_MIN);
		} else {
			gbSoundOn = true;
			sound_get_or_set_sound_volume(VOLUME_MAX);
		}
	} else {
		int volume = GamemenuSliderMusicSound(&sgOptionsMenu[1]);
		sound_get_or_set_sound_volume(volume);
		if (volume == VOLUME_MIN) {
			if (gbSoundOn) {
				gbSoundOn = false;
				sound_stop();
			}
		} else if (!gbSoundOn) {
			gbSoundOn = true;
		}
	}
	PlaySFX(SfxID::MenuMove);
	GamemenuGetSound();
}

void GamemenuGamma(bool bActivate)
{
	int gamma;
	if (bActivate) {
		gamma = UpdateGamma(0);
		if (gamma == 30)
			gamma = 100;
		else
			gamma = 30;
	} else {
		gamma = GamemenuSliderGamma();
	}

	UpdateGamma(gamma);
	GamemenuGetGamma();
}

void GamemenuSpeed(bool bActivate)
{
	if (bActivate) {
		if (sgGameInitInfo.nTickRate != 20)
			sgGameInitInfo.nTickRate = 20;
		else
			sgGameInitInfo.nTickRate = 50;
		gmenu_slider_set(&sgOptionsMenu[3], 20, 50, sgGameInitInfo.nTickRate);
	} else {
		sgGameInitInfo.nTickRate = gmenu_slider_get(&sgOptionsMenu[3], 20, 50);
	}

	GetOptions().Gameplay.tickRate.SetValue(sgGameInitInfo.nTickRate);
	gnTickDelay = 1000 / sgGameInitInfo.nTickRate;
}

} // namespace

void gamemenu_quit_game(bool bActivate)
{
	GamemenuNewGame(bActivate);
#ifndef NOEXIT
	gbRunGameResult = false;
#else
	ReturnToMainMenu = true;
#endif
}

void gamemenu_new_game()
{
	GamemenuNewGame(false);
}

void gamemenu_load_game(bool /*bActivate*/)
{
	printf(">> %s:%d\n", __func__, __LINE__);

	EventHandler newHandler = { DisableInputEventHandler, SDL_PollEvent };
	EventHandler prevHandler = SetEventHandler(newHandler);
	gamemenu_off();
	ClearFloatingNumbers();
	NewCursor(CURSOR_NONE);
	InitDiabloMsg(EMSG_LOADING);
	RedrawEverything();
	DrawAndBlit();
#ifndef USE_SDL1
	DeactivateVirtualGamepad();
	FreeVirtualGamepadTextures();
#endif
	if (tl::expected<void, std::string> result = LoadGame(false); !result.has_value()) {
		app_fatal(result.error());
	}
#if !defined(USE_SDL1) && !defined(__vita__)
	if (renderer != nullptr) {
		InitVirtualGamepadTextures(*renderer);
	}
#endif
	NewCursor(CURSOR_HAND);
	ClrDiabloMsg();
	CornerStone.activated = false;
	PaletteFadeOut(8);
	MyPlayerIsDead = false;
	RedrawEverything();
	DrawAndBlit();
	LoadPWaterPalette();
	PaletteFadeIn(8);
	NewCursor(CURSOR_HAND);
	interface_msg_pump();
	SetEventHandler(prevHandler);
	shared::game_loads++;
}

void gamemenu_save_game(bool /*bActivate*/)
{
	printf(">> %s:%d\n", __func__, __LINE__);

	if (pcurs != CURSOR_HAND) {
		return;
	}

	if (MyPlayer->_pmode == PM_DEATH || MyPlayerIsDead) {
		gamemenu_off();
		return;
	}

	EventHandler newHandler = { DisableInputEventHandler, SDL_PollEvent };
	EventHandler prevHandler = SetEventHandler(newHandler);
	NewCursor(CURSOR_NONE);
	gamemenu_off();
	InitDiabloMsg(EMSG_SAVING);
	RedrawEverything();
	DrawAndBlit();
	uint32_t currentTime = SDL_GetTicks();
	SaveGame();
	ClrDiabloMsg();
	InitDiabloMsg(EMSG_GAME_SAVED, currentTime + 1000 - SDL_GetTicks());
	RedrawEverything();
	NewCursor(CURSOR_HAND);
	if (CornerStone.activated) {
		CornerstoneSave();
		SaveOptions();
	}
	interface_msg_pump();
	SetEventHandler(prevHandler);
	shared::game_saves++;
}

void gamemenu_on()
{
	isGameMenuOpen = true;
	if (!gbIsMultiplayer) {
		gmenu_set_items(sgSingleMenu, GamemenuUpdateSingle);
	} else {
		gmenu_set_items(sgMultiMenu, GamemenuUpdateMulti);
	}
	PressEscKey();
}

void gamemenu_off()
{
	isGameMenuOpen = false;
	gmenu_set_items(nullptr, nullptr);
}

void gamemenu_handle_previous()
{
	if (gmenu_is_active())
		gamemenu_off();
	else
		gamemenu_on();
}

} // namespace devilution
