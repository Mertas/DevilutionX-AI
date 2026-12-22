/**
 * @file bot/items.cpp
 *
 * Prices and buying rules: the small, pure half of the loot logic. Everything that needs the
 * hero's own state (junk, upgrades, the worn comparison) stays with the bot's state.
 */
#include "bot/loot.h"

#include "stores.h"

#include "bot/items.h"

#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"

#include <algorithm>

#include "diablo.h"
#include "itemdat.h"
#include "inv.h"
#include "quests.h"
#include "qol/stash.h"
#include "spells.h"

namespace devilution::bot {

bool BetterThanWorn(const Player &player, const Item &candidate);   // defined below IsJunk()

int SellPrice(const Item &item)
{
	// StartSmithSell() builds its list copies from `_ivalue` (which is `_iIvalue` only for
	// identified magical items) and offers max(_ivalue / 4, 1).
	const int base = (item._iMagical != ITEM_QUALITY_NORMAL && item._iIdentified) ? item._iIvalue : item._ivalue;
	return std::max(base / 4, 1);
}

bool SmithWouldBuy(const Item &item)
{
	// Mirrors SmithSellOk() in stores.cpp exactly: empty slots are never offered, oils are
	// the one misc class the smith takes (Adria refuses them), quest pieces never sell,
	// staves are bought only by Hellfire, and the Horadric staff never.
	if (item.isEmpty())
		return false;
	if (item._iMiscId > IMISC_OILFIRST && item._iMiscId < IMISC_OILLAST)
		return true;
	if (item._itype == ItemType::Misc || item._itype == ItemType::Gold)
		return false;
	if (item._itype == ItemType::Staff && (!gbIsHellfire || IsValidSpell(item._iSpell)))
		return false;
	if (item._iClass == ICLASS_QUEST)
		return false;
	if (item.IDidx == IDI_LAZSTAFF)
		return false;
	return true;
}

/** @brief Empty cells in the pack grid: the real measure of "the pack is nearly full". */
int FreeInventoryCells(const Player &player)
{
	int free = 0;
	for (const int8_t cell : player.InvGrid) {
		if (cell == 0)
			free++;
	}
	return free;
}

/** @brief Healing potions sitting in the pack (the belt is their real home). */
int PackPotionCount(const Player &player)
{
	int count = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL))
			count++;
	}
	return count;
}

/** @brief Healing (and full-healing) potions currently carried, belt and pack together. */
int CountHealingPotions(const Player &player)
{
	int count = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL))
			count++;
	}
	for (int i = 0; i <= INVITEM_BELT_LAST - INVITEM_BELT_FIRST; i++) {
		const Item &item = player.SpdList[i];
		if (!item.isEmpty() && (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL))
			count++;
	}
	return count;
}

/** @brief Identify scrolls carried in the pack. */
int CountIdentifyScrolls(const Player &player)
{
	int count = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && item._iMiscId == IMISC_SCROLL && item.isScrollOf(SpellID::Identify))
			count++;
	}
	return count;
}

/**
 * @brief Pick the next unidentified item worth paying Cain to identify.
 *
 * Cain charges the item's full value, and the smith pays a quarter of it, so identifying
 * only pays off for items the hero might actually wear or stash: uniques and pieces whose
 * requirements the hero meets. Cheap unknown trinkets are sold as they are.
 * @return pack slot, or -1 (the identify list order is not needed, the bot only asks).
 */
int FindUnidentifiedToIdentify(const Player &player)
{
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || item._iMagical == ITEM_QUALITY_NORMAL || item._iIdentified)
			continue;
		// Every unidentified magic item is worth Cain's fee before it is sold: unknown gear
		// sells for its unidentified value, and the hero cannot tell an upgrade from junk.
		return i;
	}
	return -1;
}

/** @brief True when a worn piece is magic and has not been identified yet. */
bool HasUnidentifiedWorn(const Player &player)
{
	for (const Item &item : player.InvBody) {
		if (!item.isEmpty() && item._iMagical != ITEM_QUALITY_NORMAL && !item._iIdentified)
			return true;
	}
	return false;
}

/**
 * @brief Body slot a pack item would go to, and which worn piece it would replace.
 *
 * The engine's own auto-equip only fills EMPTY body slots (CanEquip() refuses an occupied
 * location), so a better sword found or bought while one was already worn never went on:
 * it sat in the pack, the bot kept comparing against the old weapon and kept buying the
 * same "upgrade". A human shift-clicks the item onto the doll and the weaker piece drops
 * into the pack; this picks the slot that shift-click would use.
 * @return NUM_INVLOC when the item has no slot it could take right now.
 */
