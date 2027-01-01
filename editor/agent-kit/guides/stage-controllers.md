# Stage Controllers and Modal Stage Activities

Read this guide for the high-level contract separating Stage Controllers, modal Stage Activities,
and gameplay scripts. Before writing controller Lua, read the full behavioral contract in
[`../technical/STAGE_CONTROLLERS.md`](../technical/STAGE_CONTROLLERS.md), the generated API in
[`../reference/stage-controller-api.md`](../reference/stage-controller-api.md), LuaLS types in
[`../types/noveltea.lua`](../types/noveltea.lua), and the runnable witness in
[`../examples/stage-activity-puzzle.md`](../examples/stage-activity-puzzle.md).

## Core invariants

- **Isolated VM & fresh closures:** Every mounted controller occurrence gets its own import closure
  in a presentation-owned VM. No state is shared across occurrences or with gameplay Script Modules;
  gameplay bootstrap hooks never run in controllers.
- **No coroutines, hard budgets:** Callbacks are strictly synchronous under engine-owned instruction
  and wall-time budgets (see [`../reference/stage-controller-api.md#budgets`](../reference/stage-controller-api.md#budgets)).
  An error or budget overrun quarantines only that occurrence.
- **Two capability profiles:**
  - `StageControllerAmbient` (ordinary mounted controllers): read queries, one callback-local
    atomic gameplay mutation batch, durable `commit_*` on writable authored nodes, and at most one
    trailing `via_exit` or `flow.*` transition. `ctx:finish` / `ctx:cancel` are denied.
  - `StageControllerActivity` (modal Stage Activities, background controllers during an Activity,
    previews, and Replay): read-only gameplay queries only. Only the primary Activity controller may
    call `ctx:finish(outcome, payload)` or `ctx:cancel()`.
- **Disposable presentation overrides:** Transform, visibility, opacity, text, camera, material,
  light, model clip/morph/wind, cursor, transient children, and `ctx:play_sfx` are **never saved**
  and never enter gameplay batches. Rollback, unmount, or session replacement retires all handles
  and stops owned SFX voices.
- **Explicit resource allowlists & budgets:** Every spawned node, Model, Sprite, Mesh, Text,
  Composition, external `.vrma`, cursor image, `play_sfx` Audio Asset, and dynamic Stage mount must
  be in the owning occurrence's admitted dependency allowlist. Transient node, live Model, and SFX
  voice ceilings are enforced fail-closed; see
  [`../reference/stage-controller-api.md#budgets`](../reference/stage-controller-api.md#budgets).
- **Remappable input:** Prefer `ctx.input:is_action_down(action)` and `on_action(ctx, action, pressed)`
  over raw key polling so player rebinds work automatically. Sticks and mouse look are polled or
  locked explicitly; see [`../technical/STAGE_CONTROLLERS.md`](../technical/STAGE_CONTROLLERS.md#gamepad-sticks-and-triggers).
- **Headless test limitation:** Under `noveltea test run`, modal Stage Activity outcomes are
  simulated and execute **zero controller Lua**. Always pair authored Tests with live runtime
  verification when testing controller logic; see [`authored-tests.md`](authored-tests.md).
