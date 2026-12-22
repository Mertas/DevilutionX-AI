/**
 * @file bot/items.cpp
 *
 * Implementation of the gear handling.
 */
#include "bot/items.h"

#include <algorithm>
#include <cstdlib>

#include "bot/combat.h"
#include "bot/loot.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "inv.h"
#include "items.h"
#include "spelldat.h"
#include "spells.h"
#include "stores.h"

namespace devilution::bot {

/** @brief Drink the first healing potion from the belt; the engine does the rest.
 *
 * UseInvItem() is not usable here: it bails out unless `pcurs == CURSOR_HAND`, and an
 * unattended bot never has a cursor. Belt items live in SpdList, not in InvList.
 */
bool BeltHasRoom(const Player &player);


bool DrinkHealPotion(Player &player)
{
	// A full healing or rejuvenation potion restores far more than an ordinary one, so it
	// was wasted when the hero drank it first, at sixty percent health, and then had only
	// ordinary flasks left for the fight that actually went wrong. Prefer the cheap potion
	// while the wound is ordinary, keep the strong ones for a hero who is nearly dead, and
	// still drink whatever is left rather than standing there potionless.
	auto tryDrink = [&player]() {
		const bool desperate = player._pHitPoints * 3 < player._pMaxHP;
		auto drink = [&player](int slot) {
			Item &item = player.SpdList[slot];
			const int before = player._pHitPoints;
			const bool strong = item._iMiscId == IMISC_FULLHEAL || item._iMiscId == IMISC_REJUV || item._iMiscId == IMISC_FULLREJUV;
			UseItem(player, item._iMiscId, item._iSpell, slot + INVITEM_BELT_FIRST);
			player.RemoveSpdBarItem(slot);
			TraceFmt("bot: drank a %s potion, hp %d -> %d of %d", strong ? "strong" : "healing", before, player._pHitPoints, player._pMaxHP);
		};
		int fallback = -1;
		for (int slot = 0; slot < INVITEM_BELT_LAST - INVITEM_BELT_FIRST + 1; slot++) {
			const Item &item = player.SpdList[slot];
			if (item.isEmpty())
				continue;
			const bool ordinary = item._iMiscId == IMISC_HEAL;
			const bool strong = item._iMiscId == IMISC_FULLHEAL || item._iMiscId == IMISC_REJUV || item._iMiscId == IMISC_FULLREJUV;
			if (!ordinary && !strong)
				continue;
			if (!player.CanUseItem(item))
				continue;
			if (desperate ? strong : ordinary) {
				drink(slot);
				return true;
			}
			if (fallback < 0)
				fallback = slot;
		}
		if (fallback >= 0) {
			drink(fallback);
			return true;
		}
		return false;
	};
	if (tryDrink())
		return true;
	// The belt is empty but the pack may still hold flasks: a human drags one up before
	// drinking it. Without this the pack filled with potions nobody ever drank, and every
	// "pack nearly full" town trip sold nothing.
	if (BeltHasRoom(player)) {
		StockBelt(player);
		if (tryDrink())
			return true;
	}
	return false;
}

/** @brief True when @p item is one of the four bottles that raise an attribute. */
bool IsStatElixir(const Item &item)
{
	switch (item._iMiscId) {
	case IMISC_ELIXSTR:
	case IMISC_ELIXMAG:
	case IMISC_ELIXDEX:
	case IMISC_ELIXVIT:
		return true;
	default:
		return false;
	}
}

/**
 * @brief True when drinking @p item would still raise an attribute the hero has room for.
 *
 * An elixir adds one point and vanishes; drunk at the cap it is five thousand gold of
 * nothing. ModifyPlrStr() and its brothers clamp to the engine's own cap, so the same cap
 * decides whether the bottle is worth opening.
 */
bool StatElixirHelps(const Player &player, const Item &item)
{
	switch (item._iMiscId) {
	case IMISC_ELIXSTR:
		return player._pBaseStr < player.GetMaximumAttributeValue(CharacterAttribute::Strength);
	case IMISC_ELIXMAG:
		return player._pBaseMag < player.GetMaximumAttributeValue(CharacterAttribute::Magic);
	case IMISC_ELIXDEX:
		return player._pBaseDex < player.GetMaximumAttributeValue(CharacterAttribute::Dexterity);
	case IMISC_ELIXVIT:
		return player._pBaseVit < player.GetMaximumAttributeValue(CharacterAttribute::Vitality);
	default:
		return false;
	}
}

/** @brief Drink the first stat elixir in the pack that is not yet wasted. */
bool DrinkStatElixir(Player &player)
{
	// Verification hook: DEVX_GIVE_ELIXIR=1 drops a bottle of every attribute the hero still
	// has room for into the pack, so the whole chain — pack, drink, attribute, trace — can be
	// watched without waiting for a random drop off a champion.
	static bool devGiven = false;
	if (!devGiven) {
		devGiven = true;
		const char *const flag = std::getenv("DEVX_GIVE_ELIXIR");
		if (flag != nullptr && flag[0] != '\0' && flag[0] != '0') {
			int given = 0;
			for (int idx = 0; idx <= static_cast<int>(IDI_LAST) && given < 4; idx++) {
				Item bottle {};
				GetItemAttrs(bottle, static_cast<_item_indexes>(idx), 1);
				if (!StatElixirHelps(player, bottle))
					continue;
				bottle._iIdentified = true;
				if (!AutoPlaceItemInInventory(player, bottle))
					continue;
				TraceFmt("bot: dev elixir %s (misc %d) is in the pack", bottle._iIName, static_cast<int>(bottle._iMiscId));
				given++;
			}
			TraceFmt("bot: dev gave %d elixirs, cells %d", given, FreeInventoryCells(player));
		}
	}
	for (int slot = 0; slot < player._pNumInv; slot++) {
		const Item &item = player.InvList[slot];
		if (item.isEmpty() || !StatElixirHelps(player, item))
			continue;
		const item_misc_id mid = item._iMiscId;
		// The name has to be copied out: RemoveInvItem() shifts the pack up and the array the
		// reference points into is overwritten before the trace is written.
		char name[64];
		snprintf(name, sizeof(name), "%s", item._iIName);
		const int str = player._pBaseStr;
		const int mag = player._pBaseMag;
		const int dex = player._pBaseDex;
		const int vit = player._pBaseVit;
		UseItem(player, mid, item._iSpell, slot + INVITEM_INV_FIRST);
		player.RemoveInvItem(slot);
		TraceFmt("bot: drank the %s (misc %d), str/mag/dex/vit %d/%d/%d/%d was %d/%d/%d/%d", name, static_cast<int>(mid),
		    player._pBaseStr, player._pBaseMag, player._pBaseDex, player._pBaseVit, str, mag, dex, vit);
		return true;
	}
	return false;
}

/**
 * @brief Cast the scroll of @p spell from the pack at @p target.
 *
 * UseItem() puts a targeted scroll on the cursor and waits for a mouse click that an
 * unattended bot never makes, so the scroll was never read. This queues the spell exactly
 * the way the engine's own OnSpellTile() does: the game plays the cast animation, spends
 * the scroll and applies the effect. Returns false when the hero carries no such scroll.
 */
bool CastScrollAt(Player &player, SpellID spell, Point target)
{
	if (leveltype == DTYPE_TOWN && !GetSpellData(spell).isAllowedInTown())
		return false;
	const int8_t spellFrom = FindScrollSlot(player, spell);
	if (spellFrom == 0)
		return false;
	std::fill_n(player.walkpath, MaxPathLength, WALK_NONE);
	player.queuedSpell.spellId = spell;
	player.queuedSpell.spellType = SpellType::Scroll;
	player.queuedSpell.spellFrom = spellFrom;
	player.queuedSpell.spellLevel = player.GetSpellLevel(spell);
	player.destAction = ACTION_SPELL;
	player.destParam1 = target.x;
	player.destParam2 = target.y;
	player.destParam3 = player.GetSpellLevel(spell);
	TraceFmt("bot: reading a scroll of spell %d from slot %d", static_cast<int>(spell), spellFrom);
	return true;
}

/** @brief Healing potions currently on the belt: anything that restores life. */
int CountBeltPotions(const Player &player)
{
	int count = 0;
	for (int i = 0; i < 8; i++) {
		const Item &item = player.SpdList[i];
		if (item.isEmpty())
			continue;
		// A belt of rejuvenation potions is a stocked belt. Counting only IMISC_HEAL made
		// the bot believe it had nothing to drink and walk home for a restock it did not need.
		if (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL || item._iMiscId == IMISC_REJUV || item._iMiscId == IMISC_FULLREJUV)
			count++;
	}
	return count;
}

/**
 * @brief Drop empty entries a past bug left in the pack, freeing their grid cells again.
 *
 * Item::clear() leaves _itype = None in the slot; the old belt-mana move copied such husks
 * into the pack on every town tick, and the grid filled with entries no counter could sell.
 * Removing them is harmless for a healthy pack (holes never occur otherwise).
 */
void CompactInventory(Player &player)
{
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		if (player.InvList[i].isEmpty())
			player.RemoveInvItem(i);
	}
}

