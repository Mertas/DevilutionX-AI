#include "qol/stash.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <utility>

#include <fmt/format.h>

#include "DiabloUI/text_input.hpp"
#include "control.h"
#include "controls/plrctrls.h"
#include "cursor.h"
#include "engine/clx_sprite.hpp"
#include "engine/load_clx.hpp"
#include "engine/points_in_rectangle_range.hpp"
#include "engine/rectangle.hpp"
#include "engine/render/clx_render.hpp"
#include "engine/render/text_render.hpp"
#include "engine/size.hpp"
#include "headless_mode.hpp"
#include "hwcursor.hpp"
#include "inv.h"
#include "itemdat.h"
#include "minitext.h"
#include "pfile.h"
#include "player.h"
#include "stores.h"
#include "utils/format_int.hpp"
#include "utils/language.h"
#include "utils/log.hpp"
#include "utils/str_cat.hpp"
#include "utils/utf8.hpp"

/** @brief Dev-only trace line, appended to DEVX_STASH_TRACE when the variable is set. */
void DevxStashTrace(const char *message)
{
	const char *path = std::getenv("DEVX_STASH_TRACE");
	if (path == nullptr)
		return;
	if (FILE *traceFile = std::fopen(path, "a")) {
		std::fprintf(traceFile, "stashclick: %s\n", message);
		std::fclose(traceFile);
	}
}