inv_body_loc TargetSlotFor(const Player &player, const Item &item)
{
	switch (player.GetItemLocation(item)) {
	case ILOC_ARMOR:
		return INVLOC_CHEST;
	case ILOC_HELM:
		return INVLOC_HEAD;
	case ILOC_AMULET:
		return INVLOC_AMULET;
	case ILOC_RING: {
		const Item &left = player.InvBody[INVLOC_RING_LEFT];
		const Item &right = player.InvBody[INVLOC_RING_RIGHT];
		const int leftScore = (left.isEmpty() || !left.isJewelry()) ? -1 : GearScore(player, left);
		const int rightScore = (right.isEmpty() || !right.isJewelry()) ? -1 : GearScore(player, right);
		if (leftScore < 0)
			return INVLOC_RING_LEFT;
		if (rightScore < 0)
			return INVLOC_RING_RIGHT;
		return leftScore <= rightScore ? INVLOC_RING_LEFT : INVLOC_RING_RIGHT;
	}
	case ILOC_ONEHAND: {
		const Item &left = player.InvBody[INVLOC_HAND_LEFT];
		const Item &right = player.InvBody[INVLOC_HAND_RIGHT];
		// Nothing one-handed may share a hand pair with a two-handed weapon.
		if (player.GetItemLocation(left) == ILOC_TWOHAND || player.GetItemLocation(right) == ILOC_TWOHAND)
			return NUM_INVLOC;
		// A shield competes only with a shield, a weapon only with a weapon; anything else
		// in a hand is not something this item may replace.
		const auto fits = [&item](const Item &worn) {
			if (worn.isEmpty())
				return 0;                       // free hand
			if (item.isShield())
				return worn.isShield() ? 1 : -1;
			return worn.isWeapon() ? 1 : -1;
		};
		const int leftFit = fits(left);
		const int rightFit = fits(right);
		if (leftFit == 0)
			return INVLOC_HAND_LEFT;
		if (rightFit == 0)
			return INVLOC_HAND_RIGHT;
		if (leftFit > 0 && rightFit > 0)
			return GearScore(player, left) <= GearScore(player, right) ? INVLOC_HAND_LEFT : INVLOC_HAND_RIGHT;
		if (leftFit > 0)
			return INVLOC_HAND_LEFT;
		if (rightFit > 0)
			return INVLOC_HAND_RIGHT;
		return NUM_INVLOC;
	}
	case ILOC_TWOHAND:
		// Both hands have to be free for a two-handed weapon. Emptying two occupied hands
		// is not a swap the bot can do safely, so such an item waits for a free pair.
		if (player.InvBody[INVLOC_HAND_LEFT].isEmpty() && player.InvBody[INVLOC_HAND_RIGHT].isEmpty())
			return INVLOC_HAND_LEFT;
		return NUM_INVLOC;
	default:
		return NUM_INVLOC;
	}
}

/**
 * @brief How good a piece of equipment is for this hero, in one number.
 *
 * The item's stat fields already carry every prefix and suffix the roll produced, so the score
 * needs no affix table: it weighs what a warrior needs (damage, AC, resistances, vitality)
 * against what he does not (magic). An unidentified piece scores nothing: its affixes are
 * hidden until Cain names it, and guessing would put a cursed blade in his hand.
 */
int GearScore(const Player &player, const Item &item)
{
	if (item.isEmpty())
		return 0;
	if (!item._iIdentified && item._iMagical != ITEM_QUALITY_NORMAL)
		return 0;
	const bool weapon = item._itype == ItemType::Sword || item._itype == ItemType::Axe
	    || item._itype == ItemType::Mace || item._itype == ItemType::Staff
	    || item._itype == ItemType::Bow;
	int score = 0;
	if (weapon) {
		const int averageDamage = (item._iMinDam + item._iMaxDam) / 2;
		score += averageDamage * 60;
		score += item._iPLDam * 3;
		score += item._iPLToHit * 2;
		score += item._iFMinDam + item._iFMaxDam + item._iLMinDam + item._iLMaxDam;
	} else {
		score += item._iAC * 12;
		score += item._iPLAC * 12;
	}
	score += (item._iPLFR + item._iPLLR + item._iPLMR) * 10;
	score += item._iPLStr * 12 + item._iPLDex * 8 + item._iPLVit * 10;
	score += item._iPLMag;
	score += item._iPLHP * 3 + item._iPLMana;
	score += item._iPLDamMod * 2;
	score += item._iPLGetHit * 2;
	if (item._iMagical == ITEM_QUALITY_UNIQUE)
		score += 400;
	else if (item._iMagical == ITEM_QUALITY_MAGIC)
		score += 150;
	return score;
}