/**
 * @brief Wear one pack item if it beats the piece it would replace.
 *
 * Mirrors the engine's shift-click: the replaced item is lifted first (only when the pack
 * has room for it), the new item is equipped, the pack copy is removed and the old piece
 * goes into the pack. Without this the pack filled with "better" gear that was never worn.
 */
bool WearIfBetter(Player &player, int slot)
{
	Item &candidate = player.InvList[slot];
	if (!candidate.isEquipment() || !candidate._iStatFlag)
		return false;
	// A unique is a collection piece: it keeps its pack slot until the stash errand takes it,
	// so the gear pass neither wears it nor empties the slot it lies in.
	if (candidate._iMagical == ITEM_QUALITY_UNIQUE)
		return false;
	// The warrior fights with steel and the archer with a bow: a staff is gold to both, so it
	// never takes a hand away from the weapon.
	if (candidate._itype == ItemType::Staff && SellsManaAndStaves(player))
		return false;
	if (candidate._itype == ItemType::Bow && player._pClass != HeroClass::Rogue)
		return false;               // a bow in a warrior's hands is a wasted slot
	const inv_body_loc loc = TargetSlotFor(player, candidate);
	if (loc == NUM_INVLOC)
		return false;
	const Item &worn = player.InvBody[loc];
	// The doll slot a unique fills is closed for upgrades: the bot never takes a unique off the
	// hero, so nothing in the pack may claim that slot or count its score as improvable.
	if (!worn.isEmpty() && worn._iMagical == ITEM_QUALITY_UNIQUE) {
		// One line every ten seconds per slot: the gear pass runs on every tick, and this
		// unthrottled line alone filled a 180 MB trace with the same sentence.
		static int closedReported[static_cast<int>(NUM_INVLOC)] = {};
		if (ticks - closedReported[static_cast<int>(loc)] > 600) {
			closedReported[static_cast<int>(loc)] = ticks;
			TraceFmt("bot: the %s on the hero is unique, slot %d stays closed for upgrades", std::string(worn.getName()).c_str(), static_cast<int>(loc));
		}
		return false;
	}
	// A weapon can also move the other hand's piece (two-handers free the off-hand), so the
	// hand a unique fills stays closed even when the candidate would land in the other slot.
	if (candidate._iClass == ICLASS_WEAPON
	    && (player.InvBody[INVLOC_HAND_LEFT]._iMagical == ITEM_QUALITY_UNIQUE
	        || player.InvBody[INVLOC_HAND_RIGHT]._iMagical == ITEM_QUALITY_UNIQUE))
		return false;
	const int candidateScore = GearScore(player, candidate);
	const int wornScore = WornScoreFor(player, candidate);
	if (!worn.isEmpty() && wornScore >= candidateScore)
		return false;
	// A Rogue keeps the bow: a melee weapon never replaces it, whatever its score.
	if (player._pClass == HeroClass::Rogue && (loc == INVLOC_HAND_LEFT || loc == INVLOC_HAND_RIGHT)
	    && worn._itype == ItemType::Bow && candidate._itype != ItemType::Bow)
		return false;
	const int newType = static_cast<int>(candidate._itype);
	const int newValue = candidate._iIvalue;
	const int oldValue = worn.isEmpty() ? 0 : worn._iIvalue;
	const StringOrView newNameHolder = candidate.getName(); // owns the name while it is copied below
	const std::string newName(newNameHolder.str().data(), newNameHolder.str().size());
	const bool notableGear = candidate._iMagical != ITEM_QUALITY_NORMAL;
	Item replaced;
	if (!worn.isEmpty()) {
		if (CanFitItemInInventory(player, worn)) {
			replaced = player.InvBody[loc].pop();
		} else {
			// The pack has no room for the piece coming off. It is strictly worse than the one
			// going on (checked above), so it is dropped rather than keeping a better weapon in
			// the pack for ever: that was the full pack no counter could empty.
			player.InvBody[loc].clear();
			TraceFmt("bot: the pack is full, the worse worn piece (value %d) is dropped", oldValue);
		}
	}
	if (!AutoEquip(player, candidate, true, false)) {
		if (!replaced.isEmpty())
			player.InvBody[loc] = replaced;
		return false;
	}
	player.RemoveInvItem(slot);
	if (!replaced.isEmpty()) {
		AutoPlaceItemInInventory(player, replaced);
		// The piece that came off is ordinary loot now: the next town trip must sell it.
		gearSaleWanted = true;
		TraceFmt("bot: the replaced piece (value %d) goes to the pack for sale", oldValue);
	}
	TraceFmt("bot: wearing item (type %d, value %d) instead of the worn piece (value %d)", newType, newValue, oldValue);
	if (notableGear)
		NoteMoment(std::string("Equipped ") + newName, UiFlags::ColorUiGold);
	return true;
}

