# Flow Prediction

Prediction guesses which assets the game will need next, so they can be prefetched. It never changes
gameplay: required assets are still loaded by the mandatory publication path, so a missing or wrong
prediction only costs loading time. A prediction warning, such as reaching the structural ceiling, is
logged and never rejects the publication or the input behind it.

## Where it lives

| Step | File |
| --- | --- |
| Build the Flow Prediction Index into the Compiled Project | `tools/project_authoring/native_flow_prediction.cpp` |
| Walk the index from live roots | `engine/src/runtime/flow_prediction.cpp` (`FlowPredictor`) |
| Collect current facts and publish roots | `RuntimeSession::build_prediction_context()` in `engine/src/runtime/runtime_session.cpp` |
| Turn a prediction into a prefetch plan | `engine/src/assets/mandatory_asset_gate.cpp`, `engine/include/noveltea/assets/structured_prefetch.hpp` |
| Show the static index in the editor | `editor/src/shared/flow-prediction-static.ts`, `editor/src/shared/flow-prediction-tooling.ts` |

The index is the only source of speculative topology. Do not walk raw Scene, Dialogue or Room
definitions at runtime, and do not add a second traversal.

## Requirement discovery cache

`RuntimeSession` keeps one discovery result for its immutable Compiled Project. It lists which
Properties and Conditions the prediction needs.

- **Key:** the normalized discovery context and the active Scene, Dialogue and resident Room roots,
  including navigation, invocation bindings and results, and suspended or detached Flow.
- **Changes the key:** continuation, cue, effect and wait positions.
- **Does not change the key:** Scene completion bookkeeping and Dialogue reveal progress. Global
  values, shared Condition facts and future-Room actions are not discovery input.
- **Values are never cached.** Every publication reads current values and evaluates Conditions again.

This keeps ordinary clock ticks from walking the prediction again. Do not bypass discovery to gain
speed: it drops prediction facts and changes the plan.

The asset gate also reuses an equivalent plan while the memory policy is unchanged and no Warm memory
has become available for a plan that was over budget. A source or package change invalidates the
plan. Failed submissions are not cached.

## Roots

- **Scene and Dialogue:** from entry, or from the current `SceneFramePosition` or
  `DialogueFramePosition`. An active root does not repeat Stage or Event dependencies, cues or
  effects that already ran. A command waiting for completion counts as already run.
- **Prospective Room entry:** the successful transition order: source `before_leave`, target
  `before_enter`, target presentation, source `after_leave`, target `after_enter`. Rejection programs
  are left out.
- **Resident Room:** likely Interactions and action Layouts in the Current Room. It starts once the
  target Room commits, even while the transition animation is still running, and is combined with the
  transition's own root. It reuses the Verb availability already resolved for the publication and
  does not evaluate Interaction Guards. Publishing the same root again does nothing.
- **Future Rooms:** likely actions from world placement and compiled structure only. No Lua, no
  constructed Room presentation, and not part of requirement discovery.

## Ranking

Candidates are ranked by execution distance, not probability.

- An awaited child is walked before the caller continues. A detached Scene is an immediate parallel
  root, but its later steps rank below foreground work.
- Short fixed waits add distance. Longer waits and player choices turn what follows into
  alternatives.
- Known Conditions pick a branch. Unknown or Lua-dependent Conditions keep every branch as an
  alternative.
- Typed Global Property writes carry forward into later Conditions. Lua is never run or analysed, and
  an opaque Lua command discards the carried values.
- For resident actions, primary one-click actions come first, then direct secondary actions, then
  actions that need several objects. In a future Room they rank after that Room's entry.
- Room exits continue through later hops in best-first execution-distance order, using only facts
  already collected. Each reachable `(room, projected state)` is expanded once at its minimum
  distance so cycles and diamonds do not trigger exponential path blowups, while distinct carried
  property states reaching the same Room are still explored. Wave depth limits are tracked
  separately from the global structural ceiling so budget-aware waves do not retry after hitting the
  ceiling.

## Authored hints

Projects may add prefetch hints. A hint attaches to a Flow Prediction point and takes its distance.
Targets are Asset, Scene, Dialogue, Room and Layout. Scene, Dialogue and Room targets become extra
roots, not a request to load everything they use. Room hints apply to `entry-path` or `resident`.

Hints have no priority and no Condition language of their own. Budgets, limits and deduplication still
apply. When a hint and the predictor pick the same asset, there is one request with both sources
recorded.

## Tooling

- Outside Play, the editor shows the static index. It must not evaluate Conditions or predict.
- During Play, the asset profiler shows the exact plan the runtime used. This data is derived, not
  Project data or a stable format.
- The profiler can link a `PrefetchMiss` to an opaque Lua step, but only when the asset was not in the
  plan and exactly one opaque step was possible. It is advice, not a validation result.