/** @brief Score of the piece worn in the slot this candidate would occupy, 0 when empty. */
int WornScoreFor(const Player &player, const Item &candidate)
{
	const inv_body_loc loc = TargetSlotFor(player, candidate);
	if (loc == NUM_INVLOC)
		return 0;
	const Item &worn = player.InvBody[loc];
	if (worn.isEmpty()) {
		// A free hand (the shield slot is empty, so a one-handed weapon targets it) must not make
		// every spare look like an upgrade: compare with the weapon actually worn instead.
		const Item &left = player.InvBody[INVLOC_HAND_LEFT];
		const Item &right = player.InvBody[INVLOC_HAND_RIGHT];
		const Item &other = (&worn == &left) ? right : left;
		// Compare within the same class of gear (weapon with weapon, armour with armour), not the exact
		// item type: a mace in the free hand was measured against nothing and "beats worn 0", so the
		// smith sold the bot a mace while the shield it actually needs stayed on the shelf.
		if (!other.isEmpty() && other._iClass == candidate._iClass && other._iClass == ICLASS_WEAPON
		    && !(other._itype == ItemType::Bow && player._pClass != HeroClass::Rogue))
			return GearScore(player, other);
		return 0;
	}
	if (worn._itype == ItemType::Bow && player._pClass != HeroClass::Rogue)
		return 0;                       // a bow in a warrior's hands is not equipment
	// A Rogue fights with a bow: a sword in her hand is worth nothing as a weapon, so any bow
	// counts as an upgrade over it whatever the score says.
	if (player._pClass == HeroClass::Rogue && (loc == INVLOC_HAND_LEFT || loc == INVLOC_HAND_RIGHT)
	    && worn._itype != ItemType::Bow)
		return 0;
	return GearScore(player, worn);
}

int WornValueFor(const Player &player, const Item &candidate)
{
	const inv_body_loc loc = TargetSlotFor(player, candidate);
	if (loc == NUM_INVLOC)
		return -1;
	const Item &worn = player.InvBody[loc];
	if (worn.isEmpty()) {
		const Item &left = player.InvBody[INVLOC_HAND_LEFT];
		const Item &right = player.InvBody[INVLOC_HAND_RIGHT];
		const Item &other = (&worn == &left) ? right : left;
		if (!other.isEmpty() && other._iClass == candidate._iClass && other._iClass == ICLASS_WEAPON)
			return other._iIvalue > 0 ? other._iIvalue : other._ivalue;
		return 0;
	}
	// _iIvalue is only filled in for identified magic items: an unidentified worn piece reported 0,
	// and "a spare is junk when it does not beat the worn value" then never fired - a 350-gold sword
	// was carried as if it were treasure and the smith was offered nothing ("sold 0" twice).
	return worn._iIvalue > 0 ? worn._iIvalue : worn._ivalue;
}

/** @brief Scrolls of town portal in the pack or on the belt. */
int CountPortalScrolls(const Player &player)
{
	int count = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && item.isScrollOf(SpellID::TownPortal))
			count++;
	}
	for (int i = 0; i <= INVITEM_BELT_LAST - INVITEM_BELT_FIRST; i++) {
		const Item &item = player.SpdList[i];
		if (!item.isEmpty() && item.isScrollOf(SpellID::TownPortal))
			count++;
	}
	return count;
}