/** @brief Raise one attribute by a point, unless the class limit is already reached. */
bool RaiseAttribute(Player &player, CharacterAttribute attribute)
{
	if (player.GetBaseAttributeValue(attribute) >= player.GetMaximumAttributeValue(attribute))
		return false;
	switch (attribute) {
	case CharacterAttribute::Strength:
		ModifyPlrStr(player, 1);
		break;
	case CharacterAttribute::Magic:
		ModifyPlrMag(player, 1);
		break;
	case CharacterAttribute::Dexterity:
		ModifyPlrDex(player, 1);
		break;
	case CharacterAttribute::Vitality:
		ModifyPlrVit(player, 1);
		break;
	}
	player._pStatPts--;
	return true;
}

/**
 * @brief Spend the stat points a level-up granted.
 *
 * A level-up only adds five points to `_pStatPts`; the character sheet is what spends them,
 * and the bot never opened it. The hero therefore stayed at starting strength for the whole
 * run while the monsters kept growing. Points go first into the requirement of the best
 * upgrade waiting in the pack (so the better weapon/armour becomes usable), and the rest
 * follows the class build. At most five points a tick, so a backlog is spread out.
 */
void SpendStatPoints(Player &player)
{
	if (player._pStatPts <= 0)
		return;
	// The most valuable pack item that only its requirements keep out of reach.
	int wantSlot = -1;
	int wantGain = 0;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || !item.isEquipment() || player.CanUseItem(item))
			continue;
		if (item._iMagical == ITEM_QUALITY_UNIQUE)
			continue;               // a unique is not the pack upgrade these points are for
		const int worn = WornValueFor(player, item);
		if (worn < 0)
			continue;
		const int gain = item._iIvalue - worn;
		if (gain > wantGain) {
			wantGain = gain;
			wantSlot = i;
		}
	}
	const std::array<CharacterAttribute, 5> plan = StatPlanFor(player._pClass);
	int planIndex = 0;
	int spent = 0;
	while (player._pStatPts > 0 && spent < 5) {
		bool raised = false;
		if (wantSlot >= 0) {
			const Item &wanting = player.InvList[wantSlot];
			const std::array<CharacterAttribute, 3> attrs { CharacterAttribute::Strength, CharacterAttribute::Magic, CharacterAttribute::Dexterity };
			const std::array<int, 3> gaps {
				wanting._iMinStr - player._pStrength,
				wanting._iMinMag - player._pMagic,
				wanting._iMinDex - player._pDexterity,
			};
			int pick = -1;
			for (int k = 0; k < 3; k++) {
				if (gaps[k] <= 0)
					continue;
				if (pick < 0 || gaps[k] > gaps[pick])
					pick = k;
			}
			if (pick >= 0)
				raised = RaiseAttribute(player, attrs[pick]);
			if (raised && player.CanUseItem(player.InvList[wantSlot]))
				wantSlot = -1;              // unlocked: the rest follows the class plan
			else if (!raised)
				wantSlot = -1;              // capped: stop chasing this item
		}
		if (!raised) {
			while (planIndex < static_cast<int>(plan.size())) {
				if (RaiseAttribute(player, plan[planIndex++])) {
					raised = true;
					break;
				}
			}
		}
		if (!raised)
			break;                          // every attribute has reached its class limit
		spent++;
	}
	if (spent > 0) {
		TraceFmt("bot: spent %d stat point(s) - str=%d mag=%d dex=%d vit=%d, %d left",
		    spent, player._pStrength, player._pMagic, player._pDexterity, player._pVitality, player._pStatPts);
	}
}

