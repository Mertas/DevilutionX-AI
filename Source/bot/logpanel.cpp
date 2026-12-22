/**
 * @file bot/logpanel.cpp
 *
 * Implementation of the on-screen log panel.
 */
#include "bot/logpanel.h"

#include <algorithm>
#include <string>
#include <vector>

#include <SDL.h>

#include "bot/diag.h"
#include "bot/log.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "control.h"
#include "diablo.h"
#include "engine/render/text_render.hpp"
#include "engine/trn.hpp"
#include "panels/mainpanel.hpp"
#include "player.h"

namespace devilution::bot {

namespace {
bool panelOpen = false;
int copyFlashTick = 0;

/** @brief Width of the column: the whole left side, up to the bottom panel's left edge. */
int PanelWidth()
{
	const int panelLeft = GetMainPanel().position.x;
	const int width = panelLeft > gnScreenWidth / 4 ? panelLeft : gnScreenWidth / 2;
	return std::min<int>(width, gnScreenWidth);
}

/** @brief Break one log line at word boundaries so the column shows all of it. */
void WrapLogLine(std::string_view text, int maxWidth, std::vector<std::string> &out)
{
	std::string current;
	size_t pos = 0;
	while (pos < text.size()) {
		while (pos < text.size() && text[pos] == ' ')
			pos++;
		if (pos >= text.size())
			break;
		const size_t space = text.find(' ', pos);
		const std::string_view word = text.substr(pos, (space == std::string_view::npos ? text.size() : space) - pos);
		const std::string candidate = current.empty() ? std::string(word) : current + " " + std::string(word);
		if (!current.empty() && GetLineWidth(candidate, GameFont12, 2) > maxWidth) {
			out.push_back(current);
			current = std::string(word);
		} else {
			current = candidate;
		}
		pos = (space == std::string_view::npos) ? text.size() : space + 1;
	}
	if (!current.empty())
		out.push_back(current);
}
} // namespace

bool IsLogPanelOpen()
{
	return panelOpen;
}

void StopRuntimeBot()
{
	if (!IsEnabled())
		return;
	runtimeBotStopped = true;
	if (MyPlayer != nullptr) {
		MyPlayer->Stop();
		std::fill_n(MyPlayer->walkpath, MaxPathLength, WALK_NONE);
		MyPlayer->destAction = ACTION_NONE;
	}
	// Say it on screen too: a bot switched off from the panel and a stuck bot look exactly alike,
	// and the status field kept showing the last order ("CHASING ...") either way.
	SetStatusText("bot: stopped (press Start bot)");
	Trace("bot: stopped from the in-game panel");
}

void ToggleLogPanel()
{
	panelOpen = !panelOpen;
}

void CloseLogPanel()
{
	panelOpen = false;
}

bool IsInfoFieldClick(Point mouse)
{
	const Rectangle box = InfoBoxRect;
	const Point panel = GetMainPanel().position;
	const int left = panel.x + box.position.x;
	const int top = panel.y + box.position.y;
	return mouse.x >= left && mouse.x < left + box.size.width && mouse.y >= top && mouse.y < top + box.size.height;
}

/**
 * @brief One button of the log panel's bottom row, in screen coordinates.
 *
 * The art has a fixed size, so each button is centred inside its half of the row instead of
 * being stretched: stretching would smear the bevel.
 */
Rectangle LogButtonRect(int width, int height, bool right)
{
	const Size size = MainPanelButtonSize();
	const int slot = (width - 24) / 2;
	const int from = 8 + (right ? slot + 8 : 0);
	const int x = from + std::max(0, (slot - size.width) / 2);
	return Rectangle { { x, height - 8 - size.height }, size };
}

bool HandleLogPanelClick(Point mouse)
{
	if (!panelOpen)
		return false;
	const int width = PanelWidth();
	const int height = gnScreenHeight;
	// Both ends of the bottom row are real buttons in the main panel's own art, like the ones
	// under the belt: a fixed block with the label inside, not a line of text that happens to click.
	const Rectangle startRect = LogButtonRect(width, height, false);
	const Rectangle stopRect = LogButtonRect(width, height, true);
	const auto hits = [](Point mouse, const Rectangle &rect) {
		return mouse.x >= rect.position.x && mouse.x < rect.position.x + rect.size.width
		    && mouse.y >= rect.position.y && mouse.y < rect.position.y + rect.size.height;
	};
	// Without a running bot the left button starts one on this game; with a bot it copies the log
	// and the right button stands the bot down.
	if (hits(mouse, startRect) && !IsEnabled()) {
		StartRuntimeBot();
		panelOpen = false;
		return true;
	}
	if (hits(mouse, stopRect) && IsEnabled()) {
		StopRuntimeBot();
		return true;
	}
	if (hits(mouse, startRect)) {
		// The log alone often cannot explain a behaviour (a quest that stalls, a mouse that stops
		// highlighting), so the copy carries a full state snapshot after it: level identity, quest
		// variables, flags, stairs, object counts, the bot's own state and the cursor.
		const std::string text = AllEventsText() + DiagnosticsReport();
		if (!text.empty())
			SDL_SetClipboardText(text.c_str());
		copyFlashTick = ticks + 90;
		return true;
	}
	if (mouse.x > width)
		panelOpen = false;
	return true;
}

void DrawLogPanel(const Surface &out)
{
	if (!panelOpen)
		return;
	const int width = PanelWidth();
	const int height = std::min<int>(gnScreenHeight, out.h());
	// Translucent: darken what is already on screen instead of covering it with a solid box.
	uint8_t *dst = out.begin();
	uint8_t *tbl = GetStoneTRN();
	for (int row = 0; row < height; row++, dst += out.pitch()) {
		for (int column = 0; column < width; column++)
			dst[column] = tbl[dst[column]];
	}
	const int lineHeight = 12;
	const int textWidth = width - 16;
	// Wrap the whole buffer once, then show the tail of it: an entry that does not fit on one
	// line continues on the next one instead of being cut at the edge of the column. The
	// wrapped lines are cached on (LogVersion, width): re-wrapping up to 300 lines and
	// measuring every word against the font on every frame was the panel's real cost,
	// and it only ever changed when a line was actually recorded.
	struct WrappedCache {
		size_t version = static_cast<size_t>(-1);
		int textWidth = -1;
		std::vector<std::string> lines;
	};
	static WrappedCache wrappedCache;
	if (wrappedCache.version != LogVersion() || wrappedCache.textWidth != textWidth) {
		wrappedCache.lines.clear();
		for (const std::string &entry : RecentEvents(300))
			WrapLogLine(entry, textWidth, wrappedCache.lines);
		wrappedCache.version = LogVersion();
		wrappedCache.textWidth = textWidth;
	}
	const std::vector<std::string> &lines = wrappedCache.lines;
	const int listTop = 26;
	const int listBottom = height - 30;
	const int visible = std::max(0, (listBottom - listTop) / lineHeight);
	const int first = std::max(0, static_cast<int>(lines.size()) - visible);
	DrawString(out, "bot log", { { 8, 6 }, { textWidth, 14 } }, { .flags = UiFlags::ColorWhitegold | UiFlags::FontSize12, .lineHeight = lineHeight });
	int y = listTop;
	for (int i = first; i < static_cast<int>(lines.size()) && y + lineHeight <= listBottom; i++) {
		DrawString(out, lines[static_cast<size_t>(i)], { { 8, y }, { textWidth, lineHeight } }, { .flags = UiFlags::ColorWhite | UiFlags::FontSize12, .lineHeight = lineHeight });
		y += lineHeight;
	}
	const bool copied = ticks < copyFlashTick;
	const bool running = IsEnabled();
	// Same fixed-size game buttons as the click targets above: the left one starts or copies,
	// the right one stands the bot down, and it is only there while there is a bot to stop.
	const Rectangle startRect = LogButtonRect(width, height, false);
	DrawPanelButton(out, startRect.position, !running ? "start bot" : (copied ? "copied" : "copy 300"), copied);
	if (running) {
		const Rectangle stopRect = LogButtonRect(width, height, true);
		DrawPanelButton(out, stopRect.position, "stop bot", false);
	}
}

} // namespace devilution::bot