bool IsJunk(const Player &player, const Item &item)
{
	if (item.isEmpty() || item.isGold())
		return false;                       // empty slots and loose coins are not loot
	if (item._iClass == ICLASS_QUEST)
		return false;                       // quest pieces stay with the hero
	if (item._iMagical == ITEM_QUALITY_UNIQUE)
		return false;                       // uniques belong in the stash, not at the smith
	if (item._iMagical != ITEM_QUALITY_NORMAL && !item._iIdentified) {
		// Unknown magic: naming it at Cain raises the price, but identification must never keep the
		// pack loaded ("sold not everything"). Name it only when there is room to spare; otherwise
		// it is sold as it stands.
		if (player._pGold >= item._iIvalue && FreeInventoryCells(player) > 8 && !BetterThanWorn(player, item))
			return false;
		return SmithWouldBuy(item) && SellPrice(item) > 0;
	}
	if (!SmithWouldBuy(item))
		return false;                       // the smith would not take it anyway
	if (SellPrice(item) <= 0)
		return false;                       // nothing pays for it
	if (item._iIdentified && item.isEquipment() && item._iMagical != ITEM_QUALITY_UNIQUE) {
		const int score = GearScore(player, item);
		const int wornScore = WornScoreFor(player, item);
		if (wornScore > 0 && score * 2 < wornScore)
			return true;                // half the hero's current piece: not worth a cell
	}
	if (item._iMagical == ITEM_QUALITY_NORMAL && FreeInventoryCells(player) <= 6)
		return true;                        // a crowded pack keeps magic, not ordinary spares
	if (!player.CanUseItem(item))
		return true;                        // the hero can never use it: it is luggage
	const int wornValue = WornValueFor(player, item);
	if (wornValue < 0)
		return true;                        // there is no slot it could even go into
	// A piece that beats what is worn is worn, not sold. Everything else goes to the smith: the pack
	// must end the visit empty of loot, so "is this spare worth a cell" is not a question any more.
	if (item.isEquipment() && item._iStatFlag && GearScore(player, item) > WornScoreFor(player, item) + BotUpgradeMargin())
		return false;
	return true;
}

bool SellsManaAndStaves(const Player &player)
{
	return player._pClass == HeroClass::Warrior || player._pClass == HeroClass::Rogue;
}

bool IsMiscJunk(const Player &player, const Item &item)
{
	if (item.isEmpty() || item._iClass == ICLASS_QUEST)
		return false;
	// Staves sell at Adria (WitchSellOk), never at the smith: SmithWouldBuy() refuses them.
	// The warrior and the rogue fight with steel or a bow, so a staff is gold whatever the
	// engine thinks of its requirements; anyone else only sells one they cannot use.
	if (item._itype == ItemType::Staff)
		return item.IDidx != IDI_LAZSTAFF && (SellsManaAndStaves(player) || !player.CanUseItem(item));
	if (item._iMiscId == IMISC_MANA || item._iMiscId == IMISC_FULLMANA) {
		// A hero who knows an attack spell drinks these whatever his class line says: the
		// old class test sold the mage's flasks back to Adria right after he looted them.
		if (UsesManaPotions(player))
			return false;
		return true;
	}
	if (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL) {
		// The same number the town visit stocks up to: selling below it turned the Adria stop
		// into an undo of Pepin's counter (buy seven, sell four, buy them again next visit).
		// Only a real surplus is sold, and the pack keeps a small reserve besides.
		if (!UsesHealthPotions(player))
			return true; // a shielded mage has no use for healing flasks
		return PackPotionCount(player) > 3 && CountHealingPotions(player) > BotPotionStock();
	}
	// Rejuvenation flasks are gold, not belt stock: the hero asked for them to be sold, and
	// Adria buys them whether they sit in the pack or on the belt.
	if (item._iMiscId == IMISC_REJUV || item._iMiscId == IMISC_FULLREJUV)
		return true;
	if (item._iMiscId == IMISC_SCROLL || item._iMiscId == IMISC_SCROLLT) {
		// The trip home keeps two town portals; extras are gold.
		if (item.isScrollOf(SpellID::TownPortal))
			return CountPortalScrolls(player) > PortalScrollsWanted;
		// An identify scroll is worth keeping while something still needs a name (Cain charges
		// gold for the same job); once nothing does, it is dead weight like the rest.
		if (item.isScrollOf(SpellID::Identify))
			return CountIdentifyScrolls(player) > 1 || (FindUnidentifiedToIdentify(player) < 0 && !HasUnidentifiedWorn(player));
		return true;
	}
	// A stat elixir is one point of attribute; past the engine's cap the bottle is nothing but
	// its price, and Adria pays it. Below the cap DrinkStatElixir() opens it instead.
	if (IsStatElixir(item))
		return !StatElixirHelps(player, item);
	return false;
}