/**
 * @brief Move potions from the pack onto the belt.
 *
 * Shops put a bought potion in the pack, exactly like a player's click does; a human then
 * drags it to the belt. The bot never did, so it bought potions and went down with an empty
 * belt - the trace showed "bought 2" and `pots=0` in the same visit, and the hero then died
 * without a single sip. This is the missing drag.
 */
void StockBelt(Player &player)
{
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || !CanBePlacedOnBelt(player, item))
			continue;
		const bool manaFlask = UsesManaPotions(player) && (item._iMiscId == IMISC_MANA || item._iMiscId == IMISC_FULLMANA);
		const bool healFlask = UsesHealthPotions(player) && (item._iMiscId == IMISC_HEAL || item._iMiscId == IMISC_FULLHEAL);
		// Rejuvenation flasks go up regardless: they restore life and mana together, so even a
		// shielded mage (no healing flasks stocked) wants one on the belt for a dry pool.
		const bool rejuvFlask = item._iMiscId == IMISC_REJUV || item._iMiscId == IMISC_FULLREJUV;
		if (!healFlask && !rejuvFlask && !manaFlask)
			continue;
		if (!AutoPlaceItemInBelt(player, item, true))
			continue;
		player.RemoveInvItem(i);
		usefulActions++;
		TraceFmt("bot: moved a potion from the pack to the belt (%d on the belt)", CountBeltPotions(player));
	}
}

