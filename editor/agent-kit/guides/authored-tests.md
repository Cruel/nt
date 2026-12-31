# Authored Tests

An authored **Test** drives the Project's normal compiled content and normal entrypoint through
stable semantic inputs. **Do not maintain or assume a partial input/expectation list**—the complete
current vocabulary is generated directly from the workspace schemas:

- Input kinds, expectation families, and payloads: [`../reference/records/tests.md`](../reference/records/tests.md) and [`../reference/common.md`](../reference/common.md)
- Execution CLI flags and JSON report format: [`../reference/cli.md`](../reference/cli.md)
- Built-in Interaction `ui-click` selectors: [`../technical/LAYOUTS.md`](../technical/LAYOUTS.md)

## Core invariants

- **Start with a valid step.** Run `noveltea entity create tests arrival` to seed the Test.
  Even with only final expectations, a Test requires at least one step with a nonempty label.
  Keep the generated zero-second `tick` to check initial state. If you rename the `start` step,
  update `data.preview.selectedStepId` too. Set `data.displayName` for a warning-free record.
- **Stable identities over coordinates:** Address Dialogue choice edge IDs, Scene choice option IDs,
  Room Exit IDs, exact Interactable Instance IDs, Verb IDs with named slot bindings, and canonical
  save slot IDs (`autosave`, `slot-N`, or quick-save steps). Labels and list order are never stable
  Test identities.
- **No alternate game setup:** Tests run the Project's ordinary entrypoint. Setup needed for a test
  belongs in normal authoring content or the semantic flow the test drives. Test records are
  tooling-only (excluded from gameplay compilation).
- **Line Interrupts and navigation:** Use `input: line-interrupt` with `lineInterrupt: {interruptId, payload}` and
  `input: statement-navigation` with `statementNavigation: {direction: previous | next}`. The Line must be waiting.
- **Zero-duration settle:** Playback performs a zero-duration runtime drain after every enabled
  input step before evaluating expectations or accepting the next input. Use a positive
  `tick.deltaSeconds` only when behavior depends on advancing logical time.
- **Isolated player state:** Headless playback starts with isolated player/profile state so runs do
  not mutate or depend on a developer's real saves, unlocks, seen ledger, or settings. Rollback
  history capture is enabled during `noveltea test run` only when the Test uses rollback/rollforward
  steps or rollback expectations (and Project `rollback.enabled` allows it).

## `ui-click` and custom Mount addressing

- `ui-click` targets a visible RuntimeUI document or a unique custom Mount using a stable selector
  (prefer element IDs or semantic attributes, never positional `nth-child`/`nth-of-type` selectors).
- A report's `handled: true` means pointer input was dispatched—not that every Lua callback
  succeeded. Uncaught Layout Lua errors fail playback even with no expectations.
- The authored RuntimeUI runner is gameplay-oriented: it does **not** execute `Game.shell` commands
  or certify shell screens (Pause, Settings, Text Log, title/modal flows).

## Expectations, warnings, and Layout state

- Expectations observe settled authoritative state (no arbitrary assertion Lua or private
  `RuntimeSession` inspection). Real error diagnostics **fail** playback even when paired with a
  matching diagnostic expectation; warning-only diagnostics can pass and be asserted.
- A Layout `state` expectation requires **exactly one** committed Layout State Slot for that
  Layout definition. Reading a default via `context:state(scope)` does not create a Slot, and
  clearing removes it. Commit state explicitly before asserting the tree.
- CLI verdict exit status: exit code `6` means a failed playback verdict (with the nested JSON
  report retained). Treat worker crashes (`error`) separately from failed authored expectations
  (`failed`).

## Spatial clickability (`--verify-spatial`)

- `noveltea test run [<test-id>] --verify-spatial --json` checks pre-action spatial clickability
  for semantic `primary-activate` and `open-verb-menu` steps at the Project reference resolution
  against the settled, controller-neutral Stage stack without modifying Test records.
- Three-state result: `verified` (reference-pixel witness), `proven-unreachable` (fails before
  dispatch), or `inconclusive` (warns and proceeds on pre-action checks; fails an explicit
  `spatial-clickable` expectation unless `allowInconclusive: true`).
- Spatial warnings belong strictly to Test playback reports, never `noveltea validate`.

## Simulated-outcome limits

- **Modal Stage Activities:** In headless `noveltea test run`, Stage Activity outcome steps inject
  a simulated outcome and execute **zero Stage Controller Lua**. They prove flow integration around
  the Activity, not controller logic, input handling, or transient rendering.
- **Video playback:** Movies and Stage videos finish at once, with no playback clock. `stage-playback`
  and `video-playback` Events, playback waits, and the matching Lua calls fail with
  `playback.unavailable`. Check them in a player.
- **Audio & rendering:** Semantic audio expectations do not decode audio binaries or instantiate
  voices; static `noveltea render` does not simulate gameplay. Use live runtime verification or
  visual inspection when controller Lua, decoded DSP/loop timing, or rendered pixels are the
  contract.