/** @brief True when the pack holds anything for the Adria sell visit. */
bool HasMiscJunk(const Player &player)
{
	for (int i = 0; i < player._pNumInv; i++) {
		if (IsMiscJunk(player, player.InvList[i]))
			return true;
	}
	// Mana flasks and spare scrolls also sit on the belt; Adria's sell list includes them.
	for (const Item &item : player.SpdList) {
		if (!item.isEmpty() && IsMiscJunk(player, item))
			return true;
	}
	return false;
}

/**
 * @brief The quest a carried piece belongs to, or Q_INVALID when it belongs to none.
 *
 * Only the pieces the town errands know a buyer for are listed: everything else on the
 * ICLASS_QUEST list (the anvil, the staff of Lazarus) is handled by the engine when it is
 * picked up and must keep being picked up.
 */
static quest_id QuestForQuestItem(_item_indexes id)
{
	switch (id) {
	case IDI_BANNER:
		return Q_LTBANNER;
	case IDI_ROCK:
		return Q_ROCK;
	case IDI_ANVIL:
		return Q_ANVIL;
	case IDI_MUSHROOM:
	case IDI_FUNGALTM:
	case IDI_BRAIN:
	case IDI_SPECELIX:
		return Q_MUSHROOM;
	case IDI_GLDNELIX:
		return Q_VEIL;
	case IDI_LAZSTAFF:
		return Q_BETRAYER;
	case IDI_BLDSTONE:
		return Q_BLOOD;
	case IDI_MAPOFDOOM:
		return Q_GRAVE;
	case IDI_RUNEBOMB:
		return Q_FARMER;
	case IDI_THEODORE:
		return Q_GIRL;
	case IDI_GREYSUIT:
	case IDI_BROWNSUIT:
		return Q_JERSEY;
	default:
		return Q_INVALID;
	}
}

/** @brief True when the quest behind a quest piece is finished, so the piece is litter. */
static bool QuestPieceFinished(_item_indexes id, quest_id quest)
{
	const auto active = Quests[quest]._qactive;
	if (active == QUEST_DONE || active == QUEST_NOTAVAIL || active == QUEST_HIVE_DONE)
		return true;
	// The rune bomb serves both farmer variants: it is only litter once the hive is open in
	// the variant this game rolled (the farmer's DONE above, or Lester's finished Jersey).
	if (id == IDI_RUNEBOMB)
		return Quests[Q_JERSEY]._qactive == QUEST_DONE;
	return false;
}

/**
 * @brief True when a pile on the floor is worth walking over.
 *
 * Gold, quest pieces, consumables and anything the smith pays for are always worth it.
 * Of the gear, only a real upgrade is: an item that cannot be worn and cannot be sold
 * (a staff the smith refuses, an item with no free body slot) is pure luggage, and the
 * pack that holds it eventually refuses loot that does have value.
 */
/**
 * @brief True when this flask is one the hero's class never drinks.
 *
 * The archer takes no mana flasks and the shielded mage takes no healing flasks, whether
 * the pack has room or not: the "a floor is left empty" rule below used to sweep them up
 * for resale and filled the pack with bottles nobody would ever drink.
 */
static bool IsUnwantedPotion(const Player &player, const Item &item)
{
	if (item._itype != ItemType::Misc)
		return false;
	if ((item._iMiscId == IMISC_MANA || item._iMiscId == IMISC_FULLMANA) && !UsesManaPotions(player))
		return true;
	if ((item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL) && !UsesHealthPotions(player))
		return true;
	return false;
}