/**
 * @brief True when the hero drinks mana flasks: whoever actually casts in combat.
 *
 * Combat casts class-blind (MageReady in combat.cpp): any hero with an attack spell and
 * no bow in hand spends mana and drinks below BotManaPercent, so town must not sell the
 * flasks he fights with. The bow still vetoes - an archer looses arrows and never casts,
 * so her flasks are gold. A Sorcerer pays for Mana Shield out of the same pool, so a
 * shield alone is reason enough to carry them even with a bow in hand.
 */
bool UsesManaPotions(const Player &player)
{
	if (!HasBow(player) && KnowsAttackSpell(player))
		return true;
	// A mage between shots still pays for the shield out of the same pool.
	return player._pClass == HeroClass::Sorcerer && player.GetSpellLevel(SpellID::ManaShield) > 0;
}

/**
 * @brief True when the hero drinks healing flasks.
 *
 * A mage behind Mana Shield takes his damage out of mana, not life: healing flasks are dead
 * weight for him and the cells they hold buy mana instead. Until the shield is learned the
 * mage still needs them - the ban goes with the shield, not with the class. The shield is
 * cast unconditionally in the dungeon (tick.cpp), so this promise always holds.
 */
bool UsesHealthPotions(const Player &player)
{
	if (player._pClass == HeroClass::Sorcerer && player.GetSpellLevel(SpellID::ManaShield) > 0)
		return false;
	return true;
}

