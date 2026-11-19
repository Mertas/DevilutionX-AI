#include "bot.h"
#include "bot/tick.h"
#include "bot/trace.h"
#include "bot/watchdog.h"
#include "bot/loot.h"
#include "bot/combat.h"
#include "bot/diag.h"
#include "bot/doors.h"
#include "bot/explore.h"
#include "bot/monsters.h"
#include "bot/items.h"
#include "bot/level.h"
#include "bot/move.h"
#include "bot/objects.h"
#include "bot/pickup.h"
#include "bot/state.h"
#include "bot/gear.h"
#include "bot/nav.h"
#include "bot/shops.h"
#include "bot/stash.h"
#include "bot/town.h"
#include "bot/strategy.h"

#include <SDL.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include "automap.h"
#include "diablo.h"
#include "engine/direction.hpp"
#include "engine/path.h"
#include "engine/point.hpp"
#include "engine/random.hpp"
#include "gamemenu.h"
#include "menu.h"
#include "inv.h"
#include "itemdat.h"
#include "items.h"
#include "levels/gendung.h"
#include "levels/trigs.h"
#include "loadsave.h"
#include "missiles.h"
#include "monster.h"
#include "objects.h"
#include "pfile.h"
#include "player.h"
#include "portal.h"
#include "qol/stash.h"
#include "quests.h"
#include "spelldat.h"
#include "stores.h"
#include "towners.h"
#include "utils/log.hpp"

// =============================================================================
// Contents (search for the "=====" banners)
//
//   signals and tracing ..... IsEnabled, Trace, TraceFmt, NoteOrder
//   exploration ............. seen/visited/blocked maps and the frontier search
//   movement ................ steps, doors, barrels, wall following, path finding
//   objects and loot ........ what is worth opening, smashing or picking up
//   auto-play aids .......... potions, scrolls, books, gear, stats, stash
//   strategy learning ....... the per-level strategy weights the bot keeps between runs
//   town .................... the spending order, the shop state machine
//   level transitions ....... stairs, descents, town trips, the checkpoint saves
//   diagnostics ............. trace lines and the automap dump
//   tick .................... the per-tick pipeline and its phases
// =============================================================================

