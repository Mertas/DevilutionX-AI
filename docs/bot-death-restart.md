# Bot: death and the restart into a new game

This is the one path that works. It was found the hard way - a dozen attempts failed before it, and
each one looked identical from the outside ("the bot died and nothing happened" / "a level-1 bot
started"). Do not replace it with an in-tick variant.

## What happens on a death

1. The engine calls `StartPlayerKill(Player &, DeathReason)` (`Source/player.cpp`). This is the
   **only** code that is guaranteed to run on a death - see the next section for why.
2. When the dying player is `MyPlayer` and the bot is enabled, that function performs the restart:

   ```cpp
   bot::RequestAutoNewGame();      // the hero dialog will answer itself
   gbRunGameResult = true;         // StartGame()'s do/while repeats
   gamemenu_new_game();            // the engine's "New Game" entry
   return;                         // do not continue the vanilla death handling
   ```

3. `StartGame()`'s loop (`Source/diablo.cpp`) therefore runs `NetInit()` again. Because
   `gbSkipMenu` is false there, `mainmenu_select_hero_dialog()` (`Source/menu.cpp`) is opened.
4. That dialog is answered automatically when `bot::ConsumeAutoNewGame()` is true:

   ```cpp
   pfile_read_player_from_save(gSaveNumber, Players[0]);  // the same character
   Players[0].plrlevel = 0;                              // start in town
   for (bool &visited : Players[0]._pLvlVisited)        // fresh dungeons
       visited = false;
   dlgresult = SELHERO_NEW_DUNGEON;                       // "New Game"
   gameData->nDifficulty = DIFF_NORMAL;                   // Normal
   gbLoadGame = false;                                    // a new world, not a load
   ```

   Then `StartGame()` builds the new world (`InitLevels`, `InitQuests`, ...) around that hero, and
   `bot::ResetRunState()` clears the bot's per-run state (wantTown, orders, chamber visit, death
   counter, room graph).

The result is exactly what a player does by hand: Load Game is not needed because the new game reads
the character straight from the save; the hero keeps level, stats, pack and gold, and starts in town.

## Why it cannot be done from bot::Tick()

- The engine opens its death menu on the death frame. From that moment the game is **paused** and
  `bot::Tick()` is not called at all: the trace simply stops after
  `bot: engine death frame (StartPlayerKill)`, with the process alive and the menu on screen.
- Any death detection / restart watchdog inside the tick is therefore dead code for that run, no
  matter where the check sits (before the pause guard, before every other guard, repeated every N
  ticks).

## What was tried and must not be reintroduced

| Attempt | Symptom |
| --- | --- |
| `gamemenu_load_game()` / `gamemenu_new_game()` from the tick, after detecting death | death menu stays open, nothing happens (the tick is not called) |
| `std::_Exit(11)` on death + `play.cmd` relaunch with `DEVX_NEWGAME_FLAG` / `DEVX_BOT=normal` | either a level-1 stranger or a crash before the first frame |
| `pfile_read_player_from_save()` before `StartGame()` | engine crash (hero swap needs the world, the world needs the hero) |
| building a fresh world with the hero by hand after `StartGame(true, true)` | crash right after `DiabloInit done` |

## Launcher

`play.cmd` is a plain launch with the menu: the player picks the hero on the first start. Nothing in
the launcher restarts the game any more - the engine does it, which is why no choice is ever needed
after a death.

## Live trace of the correct path

```
bot: engine death frame - asking for a new game with the saved hero
bot: answering the hero dialog with the saved hero, a new world on Normal
bot: new game, bot state cleared
```

Any future change to the death path must keep these three lines in that order.
