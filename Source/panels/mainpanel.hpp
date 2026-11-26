#pragma once

#include <string>
#include <string_view>

#include <expected.hpp>

#include "engine/clx_sprite.hpp"
#include "engine/surface.hpp"

namespace devilution {

extern OptionalOwnedClxSpriteList PanelButtonDown;
extern OptionalOwnedClxSpriteList TalkButton;

/** @brief Size of one main-panel button ("char", "quests", ...): the art is a fixed-size block. */
Size MainPanelButtonSize();

/**
 * @brief Horizontal air kept between a button's label and its frame, in pixels.
 *
 * The engine centres a label in the whole plate, so a long one runs into the bevel and the
 * outline stops reading as a border. Every bot button uses the same value so they share one look.
 */
constexpr int PanelButtonPadding = 4;

/**
 * @brief Width shared by every in-game panel button drawn by our own code, in pixels.
 *
 * The plate art only exists at its native width, and the darkest part of a label at the engine's
 * natural kerning needs more room than that: squeezing the label instead makes neighbouring glyphs
 * ride into each other. The plate is therefore stretched to this width for every button, so the
 * width never depends on the text, and the label always keeps its air.
 */
constexpr int PanelButtonWidth = 92;

/**
 * @brief Draws a button in the main panel's own art, label centred, pressed picking the down frame.
 *
 * Bot buttons borrow this so they read as part of the game's panel instead of as overlay text.
 */
void DrawPanelButton(const Surface &out, Point position, std::string_view text, bool pressed);

tl::expected<void, std::string> LoadMainPanel();
void FreeMainPanel();

} // namespace devilution