namespace devilution {

// The shops wrap StoreAutoPlace/PlayerCanAfford in an anonymous namespace (stores.cpp:54-2089),
// so they have no external linkage and cannot be called from the bot. Trade straight against
// the vendors' tables and ask the inventory layer itself instead: CanFitItemInInventory before
// a purchase, AutoPlaceItemInInventory to land the item, gold compared by hand.

namespace {



/** @brief Defined below; declared early so the exploration search can skip stairs. */

/** @brief How far the bot is willing to walk to reach a monster. */

/** @brief A monster this close breaks whatever route the hero is walking. */

/** @brief Ticks without movement before the current target is considered blocked. */

/**
 * @brief Fallback: leave a level the bot has been unable to finish for this long.
 *
 * Only a last resort now that the stairs wait for a swept floor. At the K=1 pace (~100
 * ticks/s) this is about five minutes, enough for a full sweep plus the fights on the way;
 * the old seventy-two seconds cut most floors in half.
 */

/** @brief Deepest Diablo level; below it the bot keeps going down, at it the dungeon wraps. */
/** @brief Depth this run is aiming for: normal mode stops here, goes home and idles. */
/** @brief Set once the target depth has been reached, so the bot does not dive past it. */

/** @brief Ticks in one learning epoch: the strategy picked for the epoch is scored at its end. */

/** @brief Strategies the bot learns between: hunt, explore, rush the stairs. */

/** @brief Percent of epochs spent on a random strategy instead of the best known one. */
constexpr int ExplorePercent = 20;

/**
 * @brief Direction -> walkpath code.
 *
 * Player::walkpath stores the WALK_* codes from player.h, which are ordered
 * differently from Direction, so the two cannot be cast into each other.
 */


/** @brief Hero level last seen, so a level-up is noticed and reported. */

/// Floor whose cleared sweep already earned a walk to town.
/** @brief Hero level last seen, so a level-up is noticed and reported. */


/** @brief Tick the descent was first blocked by nearby monsters (-1 = not blocked). */
/** @brief Tick the floor first counted as swept (no frontier, no loot left), -1 if not. */
/** @brief Chase-progress bookkeeping: the chased monster, its best distance, and when that improved. */
/** @brief How long a chase may fail to close before the monster is left alone for a while. */
/**
 * @brief "Not getting anywhere" watchdog.
 *
 * Coverage, blows landed and useful actions are the three ways progress shows on a floor.
 * When none of them moves for a while and the hero has not left a small area, the spot is a
 * trap - a monster that cannot be closed with, a corner the planner cannot leave, a doorway
 * dance - and waiting for the floor timer just circles for twenty minutes. The trap is broken
 * by ignoring every nearby monster and crawling out along a wall.
 */
/** @brief Air-swing watchdog window: the miss counter and when the window opened. */
/**
 * @brief Direction the hero actually moved last tick, and the monster that walk served.
 *
 * Two routes of equal length round a wall flip their first step every time the hero
 * changes tile: the plan is rebuilt from the new tile, the tie breaks the other way, and
 * the hero paces between two tiles in front of a door while every progress counter says
 * she is walking. Re-issuing the step she already took breaks that loop.
 */
/**
 * @brief Last few tiles the hero entered, and how often that was a two-tile ping-pong.
 *
 * The bot used to pace A -> B -> A -> B in a doorway while every progress counter looked
 * healthy: the route was re-planned from the new tile, the tie broke the other way, and the
 * hero stepped back. Spotting that pattern early is cheaper than the 40-visit circling
 * counter, which only fires after the floor has been circled for a long time.
 */

/** @brief How long one wall-follow run lasts before the trail is forgotten. */
/** @brief Tiles one wall-follow run remembers before it starts over. */
/** @brief Heading of the current wall-follow crawl, the tiles it walked, and when to reset. */
/** @brief What the bot last ordered, so a trace slice shows the goal, not just the walk. */
/** @brief Human-readable reason for the current order (stairs, goal reached, errand...). */
/**
 * @brief Tile the hero keeps trying to leave while the walk animation runs, and for how long.
 *
 * A step refused by something that moved onto the next tile leaves the hero repeating the
 * walk animation without ever changing tiles. The bot's own stall counter only advances
 * when it orders a move this tick, and the chase branch returns before that while a monster
 * is in sight, so this counter is the one that notices the frozen walk.
 */
/** @brief Heartbeat at which a level change was first seen pending (0 = none). */
/**
 * @brief Swings that actually drained the monster they were aimed at.
 *
 * "The hero hits into nowhere" is measurable: remember the target's hit points when
 * the swing is ordered and look again a few ticks later. If the number never moved, the
 * blow went into empty floor: the monster had already stepped off the facing tile.
 */
/** @brief How often each tile was entered on the current floor, to notice circling. */
/**
 * @brief Pending floor change, carried out on foot.
 *
 * The bot does not call StartNewLvl() to travel any more: an order marks the goal,
 * Tick() walks the hero to the staircase and the engine fires its own trigger.
 */
/**
 * @brief The frontier tile the crawl is currently heading for.
 *
 * Picking the nearest unvisited tile on every single tick looked like random
 * walking: the nearest tile changes with each step, so the hero turned back
 * halfway through a room and crossed ground it had already covered. One goal is
 * held until it is reached, and only then is the next nearest frontier taken.
 */
/** Loot that cannot be reached (behind a wall, under a counter) must not freeze the bot. */
/**
 * @brief Tile of the pile the bot gave up on.
 *
 * Item slots are recycled the moment a pile is taken, so an index alone can point at a
 * different item a tick later. The position keeps the "leave this pile alone" decision
 * attached to the pile itself.
 */
/**
 * @brief Ticks during which no pickup is attempted because the pack cannot take one.
 *
 * A pile the pack has no room for stays on the floor, and a per-pile ignore was not enough:
 * with two such piles on one floor the bot forgot the first when it gave up on the second
 * and re-tried them in a loop ("no room in the pack" twice a second). The condition is the
 * pack, not the pile, so the whole pickup step waits.
 */
/** @brief True while loot is being left behind for lack of pack space: earns a town trip. */
/** Door that keeps being operated without opening, and the tile to avoid for a while. */
/** Container the bot could not reach, and how long to leave it alone. */
/** @brief Same object operated repeatedly without it reacting (a rack/body with no handler). */
/** @brief Deaths survived in this run (the endless bot gets back up and keeps going). */
/** @brief Full descents from level 16 back to level 1. */
/** @brief Set once the demo summary is written; the bot stops touching the player. */
/** Number of ticks a pending action has stayed unresolved without moving the player. */
/** @brief Animation the engine never finishes (stalled chop, walk into a corner), and for how long. */
/** @brief Adjacent monster whose attacks never land, and the hit points the fight started with. */
/** Ticks of standing still inside one animation before the bot breaks it off. */
/** Ticks of hammering one adjacent monster without a single hit point lost. */
/**
 * @brief Ticks without any experience before the floor is written off.
 *
 * Experience only comes from kills: a couple of minutes of a flat counter is the loop the
 * player sees (circling, fighting nothing that dies, a stuck shop errand). At the bot's pace
 * this is roughly two minutes.
 */

// ===== Strategy learning =====
/** @brief Tiles the bot has already walked over on the current level. */

// ===== Exploration =====



/**
 * @brief Frontier the bot has already failed to route to on this floor.
 *
 * Without this the nearest unvisited tile keeps being the same unreachable pocket
 * (a sealed room, a door with no key): every tick the search hands it out again,
 * the route fails again and the hero wanders off in a new direction. Marking the
 * failure keeps the floor crawl moving forward.
 */




/**
 * @brief Nearest tile the bot has never walked on, found by breadth-first search.
 *
 * "Prefer an unvisited neighbour" alone got stuck pacing between two tiles once
 * every neighbour had been marked. A breadth-first search over walkable tiles
 * always heads for the closest frontier, so exploration cannot loop in place.
 * The frontier tile itself is returned so the engine pathfinder can take the
 * whole route in one go instead of one hand-checked step per tick.
 */
/** @brief True when the tile may be entered only after a barrel/urn/pod is smashed. */


// ===== Signals and tracing =====

// ===== Movement =====




/**
 * @brief Door state value used by the engine (objects.cpp DOOR_CLOSED).
 *
 * A door's _oSolidFlag never changes: every door is "solid" in the object table even
 * while it stands open. The state lives in _oVar4, and only a closed door is worth an
 * operate order. Pressing "operate" on an open door closes it again, which is how the
 * bot ended up toggling a doorway shut against a monster and then reporting that the
 * door would not open.
 */

/** @brief The index of the shut door on @p position, -1 when there is none. */
// ===== Objects and doors =====







/** @brief Door operated a moment ago: operating it again would close it. */
/** @brief Tile of that door: the hero walks into it instead of re-planning around it. */

















/**
 * @brief Build the whole route and hand it to the walk code.
 *
 * The engine pathfinder treats a closed door as open floor (PosOkPlayer knows walls,
 * monsters and players, but not objects), so the route is cut at the first door and
 * the bot operates that door instead of bumping into it.
 */
// ===== Routing and path finding =====






/** @brief Walk up to a chest or a sarcophagus and open it, like a player clicking on it. */

/** @brief Monsters that are a threat right now: awake and hunting, or close enough to bite. */

// ===== Combat helpers =====



/**
 * @brief Write the explored minimap as ASCII, for debugging navigation.
 *
 * Uses the engine's own automap exploration grid (AutomapView, which is what the player sees
 * on the minimap), so the dump shows exactly what the "opened" part of the level is. Markers:
 * @ player, M monster, C container, B breakable, D closed door, S stairs down, U stairs up,
 * $ item, # wall, '.' explored floor, ' ' never seen.
 *
 * Enabled with DEVX_BOT_MAP=<path>; rewritten every 600 ticks.
 */
// ===== Diagnostics =====



// ===== Normal mode: a real game with saves, town trips and shops =====

/** @brief Longest town visit; a shop with nothing to offer releases the bot even if it stayed quiet. */
/** @brief Scrolls of town portal the bot keeps in stock for the trip home. */
/** @brief Gold the bot refuses to spend, so a bad run cannot leave it broke. */
/** @brief Purse level the bot tops back up from the stash before it starts shopping. */
/**
 * @brief Cain's fee for one identification.
 *
 * AddStoreHoldId() prices every entry of his list at 100 gold - worn pieces included - and
 * that price is what he charges. A purse one gold short can identify nothing at all, so the
 * bot has to know the number instead of walking to Cain and meeting "not enough gold".
 */
/** @brief Save slot the launcher copies the dying hero's file to before a new game. */
/** @brief The supervisor's rolling copy of the last good save, used when slot 9 is stripped. */
/** @brief Clean save written while the hero still wears the gear, for the restore path. */
/** @brief Ticks between automatic saves (about a minute of play at 20 fps). */
/** @brief Deaths in a row before the hero drops the save and starts over. */

/** @brief The floor the bot should return to after a town break. */

/**
 * @brief Staircase tiles remembered per dungeon level.
 *
 * Re-entering a floor from town rebuilds it (monsters come back, the bot's coverage map is
 * empty), but the layout comes from the same level seed: the stairs stay exactly where they
 * were. Remembering them lets the bot walk straight back down after a town trip instead of
 * poking at walls and re-sweeping a floor it had already finished.
 */
/** @brief True right after coming back from town: head for the stairs, not for a re-sweep. */
/** @brief Set when the hero actually leaves the dungeon for town (not on the first descent). */
/** @brief Whether the floor was already finished when the town trip started. */
/** @brief Deaths in a row since the last descent. */
/** @brief Level the last death happened on (-1 = none). */
/**
 * @brief Floor the bot farms after two deaths on one level, and the hero level that ends it.
 *
 * The third death on the same checkpoint makes the launcher start a new game, which throws
 * the character away. Farming the floor above (a town round trip respawns it) until a
 * level-up is the cheap way to make the next dive survivable.
 */
/** @brief Consecutive "no progress" breakouts without any gain. */
/** @brief Tick the current town visit started on. */
/** @brief Tick of the last autosave. */


/// Tick of the last belt potion drunk in the field, so the hero does not gulp the whole belt.




/** @brief Write the save file the bot reloads after a death. */

/** @brief True when neither hand holds anything; defined below. */






/**
 * @brief True when the bot should hand the item to the smith instead of carrying it.
 *
 * Quest pieces, potions and scrolls are never sold. Of the rest, the bot keeps what it can
 * use and what beats the piece worn in that slot, and sells everything else - including
 * usable spares. Note that `Item::_iLoc` is the item's kind of equip location (ILOC_ARMOR,
 * ILOC_ONEHAND, ...), not where the item is right now: an earlier version treated it as
 * "already worn" and therefore never offered a single weapon or suit of armour for sale,
 * which is why the pack filled up and the purse stayed empty.
 */
/** @brief Free inventory grid cells; defined below. */

/** @brief Value of the item worn in the slot @p candidate would fill; see below. */


/**
 * @brief True for pack items Adria buys that this hero has no use for.
 *
 * Mana potions are dead weight for a warrior; scrolls other than town portal are not used by
 * the bot (identify is done by Cain, attack scrolls are not its style). They are sold instead
 * of being carried or dropped.
 */
// Defined later in this file; the scroll rules below need them.


/** @brief Free inventory grid cells; defined below. */




/** @brief Frames between two keystrokes: the counter has to appear and scroll like a real one. */





/** @brief Healing potions sitting in the pack; defined below. */












/**
 * @brief Value of the worn piece the candidate would replace.
 *
 * For rings and hands the *weaker* of the two spots is the one an upgrade replaces, so
 * that is the value to beat: a second ring only has to beat the worse ring, not the better.
 * @return -1 when the item has nowhere to go as things stand.
 */








/** @brief True when a vendor rack holds gear that beats what the hero wears and the purse covers it. */


/** @brief Gold kept in the purse; everything above goes to the shared stash. */


/**
 * @brief Move uniques, unreadable books and excess gold into the shared stash.
 *
 * Called while Gillian's storage window is open. Items go through the engine's own
 * AutoPlaceItemInStash() (it finds a free cell on any page); gold is taken out of the purse
 * cells above a working reserve, so the next town trip can still pay for potions and gear.
 */





/** @brief How long one shop visit may take before the bot gives up and walks away. */
/** @brief Pause after a counter was abandoned, so the same visit is not restarted at once. */
/** @brief Ticks before a failed heal trip may be repeated. */
constexpr int RestockGold = 250;        // below this the counters cannot help, so the trip is pointless















/** @brief Walk to the closest item lying on the floor and pick it up.
 *
 * Without this the hero never owns anything to sell, so the whole town economy
 * (potions, upgrades) has no gold behind it.
 */
/** @brief Reach, in tiles, the sweep is willing to walk for loot. */



















/** @brief How long a monster that never actually closes in may hold the stairs. */

/** @brief How long the bot keeps trying to reach the stairs before it forces the level change. */

/** @brief Absolute cap on one walk order, even while progress keeps refreshing the clock. */

/**
 * @brief Carry out a pending floor change on foot.
 *
 * The hero walks to the staircase and steps on it; the engine fires its own level
 * trigger, so the trip is exactly the one a human player makes. Only when the stairs
 * stay unreachable does the bot fall back to the engine call, so it never freezes.
 * @return true while the order is still being carried out.
 */
// ===== Level transitions =====





} // namespace

namespace bot {


























// ===== Tick phases =====





/** @brief First tick of a run: load the learned strategy and write the opening checkpoint. */
















bool IsNormalMode()
{
	return NormalMode();
}

} // namespace bot

} // namespace devilution
