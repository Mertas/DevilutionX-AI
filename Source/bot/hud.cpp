/**
 * @file bot/hud.cpp
 *
 * The floor at a glance, drawn over the game in the top-right corner: three counters, the phase the
 * level is at, the run's own statistics, the quest list of the current level and the chronicle of the last noteworthy moments.
 *
 * The counters answer "is there anything left here?" without opening the trace: monsters still
 * breathing, piles the loot queue wants to pick up, and every container, sarcophagus, bookcase
 * and standing barrel that is still untouched. The phase block says which of the three passes the
 * level is at and how long it has been on it; the run block totals what the hero has earned and
 * survived since the bot started, in town as well as below.
 */
#include "bot/hud.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

#include "bot.h"
#include "bot/combat.h"
#include "bot/items.h"
#include "bot/loot.h"
#include "bot/move.h"
#include "bot/objects.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/supervisor.h"
#include "bot/trace.h"
#include "diablo.h"
#include "engine/render/text_render.hpp"
#include "items.h"
#include "objects.h"
#include "panels/mainpanel.hpp"
#include "player.h"
#include "qol/stash.h"
#include "quests.h"
#include "utils/display.h"
#include "utils/language.h"

namespace devilution::bot {

namespace {

constexpr int HudTop = 12;
constexpr int HudLineHeight = 15;
constexpr int HudWidth = 190;
constexpr int HudRightMargin = 12;
constexpr int HudQuestLines = 4;

/** @brief Where the two order buttons sit: bottom right corner, in the main panel's own button art. */
constexpr int HudButtonGap = 6;
constexpr int HudButtonMargin = 8;

Rectangle HudButtonRect(int screenWidth, int screenHeight, bool right)
{
	const Size size = MainPanelButtonSize();
	// Anchored on the right edge of the surface: the right button's own width has to come off the
	// margin as well, or the pair hangs half off the screen (out=1820 put "to town" at 1808..1871).
	const int left = screenWidth - HudButtonMargin - size.width - (right ? 0 : size.width + HudButtonGap);
	return Rectangle { { left, screenHeight - HudButtonMargin - size.height }, size };
}

/** @brief A button; the standing order is drawn pressed so it reads as the one that is on. */
void DrawOrderButton(const Surface &out, bool right, std::string_view text, bool active)
{
	const Rectangle rect = HudButtonRect(out.w(), out.h(), right);
	DrawPanelButton(out, rect.position, text, active);
}

/** @brief Bargain buttons: a second row directly above the order buttons, the same span across. */
Rectangle BargainButtonRect(int screenWidth, int screenHeight, int slot)
{
	const Size size = MainPanelButtonSize();
	const int orderY = screenHeight - HudButtonMargin - size.height;
	const int y = orderY - HudButtonGap - size.height;
	const int x = screenWidth - HudButtonMargin - size.width * (3 - slot) - HudButtonGap * (2 - slot);
	return Rectangle { { x, y }, size };
}

void DrawBargainButton(const Surface &out, int slot, std::string_view text, bool active)
{
	const Rectangle rect = BargainButtonRect(out.w(), out.h(), slot);
	DrawPanelButton(out, rect.position, text, active);
}

/** @brief One line of the block: labels hug the left edge, numbers the right one. */
void DrawHudText(const Surface &out, int line, std::string_view text, UiFlags color, bool rightAlign)
{
	const Rectangle rect { { out.w() - HudWidth - HudRightMargin, HudTop + line * HudLineHeight }, { HudWidth, HudLineHeight } };
	UiFlags flags = color | UiFlags::FontSize12 | UiFlags::Outlined;
	if (rightAlign)
		flags |= UiFlags::AlignRight;
	DrawString(out, text, rect, { .flags = flags, .lineHeight = HudLineHeight });
}

void DrawCounter(const Surface &out, int line, std::string_view label, int value, UiFlags color)
{
	DrawHudText(out, line, label, UiFlags::ColorWhitegold, false);
	DrawHudText(out, line, fmt::format("{}", value), color, true);
}

/** @brief Piles on this floor the loot queue still wants: the work, not every scrap lying about. */
int LootOnFloorCount(const Player &player)
{
	int count = 0;
	for (int i = 0; i < ActiveItemCount; i++) {
		const Item &item = Items[ActiveItems[i]];
		if (item.isEmpty() || dItem[item.position.x][item.position.y] == 0)
			continue;
		if (IsLevelTrigger(item.position))
			continue;
		if (!WantsLootItem(player, item))
			continue;
		count++;
	}
	return count;
}

const char *QuestStageText(const Quest &quest)
{
	switch (quest._qactive) {
	case QUEST_INIT:
		return "not started";
	case QUEST_ACTIVE:
		return "in progress";
	case QUEST_DONE:
		return "done";
	default:
		return "";
	}
}

/** @brief Quests that belong to this level: name plus the stage the engine has it at. */
const std::vector<std::string> &QuestLines()
{
	// The HUD draws every frame, and this used to format a fresh vector of strings
	// sixty times a second to say the same thing. The list only depends on the
	// level and each quest's own level/stage/part, so snapshot those ints and
	// rebuild only when one of them actually changed.
	static std::vector<std::string> cached;
	static std::array<int, MAXQUESTS> cachedActive {};
	static std::array<int, MAXQUESTS> cachedQuestLevel {};
	static std::array<int, MAXQUESTS> cachedVar1 {};
	static int cachedLevel = -1;
	bool unchanged = cachedLevel == currlevel;
	for (int i = 0; unchanged && i < MAXQUESTS; i++)
		unchanged = cachedActive[i] == static_cast<int>(Quests[i]._qactive) && cachedQuestLevel[i] == Quests[i]._qlevel && cachedVar1[i] == Quests[i]._qvar1;
	if (!unchanged) {
		cached.clear();
		for (int i = 0; i < MAXQUESTS; i++) {
			cachedActive[i] = static_cast<int>(Quests[i]._qactive);
			cachedQuestLevel[i] = Quests[i]._qlevel;
			cachedVar1[i] = Quests[i]._qvar1;
			const Quest &quest = Quests[i];
			if (quest._qactive == QUEST_NOTAVAIL)
				continue;
			// In town every open quest is news; below it, only this floor's own.
			if (currlevel != 0 && quest._qlevel != currlevel)
				continue;
			std::string line = fmt::format("{} - {}", _(QuestsData[i]._qlstr), QuestStageText(quest));
			if (quest._qactive == QUEST_ACTIVE && quest._qvar1 != 0)
				line += fmt::format(" (part {})", quest._qvar1);
			cached.push_back(std::move(line));
		}
		cachedLevel = currlevel;
	}
	return cached;
}

/** @brief Clock for a tick count: the engine runs its logic at twenty ticks a second. */
std::string TickClock(int value)
{
	const int seconds = value / 20;
	return fmt::format("{}:{:02d}", seconds / 60, seconds % 60);
}

/**
 * @brief What the run has done so far, kept across town trips and floors.
 *
 * The tick counter starts over on a new game, and that is how this tally notices the previous
 * hero is gone: everything below then starts from zero for the new one.
 */
struct RunTally {
	int lastTick = -1;
	int xpBase = -1;
	int deepest = 0;
	int townTrips = 0;
	int previousLevel = -1;
};

/** @brief Fold the current frame's facts into the run tally. Call once per frame, before drawing. */
RunTally &UpdateRunTally(const Player &player)
{
	static RunTally tally;
	if (tally.lastTick >= 0 && ticks < tally.lastTick) {
		tally = RunTally {}; // the tick counter started over: a new hero
		ResetSupervisorEconomy(BotSupervisorEssenceStart);
	}
	if (tally.xpBase < 0 || static_cast<int>(player._pExperience) < tally.xpBase)
		tally.xpBase = static_cast<int>(player._pExperience);
	tally.lastTick = ticks;
	if (currlevel > tally.deepest)
		tally.deepest = currlevel;
	if (currlevel == 0 && tally.previousLevel > 0)
		tally.townTrips++;
	tally.previousLevel = currlevel;
	return tally;
}

/** @brief The counters of the run: what it has earned, killed and survived so far. */
void DrawRunBlock(const Surface &out, int &line, const Player &player, const RunTally &tally)
{
	DrawHudText(out, line++, fmt::format("run  {}", TickClock(ticks)), UiFlags::ColorWhitegold, false);
	DrawHudText(out, line, "xp gained", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("+{}", static_cast<int>(player._pExperience) - tally.xpBase), UiFlags::ColorWhite, true);
	DrawHudText(out, line, "kills", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{}", kills), UiFlags::ColorRed, true);
	DrawHudText(out, line, "deaths", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{}", deaths), UiFlags::ColorWhite, true);
	DrawHudText(out, line, "floors down", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{} (L{})", descents, tally.deepest), UiFlags::ColorWhite, true);
	DrawHudText(out, line, "stuck", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{}", noRoutes), UiFlags::ColorWhite, true);
	DrawHudText(out, line, "essence", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{}", essence), UiFlags::ColorGold, true);
	DrawHudText(out, line, "streak", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{}", killStreak), UiFlags::ColorWhite, true);
}

/** @brief The Chronicle block: a divider plus the last few noteworthy moments, newest last. */
void DrawChronicleBlock(const Surface &out, int &line)
{
	const auto &chronicle = ChronicleLines();
	if (chronicle.empty())
		return;
	DrawHudText(out, line++, std::string(30, '-'), UiFlags::ColorWhitegold, true);
	const size_t first = chronicle.size() > 4 ? chronicle.size() - 4 : 0;
	for (size_t i = first; i < chronicle.size(); i++) {
		DrawHudText(out, line++, chronicle[i].first, chronicle[i].second, false);
	}
}

} // namespace

void DrawFloorHud(const Surface &out)
{
	if (!IsNormalMode() || MyPlayer == nullptr)
		return;
	const Player &player = *MyPlayer;
	// The tally mutates (town trips, xp base): update it once, up front, instead of
	// hiding the mutation inside a "for" accessor in the middle of the draw calls.
	const RunTally &tally = UpdateRunTally(player);

	// The order buttons live in the bottom right corner, clear of the block: always drawn, even with no quests.
	DrawOrderButton(out, false, "next level", manualOrder == ManualOrder::NextLevel);
	DrawOrderButton(out, true, "to town", manualOrder == ManualOrder::Town);
	// The bargains row: what the supervisor can buy with the essence the run block above counts.
	DrawBargainButton(out, 0, fmt::format("magnet {}", BotSupervisorMagnetCost), SupervisorMagnetActive());
	DrawBargainButton(out, 1, fmt::format("rage {}", BotSupervisorRageCost), SupervisorRageActive());
	DrawBargainButton(out, 2, fmt::format("wind {}", BotSupervisorSecondWindCost), secondWindArmed);

	int line = 0;
	DrawCounter(out, line++, "monsters", LiveLevelMonsterCount(), UiFlags::ColorRed);
	DrawCounter(out, line++, "loot", LootOnFloorCount(player), UiFlags::ColorWhite);
	DrawCounter(out, line++, "misc", RemainingObjectWork(), UiFlags::ColorYellow);
	DrawHudText(out, line++, std::string(30, '-'), UiFlags::ColorWhitegold, true);

	// Where the level is at: the three passes over the floor, and how long this one has taken.
	DrawHudText(out, line, "phase", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line, currlevel == 0 ? "town" : FloorPhaseName(floorPhase), UiFlags::ColorGold, true);
	line++;
	if (currlevel != 0) {
		DrawHudText(out, line, "floor time", UiFlags::ColorWhitegold, false);
		DrawHudText(out, line++, TickClock(levelTicks), UiFlags::ColorWhite, true);
		DrawHudText(out, line, "explored", UiFlags::ColorWhitegold, false);
		DrawHudText(out, line++, fmt::format("{} tiles", lastCoveredTiles), UiFlags::ColorWhite, true);
	} else {
		// In town the floor counters mean nothing, so the block says what the run is doing here.
		DrawHudText(out, line, "town trips", UiFlags::ColorWhitegold, false);
		DrawHudText(out, line++, fmt::format("{}", tally.townTrips), UiFlags::ColorWhite, true);
		DrawHudText(out, line, "gold / stash", UiFlags::ColorWhitegold, false);
		DrawHudText(out, line++, fmt::format("{} / {}", static_cast<int>(player._pGold), static_cast<int>(Stash.gold)), UiFlags::ColorWhite, true);
		DrawHudText(out, line, "pack free", UiFlags::ColorWhitegold, false);
		DrawHudText(out, line++, fmt::format("{} cells", FreeInventoryCells(player)), UiFlags::ColorWhite, true);
	}
	DrawHudText(out, line, "potions / tps", UiFlags::ColorWhitegold, false);
	DrawHudText(out, line++, fmt::format("{} / {}", CountBeltPotions(player), CountPortalScrolls(player)), UiFlags::ColorWhite, true);
	DrawHudText(out, line++, std::string(30, '-'), UiFlags::ColorWhitegold, true);
	DrawRunBlock(out, line, player, tally);
	if (fightTracked && !SupervisorFightName().empty()) {
		DrawHudText(out, line++, fmt::format("fight {} - bet {}", SupervisorFightName(), SupervisorBetPayout(fightStake)), UiFlags::ColorGold, true);
	}
	DrawHudText(out, line++, std::string(30, '-'), UiFlags::ColorWhitegold, true);

	const std::vector<std::string> &quests = QuestLines();
	if (quests.empty()) {
		DrawHudText(out, line, "no quests here", UiFlags::ColorWhitegold, true);
	} else {
		DrawHudText(out, line++, "quests", UiFlags::ColorWhitegold, false);
		int shown = 0;
		for (const std::string &quest : quests) {
			if (shown == HudQuestLines) {
				DrawHudText(out, line, fmt::format("+{} more", quests.size() - shown), UiFlags::ColorWhitegold, true);
				break;
			}
			DrawHudText(out, line++, quest, UiFlags::ColorWhite, true);
			shown++;
		}
	}
	DrawChronicleBlock(out, line);
}

bool HandleFloorHudClick(Point mouse)
{
	if (!IsNormalMode() || MyPlayer == nullptr || !IsEnabled())
		return false;

	for (int i = 0; i < 2; i++) {
		const bool right = i != 0;
		const Rectangle rect = HudButtonRect(gnScreenWidth, gnScreenHeight, right);
		if (mouse.x < rect.position.x || mouse.x >= rect.position.x + rect.size.width)
			continue;
		if (mouse.y < rect.position.y || mouse.y >= rect.position.y + rect.size.height)
			continue;

		const ManualOrder wanted = right ? ManualOrder::Town : ManualOrder::NextLevel;
		if (manualOrder == wanted) {
			manualOrder = ManualOrder::None;
			manualOrderLevel = -1;
			Trace("bot: order cleared from the floor hud");
		} else {
			manualOrder = wanted;
			manualOrderLevel = currlevel;
			Trace(wanted == ManualOrder::Town ? "bot: order from the floor hud: to town" : "bot: order from the floor hud: next level");
		}
		return true;
	}

	for (int i = 0; i < 3; i++) {
		const Rectangle rect = BargainButtonRect(gnScreenWidth, gnScreenHeight, i);
		if (mouse.x < rect.position.x || mouse.x >= rect.position.x + rect.size.width)
				continue;
		if (mouse.y < rect.position.y || mouse.y >= rect.position.y + rect.size.height)
			continue;
		TrySupervisorBargain(i);
			return true;
		}

		return false;
	}

} // namespace devilution::bot
