/**
 * @file bot/hud.cpp
 *
 * The floor at a glance, drawn over the game in the top-right corner: three counters and the
 * quest list of the current level.
 *
 * The counters answer "is there anything left here?" without opening the trace: monsters still
 * breathing, piles the loot queue wants to pick up, and every container, sarcophagus, bookcase
 * and standing barrel that is still untouched. The quest block names what this level is about
 * and how far it has got.
 */
#include "bot/hud.h"

#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

#include "bot.h"
#include "bot/combat.h"
#include "bot/loot.h"
#include "bot/move.h"
#include "bot/objects.h"
#include "diablo.h"
#include "engine/render/text_render.hpp"
#include "items.h"
#include "objects.h"
#include "player.h"
#include "quests.h"
#include "utils/language.h"

namespace devilution::bot {

namespace {

constexpr int HudTop = 12;
constexpr int HudLineHeight = 15;
constexpr int HudWidth = 190;
constexpr int HudRightMargin = 12;
constexpr int HudQuestLines = 4;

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
std::vector<std::string> QuestLines()
{
	std::vector<std::string> lines;
	for (int i = 0; i < MAXQUESTS; i++) {
		const Quest &quest = Quests[i];
		if (quest._qactive == QUEST_NOTAVAIL)
			continue;
		// In town every open quest is news; below it, only this floor's own.
		if (currlevel != 0 && quest._qlevel != currlevel)
			continue;
		std::string line = fmt::format("{} - {}", _(QuestsData[i]._qlstr), QuestStageText(quest));
		if (quest._qactive == QUEST_ACTIVE && quest._qvar1 != 0)
			line += fmt::format(" (part {})", quest._qvar1);
		lines.push_back(std::move(line));
	}
	return lines;
}

} // namespace

void DrawFloorHud(const Surface &out)
{
	if (!IsNormalMode() || MyPlayer == nullptr)
		return;
	const Player &player = *MyPlayer;

	int line = 0;
	DrawCounter(out, line++, "monsters", LiveLevelMonsterCount(), UiFlags::ColorRed);
	DrawCounter(out, line++, "loot", LootOnFloorCount(player), UiFlags::ColorWhite);
	DrawCounter(out, line++, "misc", RemainingObjectWork(), UiFlags::ColorYellow);
	DrawHudText(out, line++, std::string(30, '-'), UiFlags::ColorWhitegold, true);

	const std::vector<std::string> quests = QuestLines();
	if (quests.empty()) {
		DrawHudText(out, line, "no quests here", UiFlags::ColorWhitegold, true);
		return;
	}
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

} // namespace devilution::bot