/** @brief Mana and full-mana flasks in the pack and on the belt together. */
int CountManaPotions(const Player &player)
{
	int count = 0;
	for (int slot = 0; slot < player._pNumInv; slot++) {
		const Item &item = player.InvList[slot];
		if (!item.isEmpty() && (item._iMiscId == IMISC_MANA || item._iMiscId == IMISC_FULLMANA))
			count++;
	}
	for (int slot = 0; slot < MaxBeltItems; slot++) {
		const Item &item = player.SpdList[slot];
		// A drunk flask leaves a husk behind (clear() keeps the misc id): counting it would
		// report a stocked belt forever and keep a dry mage in the fight with nothing to drink.
		if (!item.isEmpty() && (item._iMiscId == IMISC_MANA || item._iMiscId == IMISC_FULLMANA))
			count++;
	}
	return count;
}

/** @brief Drink a mana flask: the belt first, the pack as the fallback. */
bool DrinkManaPotion(Player &player)
{
	auto tryDrink = [&player]() {
		for (int slot = 0; slot < MaxBeltItems; slot++) {
			Item &item = player.SpdList[slot];
			if (item._iMiscId != IMISC_MANA && item._iMiscId != IMISC_FULLMANA)
				continue;
			if (!player.CanUseItem(item))
				continue;
			const int before = player._pMana;
			UseItem(player, item._iMiscId, item._iSpell, slot + INVITEM_BELT_FIRST);
			player.RemoveSpdBarItem(slot);
			TraceFmt("bot: drank a mana flask, mana %d -> %d of %d", before, player._pMana, player._pMaxMana);
			return true;
		}
		for (int slot = 0; slot < player._pNumInv; slot++) {
			Item &item = player.InvList[slot];
			if (item._iMiscId != IMISC_MANA && item._iMiscId != IMISC_FULLMANA)
				continue;
			if (!player.CanUseItem(item))
				continue;
			const int before = player._pMana;
			UseItem(player, item._iMiscId, item._iSpell, slot + INVITEM_INV_FIRST);
			player.RemoveInvItem(slot);
			TraceFmt("bot: drank a mana flask from the pack, mana %d -> %d of %d", before, player._pMana, player._pMaxMana);
			return true;
		}
		return false;
	};
	if (tryDrink())
		return true;
	// The belt is the quick shelf: a pack flask reaches it the same way a bought one does.
	StockBelt(player);
	return tryDrink();
}

/** @brief Wear every pack item that beats what is on the hero, one swap per pass. */
void WearBestGear(Player &player)
{
	if (ActiveStore != TalkID::None)
		return;                         // the counter's list is built from the pack: do not reshuffle it
	if (player._pmode > PM_WALK_SIDEWAYS)
		return;                         // mid-swing or mid-cast: the engine refuses to equip
	for (int pass = 0; pass < 4; pass++) {
		int bestSlot = -1;
		int bestGain = 0;
		for (int i = 0; i < player._pNumInv; i++) {
			const Item &item = player.InvList[i];
			if (!item.isEquipment() || !item._iStatFlag)
				continue;
			if (item._iMagical == ITEM_QUALITY_UNIQUE) {
				static int uniqueReportedTick = -1000;
				if (ticks - uniqueReportedTick > 600) {
					uniqueReportedTick = ticks;
					TraceFmt("bot: unique %s keeps pack slot %d, not worn", std::string(item.getName()).c_str(), i);
				}
				continue;       // a unique is stashed, not worn: its slot is not an upgrade slot
			}
			// Price is not quality. The old test kept whatever cost more on the hero, so a
			// plain sword with more damage than an expensive magic one stayed in the pack for
			// ever and the hero fought with the weaker piece. Compare the gear score instead:
			// the same number the smith's shelf and the junk filter are judged by.
			if (WornValueFor(player, item) < 0)
				continue;               // no slot on the doll it could take
			const int gain = GearScore(player, item) - WornScoreFor(player, item);
			if (gain > bestGain) {
				bestGain = gain;
				bestSlot = i;
			}
		}
		if (bestSlot < 0)
			break;
		if (!WearIfBetter(player, bestSlot))
			break;
	}
}