namespace devilution {

bool IsStashOpen;
StashStruct Stash;
bool IsWithdrawGoldOpen;

namespace {

constexpr unsigned CountStashPages = 100;
constexpr unsigned LastStashPage = CountStashPages - 1;

char GoldWithdrawText[21];
TextInputCursorState GoldWithdrawCursor;
std::optional<NumberInputState> GoldWithdrawInputState;

constexpr Size ButtonSize { 27, 16 };
/** Contains mappings for the buttons in the stash (2 navigation buttons, withdraw gold buttons, 2 navigation buttons) */
constexpr Rectangle StashButtonRect[] = {
	// clang-format off
	{ {  19, 19 }, ButtonSize }, // 10 left
	{ {  56, 19 }, ButtonSize }, // 1 left
	{ {  93, 19 }, ButtonSize }, // withdraw gold
	{ { 242, 19 }, ButtonSize }, // 1 right
	{ { 279, 19 }, ButtonSize }  // 10 right
	// clang-format on
};

constexpr Size StashGridSize { 10, 10 };
constexpr PointsInRectangle<int> StashGridRange { { { 0, 0 }, StashGridSize } };

OptionalOwnedClxSpriteList StashPanelArt;
OptionalOwnedClxSpriteList StashNavButtonArt;

/**
 * @param page The stash page index.
 * @param position Position to add the item to.
 * @param stashListIndex The item's StashList index
 * @param itemSize Size of item
 */
void AddItemToStashGrid(unsigned page, Point position, uint16_t stashListIndex, Size itemSize)
{
	for (Point point : PointsInRectangle(Rectangle { position, itemSize })) {
		Stash.stashGrids[page][point.x][point.y] = stashListIndex + 1;
	}
}

std::optional<Point> FindTargetSlotUnderItemCursor(Point cursorPosition, Size itemSize)
{
	for (auto point : StashGridRange) {
		Rectangle cell {
			GetStashSlotCoord(point),
			InventorySlotSizeInPixels + 1
		};

		if (cell.contains(cursorPosition)) {
			// When trying to paste into the stash we need to determine the top left cell of the nearest area that could fit the item, not the slot under the center/hot pixel.
			if (itemSize.height <= 1 && itemSize.width <= 1) {
				// top left cell of a 1x1 item is the same cell as the hot pixel, no work to do
				return point;
			}
			// Otherwise work out how far the central cell is from the top-left cell
			Displacement hotPixelCellOffset = { (itemSize.width - 1) / 2, (itemSize.height - 1) / 2 };
			// For even dimension items we need to work out if the cursor is in the left/right (or top/bottom) half of the central cell and adjust the offset so the item lands in the area most covered by the cursor.
			if (itemSize.width % 2 == 0 && cell.contains(cursorPosition + Displacement { INV_SLOT_HALF_SIZE_PX, 0 })) {
				// hot pixel was in the left half of the cell, so we want to increase the offset to preference the column to the left
				hotPixelCellOffset.deltaX++;
			}
			if (itemSize.height % 2 == 0 && cell.contains(cursorPosition + Displacement { 0, INV_SLOT_HALF_SIZE_PX })) {
				// hot pixel was in the top half of the cell, so we want to increase the offset to preference the row above
				hotPixelCellOffset.deltaY++;
			}
			// Then work out the top left cell of the nearest area that could fit this item (as pasting on the edge of the stash would otherwise put it out of bounds)
			point.y = std::clamp(point.y - hotPixelCellOffset.deltaY, 0, StashGridSize.height - itemSize.height);
			point.x = std::clamp(point.x - hotPixelCellOffset.deltaX, 0, StashGridSize.width - itemSize.width);
			return point;
		}
	}

	return {};
}

bool IsItemAllowedInStash(const Item &item)
{
	return item._iMiscId != IMISC_ARENAPOT;
}

void CheckStashPaste(Point cursorPosition)
{
	Player &player = *MyPlayer;

	if (!IsItemAllowedInStash(player.HoldItem))
		return;

	if (player.HoldItem._itype == ItemType::Gold) {
		if (Stash.gold > std::numeric_limits<int>::max() - player.HoldItem._ivalue)
			return;
		Stash.gold += player.HoldItem._ivalue;
		player.HoldItem.clear();
		PlaySFX(SfxID::ItemGold);
		Stash.dirty = true;
		NewCursor(CURSOR_HAND);
		return;
	}

	const Size itemSize = GetInventorySize(player.HoldItem);

	std::optional<Point> targetSlot = FindTargetSlotUnderItemCursor(cursorPosition, itemSize);
	if (!targetSlot)
		return;

	Point firstSlot = *targetSlot;

	DevxStashTrace(StrCat("paste target ", firstSlot.x, ",", firstSlot.y, " hold uid ", static_cast<int>(player.HoldItem._iUid), " name ", player.HoldItem._iIName, " size ", itemSize.width, "x", itemSize.height, " size ", static_cast<int>(Stash.stashList.size()), " page ", Stash.GetPage()).c_str());

	// Check that no more than 1 item is replaced by the move
	StashStruct::StashCell stashIndex = StashStruct::EmptyCell;
	for (Point point : PointsInRectangle(Rectangle { firstSlot, itemSize })) {
		StashStruct::StashCell iv = Stash.GetItemIdAtPosition(point);
		if (iv == StashStruct::EmptyCell || stashIndex == iv)
			continue;
		if (stashIndex == StashStruct::EmptyCell) {
			stashIndex = iv; // Found first item
			continue;
		}
		DevxStashTrace(StrCat("paste blocked second item at ", point.x, ",", point.y, " iv ", static_cast<int>(iv)).c_str());
		return; // Found a second item
	}

	PlaySFX(ItemInvSnds[ItemCAnimTbl[player.HoldItem._iCurs]]);

	// Need to set the item anchor position to the bottom left so drawing code functions correctly.
	player.HoldItem.position = firstSlot + Displacement { 0, itemSize.height - 1 };

	if (stashIndex == StashStruct::EmptyCell) {
		Stash.stashList.emplace_back(player.HoldItem.pop());
		// stashList will have at most 10 000 items, up to 65 535 are supported with uint16_t indexes
		stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
	} else {
		// swap the held item and whatever was in the stash at this position
		std::swap(Stash.stashList[stashIndex], player.HoldItem);
		// then clear the space occupied by the old item
		for (auto &row : Stash.GetCurrentGrid()) {
			for (auto &itemId : row) {
				if (itemId - 1 == stashIndex)
					itemId = 0;
			}
		}
	}

	// Finally mark the area now occupied by the pasted item in the current page/grid.
	AddItemToStashGrid(Stash.GetPage(), firstSlot, stashIndex, itemSize);

	Stash.dirty = true;

	DevxStashTrace(StrCat("paste done index ", static_cast<int>(stashIndex), " size ", static_cast<int>(Stash.stashList.size()), " hold now uid ", static_cast<int>(player.HoldItem._iUid), " name ", player.HoldItem._iIName).c_str());

	NewCursor(player.HoldItem);
}

void CheckStashCut(Point cursorPosition, bool automaticMove)
{
	Player &player = *MyPlayer;

	CloseGoldWithdraw();

	Point slot = InvalidStashPoint;

	for (auto point : StashGridRange) {
		Rectangle cell {
			GetStashSlotCoord(point),
			InventorySlotSizeInPixels + 1
		};

		// check which inventory rectangle the mouse is in, if any
		if (cell.contains(cursorPosition)) {
			slot = point;
			break;
		}
	}

	if (slot == InvalidStashPoint) {
		return;
	}

	Item &holdItem = player.HoldItem;
	holdItem.clear();

	bool automaticallyMoved = false;
	bool automaticallyEquipped = false;

	StashStruct::StashCell iv = Stash.GetItemIdAtPosition(slot);
	DevxStashTrace(StrCat("cut slot ", slot.x, ",", slot.y, " iv ", static_cast<int>(iv), " page ", Stash.GetPage(), " size ", static_cast<int>(Stash.stashList.size())).c_str());
	if (iv != StashStruct::EmptyCell) {
		holdItem = Stash.stashList[iv];
		DevxStashTrace(StrCat("cut took uid ", static_cast<int>(holdItem._iUid), " name ", holdItem._iIName, " curs ", static_cast<int>(holdItem._iCurs), " type ", static_cast<int>(holdItem._itype), " at ", holdItem.position.x, ",", holdItem.position.y).c_str());
		if (automaticMove) {
			if (CanBePlacedOnBelt(player, holdItem)) {
				automaticallyMoved = AutoPlaceItemInBelt(player, holdItem, true, true);
			} else {
				automaticallyMoved = AutoEquip(player, holdItem, true, true);
			}
		}

		if (!automaticMove || automaticallyMoved) {
			Stash.RemoveStashItem(iv);
		}
	}

	if (!holdItem.isEmpty()) {
		CalcPlrInv(player, true);
		holdItem._iStatFlag = player.CanUseItem(holdItem);
		if (automaticallyEquipped) {
			PlaySFX(ItemInvSnds[ItemCAnimTbl[holdItem._iCurs]]);
		} else if (!automaticMove || automaticallyMoved) {
			PlaySFX(SfxID::GrabItem);
		}

		if (automaticMove) {
			if (!automaticallyMoved) {
				if (CanBePlacedOnBelt(player, holdItem)) {
					player.SaySpecific(HeroSpeech::IHaveNoRoom);
				} else {
					player.SaySpecific(HeroSpeech::ICantDoThat);
				}
			}

			holdItem.clear();
		} else {
			NewCursor(holdItem);
		}
	}

	DevxStashTrace(StrCat("cut end hold ", holdItem.isEmpty() ? 0 : 1, " size ", static_cast<int>(Stash.stashList.size()), " pcurs ", static_cast<int>(pcurs), " curs ", static_cast<int>(holdItem._iCurs)).c_str());
}

void WithdrawGold(Player &player, int amount)
{
	AddGoldToInventory(player, amount);
	Stash.gold -= amount;
	Stash.dirty = true;
}

} // namespace

Point GetStashSlotCoord(Point slot)
{
	constexpr int StashNextCell = INV_SLOT_SIZE_PX + 1; // spacing between each cell

	return GetPanelPosition(UiPanels::Stash, slot * StashNextCell + Displacement { 17, 48 });
}

void FreeStashGFX()
{
	StashNavButtonArt = std::nullopt;
	StashPanelArt = std::nullopt;
}

void InitStash()
{
	if (!HeadlessMode) {
		StashPanelArt = LoadClx("data\\stash.clx");
		StashNavButtonArt = LoadClx("data\\stashnavbtns.clx");
	}
}

void TransferItemToInventory(Player &player, uint16_t itemId)
{
	if (itemId == StashStruct::EmptyCell) {
		return;
	}

	Item &item = Stash.stashList[itemId];
	if (item.isEmpty()) {
		return;
	}

	if (!AutoPlaceItemInInventory(player, item)) {
		player.SaySpecific(HeroSpeech::IHaveNoRoom);
		return;
	}

	PlaySFX(ItemInvSnds[ItemCAnimTbl[item._iCurs]]);

	Stash.RemoveStashItem(itemId);
}

int StashButtonPressed = -1;

void CheckStashButtonRelease(Point mousePosition)
{
	if (StashButtonPressed == -1)
		return;

	Rectangle stashButton = StashButtonRect[StashButtonPressed];
	stashButton.position = GetPanelPosition(UiPanels::Stash, stashButton.position);
	if (stashButton.contains(mousePosition)) {
		switch (StashButtonPressed) {
		case 0:
			Stash.PreviousPage(10);
			break;
		case 1:
			Stash.PreviousPage();
			break;
		case 2:
			StartGoldWithdraw();
			break;
		case 3:
			Stash.NextPage();
			break;
		case 4:
			Stash.NextPage(10);
			break;
		}
	}

	StashButtonPressed = -1;
}

void CheckStashButtonPress(Point mousePosition)
{
	Rectangle stashButton;

	for (int i = 0; i < 5; i++) {
		stashButton = StashButtonRect[i];
		stashButton.position = GetPanelPosition(UiPanels::Stash, stashButton.position);
		if (stashButton.contains(mousePosition)) {
			StashButtonPressed = i;
			return;
		}
	}

	StashButtonPressed = -1;
}

void DrawStash(const Surface &out)
{
	RenderClxSprite(out, (*StashPanelArt)[0], GetPanelPosition(UiPanels::Stash));

	if (StashButtonPressed != -1) {
		Point stashButton = GetPanelPosition(UiPanels::Stash, StashButtonRect[StashButtonPressed].position);
		RenderClxSprite(out, (*StashNavButtonArt)[StashButtonPressed], stashButton);
	}

	constexpr Displacement offset { 0, INV_SLOT_SIZE_PX - 1 };

	for (auto slot : StashGridRange) {
		StashStruct::StashCell itemId = Stash.GetItemIdAtPosition(slot);
		if (itemId == StashStruct::EmptyCell) {
			continue; // No item in the given slot
		}
		Item &item = Stash.stashList[itemId];
		InvDrawSlotBack(out, GetStashSlotCoord(slot) + offset, InventorySlotSizeInPixels, item._iMagical);
	}

	for (auto slot : StashGridRange) {
		StashStruct::StashCell itemId = Stash.GetItemIdAtPosition(slot);
		if (itemId == StashStruct::EmptyCell) {
			continue; // No item in the given slot
		}

		Item &item = Stash.stashList[itemId];
		if (item.position != slot) {
			continue; // Not the first slot of the item
		}

		int frame = item._iCurs + CURSOR_FIRSTITEM;

		const Point position = GetStashSlotCoord(item.position) + offset;
		const ClxSprite sprite = GetInvItemSprite(frame);

		if (pcursstashitem == itemId) {
			uint8_t color = GetOutlineColor(item, true);
			ClxDrawOutline(out, color, position, sprite);
		}

		DrawItem(item, out, position, sprite);
	}

	Point position = GetPanelPosition(UiPanels::Stash);
	UiFlags style = UiFlags::VerticalCenter | UiFlags::ColorWhite;

	DrawString(out, StrCat(Stash.GetPage() + 1), { position + Displacement { 132, 0 }, { 57, 11 } },
	    { .flags = UiFlags::AlignCenter | style });
	DrawString(out, FormatInteger(Stash.gold), { position + Displacement { 122, 19 }, { 107, 13 } },
	    { .flags = UiFlags::AlignRight | style });
}

void CheckStashItem(Point mousePosition, bool isShiftHeld, bool isCtrlHeld)
{
	DevxStashTrace(StrCat("item click at ", mousePosition.x, ",", mousePosition.y, " hold ", MyPlayer->HoldItem.isEmpty() ? 0 : 1, " shift ", isShiftHeld ? 1 : 0, " ctrl ", isCtrlHeld ? 1 : 0, " pcursstashitem ", static_cast<int>(pcursstashitem), " size ", static_cast<int>(Stash.stashList.size()), " page ", Stash.GetPage()).c_str());

	if (!MyPlayer->HoldItem.isEmpty()) {
		CheckStashPaste(mousePosition);
	} else if (isCtrlHeld) {
		TransferItemToInventory(*MyPlayer, pcursstashitem);
	} else {
		CheckStashCut(mousePosition, isShiftHeld);
	}
}

uint16_t CheckStashHLight(Point mousePosition)
{
	Point slot = InvalidStashPoint;
	for (auto point : StashGridRange) {
		Rectangle cell {
			GetStashSlotCoord(point),
			InventorySlotSizeInPixels + 1
		};

		if (cell.contains(mousePosition)) {
			slot = point;
			break;
		}
	}

	if (slot == InvalidStashPoint)
		return -1;

	InfoColor = UiFlags::ColorWhite;

	StashStruct::StashCell itemId = Stash.GetItemIdAtPosition(slot);
	if (itemId == StashStruct::EmptyCell) {
		return -1;
	}

	Item &item = Stash.stashList[itemId];
	if (item.isEmpty()) {
		return -1;
	}

	InfoColor = item.getTextColor();
	InfoString = item.getName();
	if (item._iIdentified) {
		PrintItemDetails(item);
	} else {
		PrintItemDur(item);
	}

	return itemId;
}

bool UseStashItem(uint16_t c)
{
	if (MyPlayer->_pInvincible && MyPlayer->_pHitPoints == 0)
		return true;
	if (pcurs != CURSOR_HAND)
		return true;
	if (ActiveStore != TalkID::None)
		return true;

	Item *item = &Stash.stashList[c];

	constexpr int SpeechDelay = 10;
	if (item->IDidx == IDI_MUSHROOM) {
		MyPlayer->Say(HeroSpeech::NowThatsOneBigMushroom, SpeechDelay);
		return true;
	}
	if (item->IDidx == IDI_FUNGALTM) {
		PlaySFX(SfxID::ItemBook);
		MyPlayer->Say(HeroSpeech::ThatDidntDoAnything, SpeechDelay);
		return true;
	}

	if (!item->isUsable())
		return false;

	if (!MyPlayer->CanUseItem(*item)) {
		MyPlayer->Say(HeroSpeech::ICantUseThisYet);
		return true;
	}

	CloseGoldWithdraw();

	if (item->isScroll()) {
		return true;
	}

	if (item->_iMiscId > IMISC_RUNEFIRST && item->_iMiscId < IMISC_RUNELAST && leveltype == DTYPE_TOWN) {
		return true;
	}

	if (item->_iMiscId == IMISC_BOOK)
		PlaySFX(SfxID::ReadBook);
	else
		PlaySFX(ItemInvSnds[ItemCAnimTbl[item->_iCurs]]);

	UseItem(*MyPlayer, item->_iMiscId, item->_iSpell, -1);

	if (Stash.stashList[c]._iMiscId == IMISC_MAPOFDOOM)
		return true;
	if (Stash.stashList[c]._iMiscId == IMISC_NOTE) {
		InitQTextMsg(TEXT_BOOK9);
		CloseInventory();
		return true;
	}
	Stash.RemoveStashItem(c);

	return true;
}

void StashStruct::RemoveStashItem(StashStruct::StashCell iv)
{
	// Iterate through stashGrid and remove every reference to item
	int clearedCells = 0;
	for (auto &row : Stash.GetCurrentGrid()) {
		for (StashStruct::StashCell &itemId : row) {
			if (itemId - 1 == iv) {
				itemId = 0;
				++clearedCells;
			}
		}
	}

	if (stashList.empty()) {
		return;
	}

	// If the item at the end of stash array isn't the one we removed, we need to swap its position in the array with the removed item
	StashStruct::StashCell lastItemIndex = static_cast<StashStruct::StashCell>(stashList.size() - 1);
	if (lastItemIndex != iv) {
		stashList[iv] = stashList[lastItemIndex];

		for (auto &[_, grid] : Stash.stashGrids) {
			for (auto &row : grid) {
				for (StashStruct::StashCell &itemId : row) {
					if (itemId == lastItemIndex + 1) {
						itemId = iv + 1;
					}
				}
			}
		}
	}
	stashList.pop_back();
	Stash.dirty = true;

	DevxStashTrace(StrCat("remove iv ", static_cast<int>(iv), " cleared cells ", clearedCells, " page ", GetPage(), " size now ", static_cast<int>(stashList.size())).c_str());
}

void StashStruct::SetPage(unsigned newPage)
{
	page = std::min(newPage, LastStashPage);
	dirty = true;
}

void StashStruct::NextPage(unsigned offset)
{
	if (page <= LastStashPage) {
		page += std::min(offset, LastStashPage - page);
	} else {
		page = LastStashPage;
	}
	dirty = true;
}

void StashStruct::PreviousPage(unsigned offset)
{
	if (page <= LastStashPage) {
		page -= std::min(offset, page);
	} else {
		page = LastStashPage;
	}
	dirty = true;
}

void StashStruct::RefreshItemStatFlags()
{
	for (auto &item : Stash.stashList) {
		item.updateRequiredStatsCacheForPlayer(*MyPlayer);
	}
}

void StartGoldWithdraw()
{
	CloseGoldDrop();

	if (ChatFlag)
		ResetChat();

	Point start = GetPanelPosition(UiPanels::Stash, { 67, 128 });
	SDL_Rect rect = MakeSdlRect(start.x, start.y, 180, 20);
	SDL_SetTextInputRect(&rect);

	IsWithdrawGoldOpen = true;
	GoldWithdrawText[0] = '\0';
	GoldWithdrawInputState.emplace(NumberInputState::Options {
	    .textOptions {
	        .value = GoldWithdrawText,
	        .cursor = &GoldWithdrawCursor,
	        .maxLength = sizeof(GoldWithdrawText) - 1,
	    },
	    .min = 0,
	    .max = std::min(RoomForGold(), Stash.gold),
	});
	SDL_StartTextInput();
}

void WithdrawGoldKeyPress(SDL_Keycode vkey)
{
	Player &myPlayer = *MyPlayer;

	if (myPlayer._pHitPoints >> 6 <= 0) {
		CloseGoldWithdraw();
		return;
	}

	switch (vkey) {
	case SDLK_RETURN:
	case SDLK_KP_ENTER:
		if (const int value = GoldWithdrawInputState->value(); value != 0) {
			WithdrawGold(myPlayer, value);
			PlaySFX(SfxID::ItemGold);
		}
		CloseGoldWithdraw();
		break;
	case SDLK_ESCAPE:
		CloseGoldWithdraw();
		break;
	default:
		break;
	}
}

void DrawGoldWithdraw(const Surface &out)
{
	if (!IsWithdrawGoldOpen) {
		return;
	}

	const std::string_view amountText = GoldWithdrawText;
	const TextInputCursorState &cursor = GoldWithdrawCursor;

	const int dialogX = 30;

	ClxDraw(out, GetPanelPosition(UiPanels::Stash, { dialogX, 178 }), (*GoldBoxBuffer)[0]);

	// Pre-wrap the string at spaces, otherwise DrawString would hard wrap in the middle of words
	const std::string wrapped = WordWrapString(_("How many gold pieces do you want to withdraw?"), 200);

	// The split gold dialog is roughly 4 lines high, but we need at least one line for the player to input an amount.
	// Using a clipping region 50 units high (approx 3 lines with a lineheight of 17) to ensure there is enough room left
	//  for the text entered by the player.
	DrawString(out, wrapped, { GetPanelPosition(UiPanels::Stash, { dialogX + 31, 75 }), { 200, 50 } },
	    { .flags = UiFlags::ColorWhitegold | UiFlags::AlignCenter, .lineHeight = 17 });

	// Even a ten digit amount of gold only takes up about half a line. There's no need to wrap or clip text here so we
	// use the Point form of DrawString.
	DrawString(out, amountText, GetPanelPosition(UiPanels::Stash, { dialogX + 37, 128 }),
	    {
	        .flags = UiFlags::ColorWhite | UiFlags::PentaCursor,
	        .cursorPosition = static_cast<int>(cursor.position),
	        .highlightRange = { static_cast<int>(cursor.selection.begin), static_cast<int>(cursor.selection.end) },
	    });
}

void CloseGoldWithdraw()
{
	if (!IsWithdrawGoldOpen)
		return;
	SDL_StopTextInput();
	IsWithdrawGoldOpen = false;
	GoldWithdrawInputState = std::nullopt;
}

bool HandleGoldWithdrawTextInputEvent(const SDL_Event &event)
{
	return HandleNumberInputEvent(event, *GoldWithdrawInputState);
}

/** @brief Dev-only trace line, appended to DEVX_FILL_TRACE when the variable is set. */
void DevxFillTrace(const char *message)
{
	const char *path = std::getenv("DEVX_FILL_TRACE");
	if (path == nullptr)
		return;
	if (FILE *traceFile = std::fopen(path, "a")) {
		std::fprintf(traceFile, "fill: %s\n", message);
		std::fclose(traceFile);
	}
}

bool AutoPlaceItemInStash(Player &player, const Item &item, bool persistItem)
{
	if (!IsItemAllowedInStash(item))
		return false;

	if (item._itype == ItemType::Gold) {
		if (Stash.gold > std::numeric_limits<int>::max() - item._ivalue)
			return false;
		if (persistItem) {
			Stash.gold += item._ivalue;
			Stash.dirty = true;
		}
		return true;
	}

	Size itemSize = GetInventorySize(item);
	DevxFillTrace(StrCat("apl: size ", itemSize.width, "x", itemSize.height).c_str());

	// Try to add the item to the current active page and if it's not possible move forward
	for (unsigned pageCounter = 0; pageCounter < CountStashPages; pageCounter++) {
		unsigned pageIndex = Stash.GetPage() + pageCounter;
		// Wrap around if needed
		if (pageIndex >= CountStashPages)
			pageIndex -= CountStashPages;
		if (pageCounter == 0)
			DevxFillTrace(StrCat("apl: page ", pageIndex, " of ", CountStashPages).c_str());
		// Search all possible position in stash grid
		for (auto stashPosition : PointsInRectangle(Rectangle { { 0, 0 }, Size { 10 - (itemSize.width - 1), 10 - (itemSize.height - 1) } })) {
			// Check that all needed slots are free
			bool isSpaceFree = true;
			for (auto itemPoint : PointsInRectangle(Rectangle { stashPosition, itemSize })) {
				uint16_t iv = Stash.stashGrids[pageIndex][itemPoint.x][itemPoint.y];
				if (iv != 0) {
					isSpaceFree = false;
					break;
				}
			}
			if (!isSpaceFree)
				continue;
			if (persistItem) {
				Stash.stashList.push_back(item);
				uint16_t stashIndex = static_cast<uint16_t>(Stash.stashList.size() - 1);
				Stash.stashList[stashIndex].position = stashPosition + Displacement { 0, itemSize.height - 1 };
				AddItemToStashGrid(pageIndex, stashPosition, stashIndex, itemSize);
				Stash.dirty = true;
			}
			return true;
		}
	}

	return false;
}

namespace {

/** @brief Finds the stash entry that claims the given unique item, healthy or not. */
Item *FindStashedUnique(_unique_items uid)
{
	for (Item &item : Stash.stashList) {
		if (item._iMagical == ITEM_QUALITY_UNIQUE && item._iUid == uid)
			return &item;
	}
	return nullptr;
}

/** @brief Base item type of a unique item, picked the same way SpawnUnique() does. */
std::optional<_item_indexes> BaseItemForUnique(_unique_items uid)
{
	for (size_t index = 0; index < AllItemsList.size(); ++index) {
		if (AllItemsList[index].iItemId == UniqueItems[uid].UIItemId)
			return static_cast<_item_indexes>(index);
	}
	return std::nullopt;
}

} // namespace

int FillStashWithUniques(Player &player, unsigned firstPage)
{
	DevxFillTrace("entered");
	// Placement walks forward from the active page, wrapping at the end of the stash.
	Stash.SetPage(std::min(firstPage, LastStashPage));
	DevxFillTrace("page set");

	// Uniques stashed by an earlier run may still be unidentified; the player asked
	// for identified ones, so give the whole stash its names back.
	int identified = 0;
	for (Item &item : Stash.stashList) {
		if (item._iMagical == ITEM_QUALITY_UNIQUE && !item._iIdentified) {
			item._iIdentified = true;
			++identified;
		}
	}

	int placed = 0;
	int repaired = 0;
	const int iconCount = GetItemIconCount();
	DevxFillTrace(StrCat("icons ", iconCount, " uniques ", static_cast<int>(UniqueItems.size())).c_str());
	for (size_t uid = 0; uid < UniqueItems.size(); ++uid) {
		const auto uniqueId = static_cast<_unique_items>(uid);
		Item *stashed = FindStashedUnique(uniqueId);
		if (stashed != nullptr && !stashed->isEmpty())
			continue;
		const std::optional<_item_indexes> baseIndex = BaseItemForUnique(uniqueId);
		if (!baseIndex.has_value()) {
			DevxFillTrace(StrCat("no base uid ", uid, " ", UniqueItems[uniqueId].UIName).c_str());
			continue;
		}
		DevxFillTrace(StrCat("item ", uid, " base ", static_cast<int>(*baseIndex), " ", UniqueItems[uniqueId].UIName).c_str());

		Item item {};
		GetItemAttrs(item, *baseIndex, 16);
		SetupUniqueItem(player, item, uniqueId);
		SetupItem(item);
		item._iIdentified = true; // the fill is for the player: every unique must show its name
		DevxFillTrace(StrCat("item set up curs ", static_cast<int>(item._iCurs), " itype ", static_cast<int>(item._itype), " misc ", static_cast<int>(item._iMiscId)).c_str());

		if (static_cast<int>(item._iCurs) < 0 || static_cast<int>(item._iCurs) >= iconCount) {
			// No sprite for this icon in the loaded data files, sizing it would read past the sprite list.
			DevxFillTrace(StrCat("skip uid ", uid, " icon ", static_cast<int>(item._iCurs), " of ", iconCount, " ", UniqueItems[uniqueId].UIName).c_str());
			continue;
		}

		if (stashed != nullptr) {
			// A husk left by an older save: rebuild it where it lies so the grid cells that
			// point at this entry stay valid.
			const auto anchor = stashed->position;
			*stashed = item;
			stashed->position = anchor;
			Stash.dirty = true;
			DevxFillTrace(StrCat("repair uid ", uid, " ", UniqueItems[uniqueId].UIName).c_str());
			++repaired;
			continue;
		}

		if (!AutoPlaceItemInStash(player, item, true))
			break; // the stash has no room left
		DevxFillTrace("item placed");

		++placed;
	}
	DevxFillTrace(StrCat("loop done, placed ", placed, " repaired ", repaired).c_str());

	int uniquesInStash = 0;
	int unmarked = 0;
	for (const Item &stashed : Stash.stashList) {
		if (stashed._iMagical != ITEM_QUALITY_UNIQUE)
			continue;
		++uniquesInStash;
		if (!stashed._iIdentified)
			++unmarked;
	}
	DevxFillTrace(StrCat("stash now: ", uniquesInStash, " uniques, ", unmarked, " unidentified").c_str());

	if (placed > 0 || identified > 0 || repaired > 0) {
		sfile_write_stash();
		Log(StrCat("stash: placed ", placed, " unique items from page ", Stash.GetPage() + 1, ", identified ", identified, " older ones, repaired ", repaired));
	}

	return placed;
}

int RerollStashUniques(Player &player)
{
	const char *rerollMode = std::getenv("DEVX_STASH_REROLL");
	const bool ringsOnly = rerollMode != nullptr && std::strcmp(rerollMode, "ring") == 0;
	int rerolled = 0;
	int skipped = 0;
	for (Item &stashed : Stash.stashList) {
		if (stashed._iMagical != ITEM_QUALITY_UNIQUE)
			continue;
		if (ringsOnly && stashed._itype != ItemType::Ring)
			continue;
		if (stashed._iUid < 0 || static_cast<size_t>(stashed._iUid) >= UniqueItems.size()) {
			DevxFillTrace(StrCat("reroll: skip uid ", stashed._iUid, " ", stashed._iIName).c_str());
			++skipped;
			continue;
		}
		const auto uid = static_cast<_unique_items>(stashed._iUid);
		const std::optional<_item_indexes> baseIndex = BaseItemForUnique(uid);
		if (!baseIndex.has_value()) {
			DevxFillTrace(StrCat("reroll: no base uid ", stashed._iUid, " ", stashed._iIName).c_str());
			++skipped;
			continue;
		}

		const int oldMinDam = stashed._iMinDam;
		const int oldMaxDam = stashed._iMaxDam;
		const int oldAC = stashed._iAC;

		Item item {};
		GetItemAttrs(item, *baseIndex, UniqueItems[uid].UIMinLvl);
		SetupUniqueItem(player, item, uid);
		SetupItem(item);
		item._iIdentified = stashed._iIdentified;

		const Point anchor = stashed.position;
		stashed = item;
		stashed.position = anchor;
		Stash.dirty = true;
		++rerolled;

		DevxFillTrace(StrCat("reroll: uid ", stashed._iUid, " ", stashed._iIName, " dam ", oldMinDam, "-", oldMaxDam, " -> ", stashed._iMinDam, "-", stashed._iMaxDam, " ac ", oldAC, " -> ", stashed._iAC, " tohit ", stashed._iPLToHit, " dam% ", stashed._iPLDam).c_str());
	}

	int uniquesInStash = 0;
	for (const Item &stashed : Stash.stashList) {
		if (stashed._iMagical == ITEM_QUALITY_UNIQUE)
			++uniquesInStash;
	}

	DevxFillTrace(StrCat("reroll done: rerolled ", rerolled, " skipped ", skipped, ", stash has ", uniquesInStash, " uniques").c_str());

	if (rerolled > 0) {
		sfile_write_stash();
		Log(StrCat("stash: rerolled ", rerolled, " unique items, skipped ", skipped, ", stash has ", uniquesInStash, " uniques"));
	}

	return rerolled;
}

int DevxRerollStashFromEnv()
{
	if (std::getenv("DEVX_STASH_REROLL") == nullptr || MyPlayer == nullptr)
		return 0;

	static bool alreadyRerolled = false;
	if (alreadyRerolled)
		return 0;
	alreadyRerolled = true;

	return RerollStashUniques(*MyPlayer);
}

int DevxFillStashFromEnv()
{
	const char *firstPageFromEnv = std::getenv("DEVX_STASH_UNIQUES");
	if (firstPageFromEnv == nullptr || MyPlayer == nullptr)
		return 0;

	static bool alreadyFilled = false;
	if (alreadyFilled)
		return 0;
	alreadyFilled = true;

	// Pages are counted from one in the UI and from zero in the stash.
	const unsigned firstPageNumber = static_cast<unsigned>(std::strtoul(firstPageFromEnv, nullptr, 10));
	return FillStashWithUniques(*MyPlayer, firstPageNumber > 0 ? firstPageNumber - 1 : 0);
}

} // namespace devilution
