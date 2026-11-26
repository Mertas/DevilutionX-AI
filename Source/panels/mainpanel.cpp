#include "panels/mainpanel.hpp"

#include <cstdint>
#include <optional>
#include <string>

#include <expected.hpp>

#include "control.h"
#include "engine/clx_sprite.hpp"
#include "engine/load_clx.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/text_render.hpp"
#include "utils/display.h"
#include "utils/language.h"
#include "utils/sdl_compat.h"
#include "utils/sdl_geometry.h"
#include "utils/status_macros.hpp"
#include "utils/surface_to_clx.hpp"

namespace devilution {

OptionalOwnedClxSpriteList PanelButtonDown;
OptionalOwnedClxSpriteList TalkButton;

namespace {

OptionalOwnedClxSpriteList PanelButtonDownPlate;
OptionalOwnedClxSpriteList PanelButton;
OptionalOwnedClxSpriteList PanelButtonGrime;
OptionalOwnedClxSpriteList PanelButtonDownGrime;

void DrawButtonText(const Surface &out, std::string_view text, Rectangle placement, UiFlags style, int spacing = 1)
{
	DrawString(out, text, { placement.position + Displacement { 0, 1 }, placement.size },
	    { .flags = UiFlags::AlignCenter | UiFlags::KerningFitSpacing | UiFlags::ColorBlack, .spacing = spacing });
	DrawString(out, text, placement,
	    { .flags = UiFlags::AlignCenter | UiFlags::KerningFitSpacing | style, .spacing = spacing });
}

/**
 * @brief Draws one button in the main panel's own art on any surface.
 *
 * This is the single place that knows how a panel button looks: the plate, the wear painted over the
 * label and the label itself, in the same order and with the same colours the panel uses. The plate
 * is stretched to @p width column by column (the bevel columns are copied as they are, the flat
 * middle is repeated), so a caller can ask for a wider button without the label being squeezed.
 *
 * @param padding Air kept between the label and the plate's bevel, in pixels.
 */
void DrawPanelButtonFace(const Surface &out, Point position, int width, std::string_view text, int frame, bool down, int padding = 0)
{
	if (!PanelButton || (down ? !PanelButtonDownGrime : !PanelButtonGrime))
		return;
	// Pressed buttons do not repaint the raised plate: the panel's own down art is a different
	// plate altogether, with its own darker background and inverted bevels.
	const ClxSprite plate = down && PanelButtonDownPlate ? (*PanelButtonDownPlate)[0] : (*PanelButton)[0];
	const int height = plate.height();
	if (width <= 0 || position.x < 0 || position.y < 0 || position.x + width > out.w()
	    || position.y + height > out.h())
		return;

	const int cap = std::min(9, plate.width() / 3);
	const int middle = std::max(0, width - 2 * cap);
	const int sourceMiddle = std::max(1, plate.width() - 2 * cap);
	RenderClxSprite(out.subregion(position.x, position.y, cap, height), plate, { 0, 0 });
	for (int done = 0; done < middle; done += sourceMiddle) {
		const int chunk = std::min(sourceMiddle, middle - done);
		RenderClxSprite(out.subregion(position.x + cap + done, position.y, chunk, height), plate, { -cap, 0 });
	}
	RenderClxSprite(out.subregion(position.x + width - cap, position.y, cap, height), plate, { -plate.width() + cap, 0 });

	// Wider than the panel's own buttons, so the label keeps the panel's loose kerning: it only
	// tightens where the panel would tighten too, and never so much that glyphs ride into each other.
	int spacing = 2;
	int labelWidth = GetLineWidth(text, GameFont12, spacing);
	const int room = std::max(0, width - 2 * padding);
	if (labelWidth > room) {
		spacing = 1;
		labelWidth = GetLineWidth(text, GameFont12, spacing);
	}
	labelWidth = std::min(labelWidth, room);
	const int left = position.x + padding + (room - labelWidth) / 2;

	const int grimeTop = down ? 9 : 7;
	const int textDrop = down ? 2 : 0;
	const UiFlags style = down ? UiFlags::ColorButtonpushed : UiFlags::ColorButtonface;
	const ClxSprite grime = down ? (*PanelButtonDownGrime)[frame] : (*PanelButtonGrime)[frame];
	const int grimeHeight = std::min(static_cast<int>(grime.height()), height - grimeTop);
	if (labelWidth > 0 && grimeHeight > 0)
		RenderClxSprite(out.subregion(left, position.y + grimeTop, labelWidth, grimeHeight), grime, { 0, 0 });

	DrawButtonText(out, text, { { left, position.y + textDrop }, { labelWidth, 0 } }, style, spacing);
}

void DrawButtonOnPanel(Point position, std::string_view text, int frame)
{
	// The live panel always keeps the panel's own raised face: @p frame only picks the wear
	// variant here, it never means "pressed". The down plate and the pushed colour belong to the
	// prerendered PanelButtonDown surface, and painting them here made the three buttons whose
	// down sprite is built first (QUESTS, MAP, INV) look pressed on the panel itself.
	DrawPanelButtonFace(*BottomBuffer, position, (*PanelButton)[0].width(), text, frame, false);
}

void RenderMainButton(const Surface &out, int buttonId, std::string_view text, int frame)
{
	Point panelPosition { MainPanelButtonRect[buttonId].position + Displacement { 4, 17 } };
	DrawButtonOnPanel(panelPosition, text, frame);
	if (IsChatAvailable())
		DrawButtonOnPanel(panelPosition + Displacement { 0, GetMainPanel().size.height + 16 }, text, frame);

	Point position { 0, 19 * buttonId };
	int spacing = 2;
	int width = std::min<int>(GetLineWidth(text, GameFont12, spacing), (*PanelButton)[0].width());
	if (width > 38) {
		spacing = 1;
		width = std::min<int>(GetLineWidth(text, GameFont12, spacing), (*PanelButton)[0].width());
	}
	RenderClxSprite(out.subregion(position.x + ((*PanelButton)[0].width() - width) / 2, position.y + 9, width, out.h() - position.y - 9), (*PanelButtonDownGrime)[frame], { 0, 0 });
	DrawButtonText(out, text, { position + Displacement { 0, 2 }, { out.w(), 0 } }, UiFlags::ColorButtonpushed, spacing);
}

} // namespace

Size MainPanelButtonSize()
{
	if (!PanelButton)
		return { 0, 0 };
	return { std::max<int>(PanelButtonWidth, (*PanelButton)[0].width()), (*PanelButton)[0].height() };
}

void DrawPanelButton(const Surface &out, Point position, std::string_view text, bool pressed)
{
	// Same art, same wear, same colours as the panel's own buttons: the pressed state is the panel's
	// down frame, not a redraw of our own.
	DrawPanelButtonFace(out, position, MainPanelButtonSize().width, text, /*frame=*/0, pressed, PanelButtonPadding);
}

tl::expected<void, std::string> LoadMainPanel()
{
	std::optional<OwnedSurface> out;
	constexpr uint16_t NumButtonSprites = 6;
	OptionalOwnedClxSpriteList background;
	{
		ASSIGN_OR_RETURN(background, LoadClxWithStatus("data\\panel8bucp.clx"));
		out.emplace((*background)[0].width(), (*background)[0].height() * NumButtonSprites);
		int y = 0;
		for (ClxSprite sprite : ClxSpriteList(*background)) {
			RenderClxSprite(*out, sprite, { 0, y });
			y += sprite.height();
		}
	}

	PanelButton = LoadOptionalClx("data\\panel8buc.clx");
	PanelButtonGrime = LoadOptionalClx("data\\dirtybuc.clx");
	PanelButtonDownGrime = LoadOptionalClx("data\\dirtybucp.clx");

	RenderMainButton(*out, 0, _("char"), 0);
	RenderMainButton(*out, 1, _("quests"), 1);
	RenderMainButton(*out, 2, _("map"), 1);
	RenderMainButton(*out, 3, _("menu"), 0);
	RenderMainButton(*out, 4, _("inv"), 1);
	RenderMainButton(*out, 5, _("spells"), 0);
	PanelButtonDown = SurfaceToClx(*out, NumButtonSprites);
	PanelButtonDownPlate = std::move(background);
	out = std::nullopt;

	if (IsChatAvailable()) {
		OptionalOwnedClxSpriteList talkButton = LoadClx("data\\talkbutton.clx");
		const int talkButtonWidth = (*talkButton)[0].width();

		constexpr size_t NumOtherPlayers = 3;
		// Render the unpressed voice buttons to BottomBuffer.
		std::string_view text = _("voice");
		const int textWidth = GetLineWidth(text, GameFont12, 1);
		for (size_t i = 0; i < NumOtherPlayers; ++i) {
			Point position { 176, static_cast<int>(GetMainPanel().size.height + 101 + 18 * i) };
			RenderClxSprite(*BottomBuffer, (*talkButton)[0], position);
			int width = std::min<int>(textWidth, (*PanelButton)[0].width());
			RenderClxSprite(BottomBuffer->subregion(position.x + (talkButtonWidth - width) / 2, position.y + 6, width, 9), (*PanelButtonGrime)[1], { 0, 0 });
			DrawButtonText(*BottomBuffer, text, { position, { talkButtonWidth, 0 } }, UiFlags::ColorButtonface);
		}

		const int talkButtonHeight = (*talkButton)[0].height();
		constexpr uint16_t NumTalkButtonSprites = 3;
		OwnedSurface talkSurface(talkButtonWidth, talkButtonHeight * NumTalkButtonSprites);

		// Prerender translated versions of the other button states for voice buttons
		RenderClxSprite(talkSurface, (*talkButton)[0], { 0, 0 });                    // background for unpressed mute button
		RenderClxSprite(talkSurface, (*talkButton)[1], { 0, talkButtonHeight });     // background for pressed mute button
		RenderClxSprite(talkSurface, (*talkButton)[1], { 0, talkButtonHeight * 2 }); // background for pressed voice button

		talkButton = std::nullopt;

		int muteWidth = GetLineWidth(_("mute"), GameFont12, 2);
		RenderClxSprite(talkSurface.subregion((talkButtonWidth - muteWidth) / 2, 6, muteWidth, 9), (*PanelButtonGrime)[1], { 0, 0 });
		DrawButtonText(talkSurface, _("mute"), { { 0, 0 }, { talkButtonWidth, 0 } }, UiFlags::ColorButtonface);
		RenderClxSprite(talkSurface.subregion((talkButtonWidth - muteWidth) / 2, 23, muteWidth, 9), (*PanelButtonGrime)[1], { 0, 0 });
		DrawButtonText(talkSurface, _("mute"), { { 0, 17 }, { talkButtonWidth, 0 } }, UiFlags::ColorButtonpushed);
		int voiceWidth = GetLineWidth(_("voice"), GameFont12, 2);
		RenderClxSprite(talkSurface.subregion((talkButtonWidth - voiceWidth) / 2, 39, voiceWidth, 9), (*PanelButtonGrime)[1], { 0, 0 });
		DrawButtonText(talkSurface, _("voice"), { { 0, 33 }, { talkButtonWidth, 0 } }, UiFlags::ColorButtonpushed);
		TalkButton = SurfaceToClx(talkSurface, NumTalkButtonSprites);
	}

	// The button art stays loaded for the rest of the session: the bot's own hud draws its
	// buttons with the very same sprites, and it only exists while a game is running.
	return {};
}

void FreeMainPanel()
{
	TalkButton = std::nullopt;
	PanelButtonDown = std::nullopt;
}

} // namespace devilution
