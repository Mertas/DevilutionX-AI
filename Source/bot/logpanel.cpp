/**
 * @file bot/logpanel.cpp
 *
 * Implementation of the on-screen log panel.
 */
#include "bot/logpanel.h"

#include <algorithm>
#include <string>

#include <SDL.h>

#include "bot/log.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "control.h"
#include "diablo.h"
#include "engine/render/text_render.hpp"
#include "engine/trn.hpp"
#include "player.h"

namespace devilution::bot {

namespace {
bool panelOpen = false;
int copiedUntilTick = 0;
int copyFlashTick = 0;

int PanelWidth()
{
	return std::min(320, gnScreenWidth / 2);
}
} // namespace

bool IsLogPanelOpen()
{
	return panelOpen;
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

bool HandleLogPanelClick(Point mouse)
{
	if (!panelOpen)
		return false;
	const int width = PanelWidth();
	const int height = gnScreenHeight;
	const bool onButton = mouse.x >= 8 && mouse.x <= width - 8 && mouse.y >= height - 26 && mouse.y <= height - 6;
	// Without a running bot the same button starts one on this game; with a bot it copies the log.
	if (onButton && !IsEnabled()) {
		StartRuntimeBot();
		panelOpen = false;
		return true;
	}
	if (onButton) {
		const std::string text = AllEventsText();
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
	const auto entries = RecentEvents(300);
	const int lineHeight = 12;
	const int listTop = 26;
	const int listBottom = height - 30;
	const int visible = std::max(0, (listBottom - listTop) / lineHeight);
	const int first = std::max(0, static_cast<int>(entries.size()) - visible);
	DrawString(out, "bot log", { { 8, 6 }, { width - 16, 14 } }, { .flags = UiFlags::ColorWhitegold | UiFlags::FontSize12, .lineHeight = lineHeight });
	int y = listTop;
	for (int i = first; i < static_cast<int>(entries.size()) && y + lineHeight <= listBottom; i++) {
		std::string line = entries[i];
		// The field is narrow: cut long lines rather than let the renderer squeeze them.
		if (line.size() > 48)
			line = line.substr(0, 45) + "...";
		DrawString(out, line, { { 8, y }, { width - 16, lineHeight } }, { .flags = UiFlags::ColorWhite | UiFlags::FontSize12, .lineHeight = lineHeight });
		y += lineHeight;
	}
	const bool copied = ticks < copyFlashTick;
	const char *button = !IsEnabled() ? "Start bot" : (copied ? "copied 300 lines" : "Copy last 300");
	DrawString(out, button, { { 8, height - 24 }, { width - 16, 14 } },
	    { .flags = (copied ? UiFlags::ColorWhite : UiFlags::ColorWhitegold) | UiFlags::FontSize12, .lineHeight = lineHeight });
}

} // namespace devilution::bot
