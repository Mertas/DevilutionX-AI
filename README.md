# DevilutionX-bot

An autoplay bot for **Diablo** and **Hellfire**, built into the engine of [DevilutionX](https://github.com/diasurgical/devilutionX).

The bot is plain C++ living in `Source/bot/` (~17k lines). It reads the game state directly and issues the same orders a player does — step, attack, open a door, use an item, talk to a towner — so there is no screen scraping, no synthetic input, no external process and no model to train. Point it at a hero and it plays: fights, loots, identifies, shops, repairs, stashes gold, runs quests, and when it dies it starts a fresh world with the same character.

This repository is a fork of [rouming/DevilutionX-AI](https://github.com/rouming/DevilutionX-AI). The parent adds a Python RL environment; the 260 commits on top of it are the in-engine bot described here. The `ai/` directory is upstream's and is not needed to run the bot.

## What it does

- **Town.** Identifies at Cain, sells, repairs and buys at Griswold, heals and stocks potions at Pepin, buys scrolls and books at Adria, keeps gold in the stash and takes it back out when shopping, and hands in quest items (Ogden's Sign, the Magic Rock, the Anvil of Fury, the Black Mushroom, the Fungal Tome, the Demon Brain).
- **Every floor.** Explores with a room graph and floor memory, opens doors, breaks barrels, bookcases and other containers, opens chests and sarcophagi, picks up loot by value, and clears until the floor is empty. Quest objects and monsters are handled too — Snotspill's gate, Gharbad, Zhar the Mad, the Books of the Blind and of Blood, the Steel Tome, the Hellforge. Floor state is rebuilt on every visit, so leaving and coming back does not confuse it.
- **Combat.** Class-aware (Warrior, Rogue, Sorcerer, Monk, Bard, Barbarian): melee or ranged, weapon-vs-spell choice per target, retreat steps, belt-based healing, mana management.
- **Equipment and items.** Scores drops and shop stock, wears upgrades, stocks the belt, reads spell books, spends stat points, drops surplus before going down.
- **Town errands.** When the pack is full or supplies run low, the bot goes through its own town portal, does the rounds, and comes back to the deepest floor reached.
- **Death is not the end.** On death the bot answers the hero dialog and starts a fresh Normal world with the *same* saved hero — level, gear and gold survive — then walks back down. See [docs/bot-death-restart.md](docs/bot-death-restart.md).
- **Memory between runs.** For every dungeon level the bot keeps three strategy arms and a reward score (experience, gold, deaths) in `bot-memory.txt`; an arm is chosen per floor and scored at each town visit. The file is checkpointed on every descent.
- **Arena.** `Arena` in the main menu (or `DEVX_ARENA=1`): every floor is one large open hall, 15 halls per difficulty, a cleared hall stays cleared for good, and a town portal leads back to the same hall. A repeatable benchmark for combat and item drops.

## In-game UI

- **Floor HUD** (top-right): monsters still breathing, loot piles queued, untouched containers, barrels, bookcases and sarcophagi; the current phase and how long the floor has been in it; the run's totals; the quest list of the level.
- **Two buttons on the floor HUD** — *next level* and *to town*: manual orders the bot obeys when it would otherwise keep clearing. Clicking again clears the order.
- **Event log**: click the bot status field in the main panel. It has *Start bot* / *Stop bot* and a *Copy* button that copies the diagnostics dump for a bug report.
- **Bot settings in a running game**: ESC → *Options* → *Bot Settings* retunes the bot on the fly — auto-play on/off, the HP% at which it drinks healing potions, the mana% at which a dry caster drinks, healing-potion stock, target dungeon level, combat chase range, and whether it picks up loot, opens containers and buys upgrades. Changes apply from the next decision, no restart or reload. The full list (plus mana stock, gold reserve, upgrade margin, minimum junk value and stash use) is in the main menu under *Settings* → *Gameplay*, in the `Bot ...` entries, and is persisted in the ini like every other option.

## Watching the bot: the supervisor game

The bot feeds a small game for the human watching it. Everything the hero does pays
**essence** into the supervisor's purse (the run block counts it): per kill - more as the
floors descend - plus streak bonuses, clean-floor bonuses, and payoffs for banishing
uniques and slaying story bosses. The purse is spent on three bargains, buttons above the
order buttons in the bottom right:

- **wrath** - the supervisor calls the Apocalypse down: explosions rain on every
  monster near the hero, scaled by hero level, depth and standing.
- **gamble** - stake 100 essence on fate's coin: a 45% toss pays back 250,
  otherwise the stake is lost. No monsters involved - just nerve.
- **wind** - a second wind: the next death raises the hero where he fell instead of
  loading the save. Click again to stand it down for a refund.

The first time the hero wounds a unique monster, the supervisor automatically bets
200 essence on the fight: winning pays triple, losing it (or the boss outliving the
fight) loses the stake. Dying costs 100 essence and breaks the kill streak. The hero
also comments on the fight - streaks, bets, clean floors - in his own voice.

## Build and run

Build the project like DevilutionX itself — see [docs/building.md](docs/building.md). For example, on Windows with MSVC:

```
cmake -S. -Bbuild
cmake --build build --config RelWithDebInfo --parallel
```

You still need the data files of Diablo or Hellfire, as with upstream DevilutionX; none are shipped here.

**Normal mode** — the bot plays a saved hero in the real game:

```
DEVX_BOT=normal ./devilutionx
```

On Windows use `set DEVX_BOT=normal` before the command; the binary is `build/RelWithDebInfo/devilutionx.exe`. The hero slot is the one last selected in the menu (`LastSinglePlayerHero` in the ini); `DEVX_BOT_HERO=3` picks another. If the slot is empty, a fresh level-1 Sorcerer is created so that the spell branches have something to train. The bot heads for dungeon level 16 by default and stops descending when it gets there. In Hellfire, raise Bot Target Level to 21-24 to run the Nest and Crypt quests (Farmer's Orchard, Grave Matters, the Defiler, the Cornerstone and Na-Krul); the target is clamped to 16 in plain Diablo, and a restored save deeper than the target resumes at the saved depth.

**Demo mode** — a fresh world starting at a dungeon level, no town, the dungeon starts over after the last floor:

```
DEVX_BOT=1 ./devilutionx
DEVX_BOT=8 ./devilutionx
```

## Environment variables

| Variable | Meaning |
|---|---|
| `DEVX_BOT=normal` | Real game mode: saved hero, town trips, death restart |
| `DEVX_BOT=<1..16>` | Demo mode: fresh world from that dungeon level, endless |
| `DEVX_BOT_TRACE=<path>` | Append bot trace lines to a file |
| `DEVX_BOT_HERO=<slot>` | Hero slot for normal mode (default: the ini's last-selected slot) |
| `DEVX_BOT_GOAL=<1..16>` | Seeds *Bot: target dungeon level* once at startup (default 16); the ESC slider / Settings entry overrides it from then on |
| `DEVX_BOT_MAXLVL=<n>` | Last dungeon level before demo mode wraps to 1 |
| `DEVX_BOT_MEMORY=<path>` | Strategy memory file (default `bot-memory.txt`) |
| `DEVX_BOT_MAP=<path>` | Dump the automap every 600 ticks |
| `DEVX_ARENA=1` | Start an Arena hall instead of the menu |
| `DEVX_BOT_PANEL=1` | Simulate the panel's *Start bot* click at startup |
| `DEVX_BOT_TESTDIFF=normal\|nightmare\|hell` | Force the difficulty for that run |
| `DEVX_SKIP_ASSET_CHECK=1` | Start even when `devilutionx.mpq` / `fonts.mpq` are outdated |
| `DEVX_TICKS_PER_FRAME=<n>` | Run N game ticks per rendered frame (fast-forward) |
| `DEVX_PRESENT_EVERY=<n>` | Draw only every Nth frame |
| `DEVX_PROF=1` | Report wall time spent in drawing |

There is also a family of `DEVX_BOT_TEST*`, `DEVX_BOT_QUICK`, `DEVX_GIVE_*`, `DEVX_STASH_*` and `DEVX_FILL_TRACE` hooks used while developing. `grep -rhoE 'DEVX_[A-Z0-9_]+' Source/ | sort -u` lists every one of them in the current checkout.

## Where things are

| Path | Contents |
|---|---|
| `Source/bot/tick.cpp` | One decision per tick — the pipeline that runs the bot |
| `Source/bot/move.cpp`, `nav.h` | Movement orders and pathfinding |
| `Source/bot/combat.cpp`, `monsters.cpp` | Target choice, attacks, fight bookkeeping |
| `Source/bot/explore.cpp`, `rooms.cpp`, `doors.cpp`, `objects.cpp`, `level.cpp` | Floor memory, room graph, doors, containers, level hooks |
| `Source/bot/loot.cpp`, `pickup.cpp`, `items.cpp`, `gear.h` | Loot pricing, pick-up queue, equipment decisions |
| `Source/bot/town.cpp`, `shops.cpp`, `stash.cpp` | Town loop, vendor visits, stash errands |
| `Source/bot/strategy.cpp`, `state.cpp` | Strategy memory and shared state |
| `Source/bot/settings.cpp` | Fine-grained bot tunables: live getters over the Gameplay `Bot ...` options (ESC Bot Settings + Settings → Gameplay), env seeding |
| `Source/bot/hud.cpp`, `log.cpp`, `logpanel.cpp` | Floor HUD, event log, log panel |
| `Source/bot/watchdog.cpp` | Stuck detection and per-tick upkeep |
| `Source/bot/trace.cpp`, `diag.cpp` | Trace file and diagnostics dump |
| `Source/bot.cpp` | Entry points from the engine and mode resolution |
| `Source/bot/README.md` | Module notes and conventions |
| `docs/bot-death-restart.md` | What happens when the hero dies |
| `AGENTS.md` | Working agreement for automated agents developing the bot |
| `tools/unique-editor/` | Editor for unique item stats and the `catalog.json` generator |

## License

Same terms as DevilutionX — see [LICENSE.md](LICENSE.md) (Sustainable Use License). Diablo and Hellfire data files are not included.