bool WantsLootItem(const Player &player, const Item &item)
{
	if (item.isEmpty())
		return false;
	// Every named quest piece (the anvil, the elixirs, the staff, the suits...) is wanted while
	// its quest is live, whatever class the data gives it, and litter once the quest is over:
	// the town errand drops such leftovers, and this gate keeps the town pickup from lifting
	// them again on the next tick (the dropped-and-picked-up rock loop). The elixirs and the
	// staff are Misc-class pieces with no price tag, so without this line they depended on the
	// pack having room to spare.
	const quest_id quest = QuestForQuestItem(item.IDidx);
	if (quest != Q_INVALID)
		return !QuestPieceFinished(item.IDidx, quest);
	// "Bot: pick up loot" off: piles stay on the floor. Quest items are the one exception
	// (the quest check below) -- a run that cannot deliver its quest piece helps nobody.
	if (!BotPickupLoot() && item._iClass != ICLASS_QUEST)
		return false;
	if (item.isGold())
		return true;
	if (item._iClass == ICLASS_QUEST)
		return true;
	// A floor is left empty, not half-empty. While the pack has room to spare every piece
	// with a price tag comes along; the "is this worth a cell" debate below only starts when
	// the pack fills up, and that is what the walk home is for. The reported symptom was a
	// floor declared looted with dozens of piles still lying on it.
	// A flask the class never drinks is not loot, room in the pack or not.
	if (IsUnwantedPotion(player, item))
		return false;
	if (FreeInventoryCells(player) > 6 && SellPrice(item) > 0)
		return true;
	if (item._itype == ItemType::Misc) {
		// The warrior and the rogue have no spell worth drinking for: mana potions are dead
		// weight. Do not pick them up, do not stock them on the belt, do not buy them.
		if ((item._iMiscId == IMISC_MANA || item._iMiscId == IMISC_FULLMANA) && !UsesManaPotions(player))
			return false;
		if (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL) {
			// The belt holds the flasks the hero drinks from; the pack keeps a small reserve
			// and Adria buys the rest. Taking every flask on the floor filled the pack with
			// potions and left the town trip with nothing to sell.
			if (!UsesHealthPotions(player))
				return false; // the shielded mage leaves healing flasks where they lie
			return PackPotionCount(player) < 3;
		}
		return true;                        // potions, scrolls and books are consumed
	}
	// A staff is Adria's business: SmithWouldBuy() refuses them, so IsJunk() says "not junk"
	// and the piece stayed on the floor although the witch pays for it. A staff the warrior or
	// the rogue will never raise is luggage that turns into gold.
	if (item._itype == ItemType::Staff && item._iClass != ICLASS_QUEST && item.IDidx != IDI_LAZSTAFF
	    && (SellsManaAndStaves(player) || !player.CanUseItem(item)))
		return true;
	// Blue drops are the reason to sweep a floor: the piece may be an upgrade, Cain can name
	// it, and an unidentified unique belongs in the stash. IsJunk() deliberately refuses to
	// judge an unidentified item, so without this line every blue drop was walked past.
	if (item._iMagical == ITEM_QUALITY_UNIQUE) {
		// Once every few seconds, not once per tick: an unreachable unique (a room full of monsters in
		// front of it) filled the whole trace with the same line.
		static int lastUniqueReport = -1000;
		if (ticks - lastUniqueReport > 300) {
			lastUniqueReport = ticks;
			TraceFmt("bot: a unique is on the floor: %s (type %d, value %d)", item._iIName, static_cast<int>(item._itype), item._iIvalue);
		}
		return true;                        // a unique is never left behind, named or not
	}
	if (item._iMagical != ITEM_QUALITY_NORMAL && !item._iIdentified)
		return item.isEquipment() || item._iIvalue >= 300;
	// Normal (white) gear is never flagged identified by the engine (SetupItem only sets the
	// flag for magic items), and the old test read the raw flag: a plain sword with more damage
	// than the worn magic one was carried only when its price tag was higher, which it never is.
	const bool named = item._iIdentified || item._iMagical == ITEM_QUALITY_NORMAL;
	if (item.isEquipment() && named && GearScore(player, item) > WornScoreFor(player, item))
		return true;                        // a real upgrade, whatever its price tag says
	if (IsJunk(player, item))
		return item._iIvalue >= BotLootMinValue(); // cheap junk only clogs the pack on a deep dive
	const int worn = WornValueFor(player, item);
	return worn >= 0 && item._iIvalue > worn;
}

/**
 * @brief True when the hero can actually take this pile: wanted, and the pack has a hole for it.
 *
 * "There is loot on the floor" and "there is loot worth walking to" are not the same answer.
 * LootLeft() said yes to every pile, so a hero whose pack was down to five scattered cells
 * stood on a cleared hall for twenty thousand ticks: the sweep would not end, the descent
 * stayed on hold, and every walk to a pile ended in "no room in the pack". The pack grid is
 * asked the engine's own question (CanFitItemInInventory), so "swept" now means the floor
 * holds nothing the hero could carry.
 *
 * A quest piece is the one exception: the pickup drops the cheapest thing carried to make room
 * for it, so it is worth the walk even when the grid says no.
 */
bool CanTakeLootItem(const Player &player, const Item &item)
{
	if (!WantsLootItem(player, item))
		return false;
	if (item.isGold())
		return true;
	if (item._iClass == ICLASS_QUEST)
		return true;
	const quest_id quest = QuestForQuestItem(item.IDidx);
	if (quest != Q_INVALID && !QuestPieceFinished(item.IDidx, quest))
		return true;   // a Misc-class quest piece (elixir, staff): the pickup makes room for it
	return CanFitItemInInventory(player, item);
}