/** @brief Inventory/belt slot of the first scroll of @p spell the hero can use, 0 when none. */
int8_t FindScrollSlot(const Player &player, SpellID spell)
{
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (!item.isEmpty() && item.isScrollOf(spell) && player.CanUseItem(item))
			return static_cast<int8_t>(i + INVITEM_INV_FIRST);
	}
	for (int i = 0; i <= INVITEM_BELT_LAST - INVITEM_BELT_FIRST; i++) {
		const Item &item = player.SpdList[i];
		if (!item.isEmpty() && item.isScrollOf(spell) && player.CanUseItem(item))
			return static_cast<int8_t>(i + INVITEM_BELT_FIRST);
	}
	return 0;
}

/** @brief Attributes a class raises on level-up, one entry per stat point. */
std::array<CharacterAttribute, 5> StatPlanFor(HeroClass heroClass)
{
	switch (heroClass) {
	case HeroClass::Warrior:
		return { CharacterAttribute::Strength, CharacterAttribute::Strength, CharacterAttribute::Vitality, CharacterAttribute::Vitality, CharacterAttribute::Dexterity };
	case HeroClass::Rogue:
		return { CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Strength, CharacterAttribute::Vitality };
	case HeroClass::Sorcerer:
		return { CharacterAttribute::Magic, CharacterAttribute::Magic, CharacterAttribute::Magic, CharacterAttribute::Vitality, CharacterAttribute::Vitality };
	case HeroClass::Monk:
		return { CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Vitality, CharacterAttribute::Vitality };
	case HeroClass::Bard:
		return { CharacterAttribute::Dexterity, CharacterAttribute::Dexterity, CharacterAttribute::Magic, CharacterAttribute::Vitality, CharacterAttribute::Strength };
	case HeroClass::Barbarian:
		return { CharacterAttribute::Strength, CharacterAttribute::Strength, CharacterAttribute::Strength, CharacterAttribute::Vitality, CharacterAttribute::Vitality };
	}
	return { CharacterAttribute::Strength, CharacterAttribute::Vitality, CharacterAttribute::Dexterity, CharacterAttribute::Vitality, CharacterAttribute::Magic };
}

bool BeltHasRoom(const Player &player)
{
	for (int i = 0; i <= INVITEM_BELT_LAST - INVITEM_BELT_FIRST; i++) {
		if (player.SpdList[i].isEmpty())
			return true;
	}
	return false;
}

/**
 * @brief Drop healing flasks the pack does not need, so a stale hoard stops clogging it.
 *
 * Adria does not buy potions and the belt holds eight; everything beyond a small pack reserve
 * is dropped in town, where the hero stands.
 */
bool DropSurplusPotions(Player &player)
{
	if (PackPotionCount(player) <= 3)
		return false;
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		const Item &item = player.InvList[i];
		if (item.isEmpty() || (item._iMiscId != IMISC_HEAL && item._iMiscId != IMISC_FULLHEAL))
			continue;
		if (InvDropItem(player, i + INVITEM_INV_FIRST)) {
			TraceFmt("bot: dropped a surplus healing potion (%d left in the pack)", PackPotionCount(player));
			return true;
		}
		// No free tile beside the hero (a crowded town corner): the flask is surplus either way.
		player.RemoveInvItem(i);
		TraceFmt("bot: discarded a surplus healing potion (%d left in the pack)", PackPotionCount(player));
		return true;
	}
	return false;
}

} // namespace devilution::bot
