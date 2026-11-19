# Bot modules

`Source/bot.cpp` started at 7197 lines. It now holds the tick pipeline and the startup code
(~3350 lines); everything reusable lives in the modules below. Every step was committed with
`build=0`, so `git log` is also the history of the split.

## Modules

| Module | Contents |
|---|---|
| `bot/trace.{h,cpp}` | `IsEnabled`, `Trace`, `TraceFmt`, `NoteOrder` |
| `bot/state.{h,cpp}` | the shared state: clocks, flags, counters and the constants that size the arrays |
| `bot/strategy.{h,cpp}` | strategy memory (`armStats`, `LoadMemory`, `SaveMemory`, `ChooseArm`, epochs) |
| `bot/loot.{h,cpp}` | prices (`SellPrice`, `SmithWouldBuy`), pack queries, gear scoring (`TargetSlotFor`, `GearScore`, `WornScoreFor`, `WornValueFor`), sell rules (`IsJunk`, `IsMiscJunk`, `WantsLootItem`) |
| `bot/items.{h,cpp}` | wearing, the belt, healing, scrolls, stat points (`WearIfBetter`, `WearBestGear`, `StockBelt`, `DrinkHealPotion`, `SpendStatPoints`, …) |
| `bot/monsters.{h,cpp}` | the ignore/unhittable tables and their accessors |
| `bot/combat.{h,cpp}` | `ChooseTarget`, `AttackOrApproach`, `CanMeleeAttack`, `FleeStep`, `StepOffOwnTile`, the monster counters |
| `bot/move.{h,cpp}` | `IsBusy`, `CanStep`, `BeginStep`, `StepAway`, `StepTowards`, stairs (`StairErrand`, `Descend`, `ForceDescend`), `IsLevelTrigger`, portals, `WalkCode` |
| `bot/explore.{h,cpp}` | the floor memory (`visitedMap`, `blockedMap`, `tileVisits`), `FindExplorationTarget`, `WanderStep`, the wall follower |
| `bot/doors.{h,cpp}` | `GetDoorIndex`, `FindClosedDoor`, `OperateDoor`, `IsForbiddenUnique` |
| `bot/objects.{h,cpp}` | barrels, lootable objects, `HasWorkLeft`, `OperateNearbyObject` |
| `bot/pickup.{h,cpp}` | `PickUpNearby`, `LootLeft`, `IgnorePickup` |
| `bot/stash.{h,cpp}` | `HasStashableItem`, `MakeStashRoom`, `DepositToStash`, `WithdrawGoldFromStash` |
| `bot/shops.{h,cpp}` | the whole vendor visit: `ShopTask`, `ShopVisit`, `ShopStep`, every rack step, `TownerTile` |
| `bot/town.{h,cpp}` | the town loop: `TownStop`, `PickTownTask`, `TownErrand`, `QuestErrand`, `ServeTown`, `ResetTownTasks`, `ReadBook` |
| `bot/level.{h,cpp}` | level transitions (`GoTown`, `HandleLevelChange`, `CheckPendingLevelChange`, `StartFreshGame`, `RestoreHeroFromSave`, `SettleForLevelChange`, `FinishFloor`), `FindStair`, the checkpoint save (`Autosave`, `ArmedSaveSlot`) |
| `bot/pickup` | see above |
| `bot/diag.{h,cpp}` | `DumpAutomap`, `TraceHeartbeat`, `TracePerception`, `TraceWork`, `TraceState`, `FinishDemo` |
| `bot/gear.h` | declarations of `StockBelt`/`WearBestGear` while they still lived in `bot.cpp` |
| `bot/nav.h` | declarations of `PathTo`/`ReachableTo` |

`bot.cpp` reaches all of it through `using bot::…;` inside its anonymous namespace.

## Still in bot.cpp

`Tick` and its phases: `UpdateMovementWatchdogs`, `UpdateStuckWatchdogs`, `BreakStuckAnimations`,
`MaybeGoTown`, `HandleDeath`, `RestoreHeroFromSave`, `OnFirstTick`, `RunTestHooks`, `AttackOrApproach`
call sites, plus the startup entry points. This is the pipeline itself; it is the one file where
splitting further has to start with moving its state (`bounceTrail`, `circling*`, `pmodeGuard*`,
`animFrozen*`, `StillLimit`, `LoopLimit`, …) — the same order that made `bot/level` possible.

## Rules learned the hard way

* A header must not share a name with an engine header: `items.h` resolved to itself from
  `Source/bot/`; the loot module is `loot`.
* A function declared in a module header needs external linkage. Inside the bot's anonymous
  namespace it has none: the fix is to move the definition into `namespace devilution::bot`.
* A function defined in a header needs `inline`, and its default arguments belong in the
  declaration only.
* `extern` declarations never carry initialisers: `extern int x = 0;` in a header is a
  definition and breaks every translation unit that includes it.
* Never slice a file by the first match of a signature (`IsLevelTrigger` has a forward
  declaration) and never cut a function at the first line that is exactly `}`. Count braces.
* Move a function together with its constants and its state, and generate the declarations from
  the same list. Three constants and one table were cut and never declared; both were recovered
  from git.
* `splice(n, 0, arr)` without `...` glues the array into one comma-joined line. That cost a long
  repair of four functions; the lesson is to pass items, not an array.
* Before moving a big function, grep its body for identifiers and move everything it touches
  first. The level transitions needed 30 globals; doing it in one pass worked.
* Keep the build green and commit every step: `git checkout -- Source/bot.cpp Source/bot` undoes
  a failed split in a second, and `git show HEAD:Source/bot.cpp` recovers lost code.