/** @brief First junk item in the pack, or -1 when there is nothing to sell. */
int FindJunk(const Player &player)
{
	for (int i = 0; i < player._pNumInv; i++) {
		if (IsJunk(player, player.InvList[i]))
			return i;
	}
	return -1;
}

/** @brief What the smith would pay for everything the bot is willing to sell. */
int JunkValue(const Player &player)
{
	int total = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		if (IsJunk(player, player.InvList[i]))
			total += SellPrice(player.InvList[i]);
	}
	return total;
}

/**
 * @brief Body slots with nothing on them, among the pieces the smith actually sells.
 *
 * A hero who starts a game with an empty pack and a purse needs a weapon, a suit of armour and a
 * helm before anything else; the shop visit uses this to keep buying after the first piece
 * instead of walking away dressed only in a sword.
 */
int MissingGearSlots(const Player &player)
{
	int missing = 0;
	const Item &leftHand = player.InvBody[INVLOC_HAND_LEFT];
	const Item &rightHand = player.InvBody[INVLOC_HAND_RIGHT];
	if (leftHand.isEmpty() && rightHand.isEmpty())
		missing++;
	// One hand free next to a one-handed weapon means no shield: the smith sells them and a hero
	// without one takes every blow on the armour. A two-handed weapon or a bow/staff fills the hero's
	// hands by itself, so that case is not "missing".
	if (leftHand.isEmpty() != rightHand.isEmpty()) {
		const Item &worn = leftHand.isEmpty() ? rightHand : leftHand;
		const bool twoHanded = worn._iLoc == ILOC_TWOHAND;
		const bool ranged = worn._itype == ItemType::Bow || worn._itype == ItemType::Staff;
		if (!worn.isEmpty() && !twoHanded && !ranged)
			missing++;
	}
	if (player.InvBody[INVLOC_CHEST].isEmpty())
		missing++;
	if (player.InvBody[INVLOC_HEAD].isEmpty())
		missing++;
	return missing;
}

/**
 * @brief True when @p candidate beats what is worn in its slot.
 *
 * On an empty slot anything usable counts - the old "score above the worn one plus a margin" test
 * rejected every starter piece (a worn score of zero still asked for a margin), which is why a
 * naked hero bought nothing at all.
 */
bool BetterThanWorn(const Player &player, const Item &candidate)
{
	// The Rogue only ever upgrades her weapon to another bow: a stronger sword is not an upgrade
	// for a class that fights at range (and the shop used to buy exactly that).
	const inv_body_loc loc = TargetSlotFor(player, candidate);
	// A slot a unique fills is not a shop-upgrade slot either: the gear pass refuses to take a
	// unique off the hero, so gold spent on "better than the unique" would only buy luggage.
	if (loc != NUM_INVLOC && player.InvBody[loc]._iMagical == ITEM_QUALITY_UNIQUE)
		return false;
	if (candidate._iClass == ICLASS_WEAPON
	    && (player.InvBody[INVLOC_HAND_LEFT]._iMagical == ITEM_QUALITY_UNIQUE
	        || player.InvBody[INVLOC_HAND_RIGHT]._iMagical == ITEM_QUALITY_UNIQUE))
		return false;
	if (player._pClass == HeroClass::Rogue && (loc == INVLOC_HAND_LEFT || loc == INVLOC_HAND_RIGHT)) {
		const bool candidateBow = candidate._itype == ItemType::Bow;
		const bool wornBow = !player.InvBody[loc].isEmpty() && player.InvBody[loc]._itype == ItemType::Bow;
		if (candidateBow != wornBow)
			return candidateBow;
	}
	// A staff is gold, not a weapon, to the classes that sell staves (see SellsManaAndStaves):
	// the gear pass refuses to raise one, so buying one would only carry it to Adria at a loss.
	if (candidate._itype == ItemType::Staff && SellsManaAndStaves(player))
		return false;
	const int wornScore = WornScoreFor(player, candidate);
	if (wornScore <= 0)
		return true;                // nothing worn there: any usable piece is an improvement
	return GearScore(player, candidate) > wornScore + BotUpgradeMargin();
}

