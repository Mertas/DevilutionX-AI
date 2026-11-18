# Bot modules

`Source/bot.cpp` started at 7197 lines and is being split into small modules, one step at a
time, with `build=0` after every step. The game is not launched while a split is in flight: a
running `devilutionx.exe` blocks the link and hides compile errors behind a stale binary.

Current: **bot.cpp 6317 lines**, 9 modules.

## Done

| Module | Contents |
|---|---|
| `bot/trace.{h,cpp}` | `IsEnabled`, `Trace`, `TraceFmt` |
| `bot/state.{h,cpp}` | `ticks`, `deaths`, `packFull`, `gearSaleWanted`, `AllDirections`, `wantsMove`, `MaxDungeonLevel`, `ArmCount`, `EpochTicks`, `PortalScrollsWanted`, `StashGoldReserve`, `StashWithdrawTarget` |
| `bot/strategy.{h,cpp}` | `ArmStat`, `armStats`, `LoadMemory`, `SaveMemory`, `ChooseArm`, `ResetEpoch`, `ScoreEpoch` |
| `bot/loot.{h,cpp}` | prices (`SellPrice`, `SmithWouldBuy`), pack queries (`FreeInventoryCells`, `PackPotionCount`, `CountHealingPotions`, `CountIdentifyScrolls`, `FindUnidentifiedToIdentify`, `HasUnidentifiedWorn`, `CountPortalScrolls`), gear scoring (`TargetSlotFor`, `GearScore`, `WornScoreFor`, `WornValueFor`), sell/loot rules (`IsJunk`, `IsMiscJunk`, `HasMiscJunk`, `WantsLootItem`) |
| `bot/monsters.{h,cpp}` | ignore/unhittable tables and their accessors |
| `bot/move.{h,cpp}` | `IsBusy`, `IsTownPortalTile`, `TownPortalOnThisFloor` |
| `bot/stash.{h,cpp}` | `HasStashableItem`, `MakeStashRoom`, `DepositToStash`, `WithdrawGoldFromStash` |
| `bot/shops.{h,cpp}` | `ShopTask`, `ShopVisit`, `BeginShopTask`, `FinishShopVisit`, `ChooseShopGoal`, `WalkToCounter` |
| `bot/gear.h` | `StockBelt`, `WearBestGear` (declarations; definitions in `bot.cpp`) |
| `bot/nav.h` | `PathTo`, `ReachableTo` (declarations; definitions in `bot.cpp`) |

## Next

1. `bot/shops.cpp`: `ShopStep`, `ShopVendorMenuStep`, `ShopSellListStep`, `ShopBuyListStep`.
   Everything they touch is already declared: `shop`, `gear.h`, `stash.h`, `loot.h`, engine
   `towners.h`/`stores.h`/`qol/stash.h`.
2. `bot/town.cpp`: `TownStop`, `PickTownTask`, `TownErrand`, `QuestErrand`, `ServeTown`.
3. `bot/objects` + `bot/doors` together with `IsBlocked`, `IsMonsterDead`, `IsForbiddenUnique`.
4. `bot/level` (`GoTown`, `Descend`, transitions), then `bot/tick` last.

## Rules learned the hard way

* A header must not share a name with an engine header: `items.h` resolved to itself from
  `Source/bot/`, so the loot module is `loot`, not `items`.
* **A function declared in a module header must have external linkage.** Inside the bot's
  anonymous namespace it has none: the link fails with `undefined reference` and the fix is to
  move the definition into `namespace devilution::bot` (done for `StockBelt`, `WearBestGear`,
  `PathTo`, `ReachableTo`).
* A function defined in a header needs `inline`, and its default arguments belong in the
  declaration only.
* Never slice a file by the first match of a signature: `IsLevelTrigger` has a forward
  declaration, and slicing on it took the whole state block with it.
* Never cut a function at the first line that is exactly `}`: nested blocks close earlier and
  the tail lands at file scope. Count braces.
* Move a function together with its constants and generate the declarations from the same
  list; three constants were cut and never declared.
* List a function's dependencies before moving it. The doors module looked self-contained and
  needed fifteen helpers; that step was rolled back.
* Keep the build green: every step ends with `build=0`, otherwise the next edit is guesswork.
