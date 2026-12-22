# Bot modules

`Source/bot.cpp` started at 7197 lines with everything in it. It is now the entry point:
**25 lines**, one function (`IsNormalMode`) and the `bot.h` API surface. (The rest of the original file was comment husks of the moved code; they were pruned rather than kept as a second, stale copy of the documentation.) Everything else lives in
the modules below. Every step was committed with `build=0`, so `git log` is also the history of
the split.

## Modules

| Module | Contents |
|---|---|
| `bot/trace` | `IsEnabled`, `Trace`, `TraceFmt`, `NoteOrder`, the in-game status line (`UpdateStatusText`, `CurrentStatusText`) and the Chronicle (`NoteMoment`, `ChronicleLines`, `FloorName`) |
| `bot/state` | the shared state: clocks, flags, counters, the constants that size the arrays |
| `bot/strategy` | strategy memory (`armStats`, `LoadMemory`, `SaveMemory`, `ChooseArm`, epochs) |
| `bot/settings` | fine-grained tunables as live Gameplay options (`BotHealPercent()`, `BotTargetLevel()`, ...); read per decision so ESC *Bot Settings* changes apply mid-run; pure clamp/snap/sanitize helpers unit-tested in `test/bot_settings_test.cpp` |
| `bot/loot` | prices, pack queries, gear scoring, sell rules, `FindJunk`, `FindSupply`, `IsUnarmed` |
| `bot/items` | wearing, the belt, healing, scrolls, stat points, `DropSurplusPotions` |
| `bot/monsters` | the ignore/unhittable tables and their accessors |
| `bot/combat` | `ChooseTarget`, `AttackOrApproach`, `CanMeleeAttack`, `FleeStep`, `StepOffOwnTile`, monster counters |
| `bot/move` | steps and stairs: `CanStep`, `BeginStep`, `StepTowards`, `StepAway`, `PathTo`, `ReachableTo`, `RouteTo`, `FloodWaypoint`, `StairErrand`, `Descend`, `ForceDescend`, stair memory, portals, `WalkCode` |
| `bot/explore` | floor memory (`visitedMap`, `blockedMap`, `tileVisits`), `FindExplorationTarget`, `WanderStep`, wall follower, `MarkSeenTiles` |
| `bot/doors` | `GetDoorIndex`, `FindClosedDoor`, `OperateDoor`, `IsForbiddenUnique` |
| `bot/objects` | barrels, lootable objects, `HasWorkLeft`, `OperateNearbyObject` |
| `bot/pickup` | `PickUpNearby`, `LootLeft`, `IgnorePickup` |
| `bot/stash` | `HasStashableItem`, `MakeStashRoom`, `DepositToStash`, `WithdrawGoldFromStash` |
| `bot/shops` | the vendor visit: `ShopTask`, `ShopVisit`, `ShopStep`, every rack step, `TownerTile` |
| `bot/town` | the town loop: `TownStop`, `PickTownTask`, `TownErrand`, `QuestErrand`, `ServeTown`, `ResetTownTasks`, `ReadBook` |
| `bot/level` | level transitions (`GoTown`, `HandleLevelChange`, `CheckPendingLevelChange`, `StartFreshGame`, `SettleForLevelChange`, `FinishFloor`), `FindStair`, the periodic checkpoint (`Autosave`, the game's own save slot) |
| `bot/diag` | `DumpAutomap`, `TraceHeartbeat`, `TracePerception`, `TraceWork`, `TraceState`, `FinishDemo` |
| `bot/watchdog` | the stuck/frozen watchdogs and the per-tick upkeep |
| `bot/tick` | `Tick`, `OnFirstTick`, `MaybeGoTown`, `HandleDeath`, `RunTestHooks` |
| `bot/gear.h`, `bot/nav.h` | declarations of helpers that were still in `bot.cpp` during the split |

## Rules learned the hard way

* A header must not share a name with an engine header: `items.h` resolved to itself from
  `Source/bot/`; the loot module is `loot`.
* A function declared in a module header needs external linkage. Inside the bot's anonymous
  namespace it has none: move the definition into `namespace devilution::bot`.
* A function defined in a header needs `inline`, and default arguments belong in the declaration
  only.
* `extern` declarations never carry initialisers: `extern int x = 0;` in a header is a definition
  and breaks every translation unit that includes it.
* Never slice a file by the first match of a signature (`IsLevelTrigger` has a forward
  declaration) and never cut a function at the first line that is exactly `}`. Count braces.
* Move a function together with its constants and its state, and generate the declarations from
  the same list. A quest table and two functions were cut and never declared; `git show
  HEAD:Source/bot.cpp` recovered both.
* `splice(n, 0, arr)` without `...` glues the array into one comma-joined line. Pass items.
* Before moving a big function, grep its body for identifiers and move everything it touches
  first. The level transitions needed 30 globals; doing it in one pass worked.
* Keep the build green and commit every step: `git checkout -- Source/bot.cpp Source/bot` undoes
  a failed split in a second.