/**
 * @brief The best upgrade on the smith's racks, scored the way the bot scores worn gear.
 *
 * The old test compared price tags (`_iIvalue`): a cheap but strong piece never beat an
 * expensive but weak one, so the hero kept a starter weapon for ever while the shelves held
 * better. The score is the same one WearBestGear() uses on the pack, so "better in the shop"
 * and "better in the pack" cannot disagree any more.
 * @return price of the best-scoring usable upgrade, -1 when the racks hold none.
 */
int BestUpgradePrice(const Player &player)
{
	int bestPrice = -1;
	int bestScore = 0;
	auto scan = [&](Item *stock, int count) {
		for (int i = 0; i < count; i++) {
			const Item &candidate = stock[i];
			if (candidate.isEmpty() || !player.CanUseItem(candidate))
				continue;               // not for this hero class or level
			if (candidate._itype == ItemType::Bow && player._pClass != HeroClass::Rogue)
				continue;               // a bow is not an upgrade for a warrior or a sorcerer
			if (WornValueFor(player, candidate) < 0)
				continue;               // no slot on the doll this item could take
			const int score = GearScore(player, candidate);
			if (!BetterThanWorn(player, candidate))
				continue;               // no better than what is already worn
			// Space is deliberately not checked here: this only sizes the withdrawal from the stash, and
			// the pack is emptied by the sell errand right before the upgrade one. Requiring a free slot
			// now meant the shield never raised the withdrawal, the purse stayed at 2500 and a 3100-gold
			// shield stayed on the shelf for ever. The purchase itself still checks the space.
			if (bestPrice < 0 || score > bestScore) {
				bestPrice = candidate._iIvalue;
				bestScore = score;
			}
		}
	};
	scan(PremiumItems, SMITH_PREMIUM_ITEMS);
	scan(SmithItems, SMITH_ITEMS);
	return bestPrice;
}

bool HasUpgrade(const Player &player)
{
	const int price = BestUpgradePrice(player);
	if (price < 0)
		return false;
	// The counters are paid from the purse and the stash is the bank: a piece the purse cannot
	// cover right now is still worth the trip, because the town loop fills the purse from the
	// stash before it walks to the smith. A weapon is not a luxury - an unarmed hero cannot
	// fight - so the reserve does not apply to replacing one.
	const int reserve = IsUnarmed(player) ? 0 : BotGoldReserve();
	const int budget = player._pGold + static_cast<int>(Stash.gold);
	return budget >= price + reserve;
}

/** @brief True when a worn or packed piece has lost durability and the smith should fix it. */
bool HasRepairNeeded(const Player &player)
{
	for (const Item &item : player.InvBody) {
		if (!item.isEmpty() && item._iMaxDur > 0 && item._iDurability < item._iMaxDur)
			return true;
	}
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && item._iMaxDur > 0 && item._iDurability < item._iMaxDur)
			return true;
	}
	return false;
}

/**
 * @brief Next supply worth buying at Adria, or -1.
 *
 * Healing potions keep the hero alive and scrolls of town portal are what let it leave a
 * deep floor without the long climb; both are bought whenever the stock and the purse allow.
 */
int FindSupply(const Player &player, bool heal, bool portal)
{
	// Healing potions are Pepin's trade: Adria's rack filters them out (WitchItemOk()), so
	// looking for them in WitchItems found nothing and the potions errand never ran. Her
	// rack is where the town-portal scrolls are.
	const Item *rack = heal ? HealerItems : WitchItems;
	const int count = heal ? static_cast<int>(sizeof(HealerItems) / sizeof(HealerItems[0])) : WITCH_ITEMS;
	for (int i = 0; i < count; i++) {
		const Item &stock = rack[i];
		if (stock.isEmpty())
			continue;
		const bool matches = heal
		    ? (stock._iMiscId == IMISC_HEAL || stock._iMiscId == IMISC_FULLHEAL)
		    : stock.isScrollOf(SpellID::TownPortal);
		if (!matches)
			continue;
		// Only the wanted item's price has to fit the purse. Bailing out on the first
		// expensive piece of stock is what hid the cheap potions behind it.
		if (player._pGold >= stock._iIvalue)
			return i;
	}
	return -1;
}

/** @brief True when neither hand holds anything: an unarmed hero does almost no damage. */
bool IsUnarmed(const Player &player)
{
	return player.InvBody[INVLOC_HAND_LEFT].isEmpty() && player.InvBody[INVLOC_HAND_RIGHT].isEmpty();
}

} // namespace devilution::bot

