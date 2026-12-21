# Agent Kit audit and public documentation proposal

Audited 2026-12-20 against `57a3f6d25` and the active checkout. This is a proposal. [Agent Kit](../AGENT_KIT.md) and [Public authoring documentation](../../public/OVERVIEW.md) describe the existing arrangement.

**Verdict.** A source-less agent can discover record shapes and start a game. It cannot reliably implement a Stage Activity, replace all player controls, or discover several gameplay APIs from the installed kit alone. The largest gap is between the serialized fields and the runtime behavior needed to use them. Rebuilding the kit faithfully reproduces that gap.

## What already works

- [Schema generation](../../../editor/src/shared/project-schema/schema-reference.ts) projects the tracked source format into a common model. The kit and [Astro](../../../site/src/components/SchemaReference.astro) already render it differently. All 24 raw schemas matched the website generator inputs. All 19 record families have a YAML example.
- The bootstrap, compact index, sparse examples, exact system UI sources, and distinction between executing an Interaction and discovering an Offer are useful. Preserve these. The [ActiveText diagnostic test](../../../tests/native_cli/agent_tools.py) is a particularly good pattern. A real error leads to both the editable location and the installed grammar.
- [Sync](../../../tools/editor_tool/native_cli_agent.cpp) can refresh installed bytes and [provenance checks](../../../editor/src/shared/agent-kit/agent-kit.ts) account for every hand-authored page. Neither establishes that the text still describes the engine.

## Findings, in repair order

### F1. Settle persisted Script Module admission

[The Scripts shape](../../../editor/src/shared/project-schema/schema-reference.ts#L167) admits `inline-lua`. The [generated example introduction](../../../editor/src/shared/project-schema/schema-reference.ts#L567) says “never embeds Lua”, also repeated on unrelated pages. The [workspace contract](../project/PROJECT_WORKSPACE_FORMAT.md#L308) says persisted inline sources are rejected. Native validation accepted this tracked record in a Project with a valid Room entrypoint.

```yaml
id: inline
label: Inline
data:
  source:
    kind: inline-lua
    source: "return {}"
```

Decide the single persisted contract before changing the prose. Until resolved, show file-backed modules in recipes. Exercise the same fixture through native admission, editor open/save/reopen, raw schema, compact reference and website. Test the excluded form if file-only is intended. This is a product contract discrepancy, beyond a wording fix.

### F2. Publish Lua APIs and the controller lifecycle

The Stage Node shape has `controller.script` and `activityContract`. The Scene and Test references have `run-stage-activity` and `stage-activity-outcome`. [Lua guidance](../../../editor/agent-kit/technical/LUA.md) leaves out the controller exports, input events, units, resource rules, authority and result delivery. A reader cannot derive `on_mount(ctx, inputs)`, `on_fixed_update(ctx, dt)` in seconds, or `ctx:finish(outcome, payload)` from YAML.

Use [the Activity script](../../../tests/projects/spatial-reference-f/scripts/activity.lua) and [semantic Test](../../../tests/projects/spatial-reference-f/records/tests/activity-mock.yaml) to derive a small public example. Explain which controller may finish, why modal gameplay writes fail, what survives a save, and what the mock bypasses. Include a real input check separately.

A bounded scan of literal registrations in [runtime capabilities](../../../engine/src/script/lua/bind_runtime_capabilities.cpp) and [typed host](../../../engine/src/script/lua/bind_typed_script_host.cpp) found **34 functions** whose qualified names were absent from all installed Markdown. A gameplay Lua probe confirmed their presence. This is a lower bound, excluding dynamic registration, controller methods and private helpers. Presence says nothing about authorization at a particular call site.

| Lua table | Missing names in this sample |
| --- | --- |
| `noveltea.instances` | create, replace_configuration, clear_configuration, destroy, retarget_exit, provenance |
| `noveltea.stages` | mount, unmount, mounted, set_light |
| `noveltea.models` | command, set_layer, set_morph_weight, clear_morph_weight, set_node_visibility, clear_node_visibility, set_expression |
| `noveltea.interactables` | canonical_visibility, move_offscreen, drop |
| `noveltea.profile` | is_unlocked, get, unlock, set, clear |
| `noveltea.rollback` | block |
| `noveltea.presentation.cursor` | set, set_image, hide, clear |
| `audio` | seek, set_filter, clear_filter, filter_state |

### F3–F4. Correct UI ownership and cover callbacks

[Custom components](../../../editor/agent-kit/technical/RMLUI_CUSTOM_COMPONENTS.md#L46) says only the game HUD receives ActiveText. [Runtime selection](../../../engine/src/ui/rmlui/runtime_ui.cpp#L1042) selects Scene Text for Scene text, Dialogue for a Dialogue line, and the HUD otherwise. An active Scene or Dialogue without its text or line yields no host. A custom skin following the guide could remove the very host needed to display its line.

Of 55 literal [event registrations](../../../engine/src/ui/rmlui/runtime_ui_data_model.cpp), 34 appear in the [callback list](../../../editor/agent-kit/technical/RMLUI_DATA_BINDING.md). **21 are missing**. Seventeen already occur in built-in RML, including `ui_vn_control`, rollback, quick saves, key rebinding, volume and voice locale. Four profile operations (create, switch, rename, delete) are missing even from those examples. Publish projected fields, argument domains, availability and failure behavior alongside callbacks. Verify the text host by switching presentation roles, since name coverage alone would miss F3.

### F5. Remove the second Test vocabulary

[Authored Tests](../../public/concepts/authored-tests.md) lists current inputs but omits nine of the [22 input kinds](../../../editor/src/shared/project-schema/authoring-tests.ts#L18). These cover Activity outcomes, rollback and rollforward, quick saves and loads, profile state, and voice and text locale. The page also describes UI addressing more narrowly than the generated reference, which permits a unique custom Mount.

Keep the principle of stable identity. Link to the generated list. Explain isolated player state, pre-start setup, and the limits of simulated outcomes. Route agents to `noveltea test run <id> --json` and [spatial verification](../../engine/TEST.md#L301). Replace references to private native tests with actions available to Project authors and a clear statement of what they cannot prove.

### F6. Expose existing spatial compatibility rules

A Canvas Node with `visualColor`, bounds and a `text` attachment passed the raw Rooms JSON Schema. Native validation returned `semantic.spatial.activity-scope` and “Invalid Stage Node attachment: visual”. Moving the text to a sibling passed. The [attachment registry](../../../engine/spatial-contracts/stage-node-attachment-registry.json) already describes primary groups, spaces, conflicts and pairings. Render those rules and show a legal composition. Improve the diagnostic to name the conflicting attachments. Include a checked YAML bounds example with a quoted `"y"` key, which the [source parser](../../../tools/project_authoring/yaml_codec.cpp#L136) requires.

### F7. Fill the media and rendering gaps

- [Materials and shaders](../../../editor/agent-kit/technical/SHADERS.md) points to an editor action. A preset enum plus arbitrary parameter keys does not explain what can be set. Project the authorable subset of the [Material registry](../../../engine/material-contracts/material-contract-registry.json), including role, parameter types and defaults, reserved inputs and samplers. For example, an author should be able to find `u_tint` for `postprocess-tint` offline.
- Add a route from model inspection and glTF import to Stage placement, clip selection, revision-pinned selectors, humanoid gaze and rendering. Use the [model fixture](../../../tests/projects/model-reference/scripts/articulation.lua) as evidence. Separate disposable samples from committed state.
- Explain [silent video Animation](../../engine/ANIMATION.md#L41), sampling versus playback timing, and [voice attribution, loop ranges and filters](../../runtime/LUA_RUNTIME.md#L728). Keep cinematic playback work under development separate until its behavior is verified. Explain Player Profile versus Save versus rollback state before teaching unlocks and seen tracking.

### Maintenance drift

[The internal kit document](../AGENT_KIT.md) describes independent kit and manifest versions absent from the synced manifest. [Current policy](../../architecture/SCHEMA_VERSION_POLICY.md#L72) treats generated kit manifests as derived. Correct the document and keep the existing regeneration boundary. No additional compatibility version is needed.

## Proposed organization

Share structured facts, semantic identifiers and executable examples. Give each audience its own navigation, explanations and examples selected for the task.

| Change trigger | Source of truth | Agent output | Website output |
| --- | --- | --- | --- |
| Field, default, variant, command, callback, preset | Existing codecs, registries, public binding metadata and CLI command definitions | Compact, searchable reference by task and symbol | Linked reference pages with searchable names, tables and expanded examples |
| Behavior changes without a signature change | Short semantic notes beside the owner, tied to a focused behavioral test or runnable example | Preconditions, side effects, failure and verification | Explanation of consequences, alternatives and troubleshooting |
| Guidance about approach | Separate audience-owned prose | Brief decision rules and recovery workflows | Tutorials, screenshots, design rationale and longer walkthroughs |

The middle row is essential. A generated function list cannot explain why an Activity rejects a mutation or what rollback restores.

- **Agent Kit.** Make GUIDE a short task router. Split the long Lua guide by invocation context and namespace. Put exact tables in generated reference, small goal-oriented procedures in workflows, and stable decision guidance in agent-owned concepts. Route from a field or diagnostic to its semantics, recipe and check. Include everything needed locally.
- **Website.** Keep the [existing release and development channels](../../../site/README.md). Give Starlight its own getting started, guides, concepts and reference navigation. Split the single schema page into linkable topics. [The site currently sends readers to the kit for YAML](../../../site/src/components/SchemaReference.astro#L20). Extract checked source examples from the compact Markdown renderer into the shared model. Render them beside the relevant human guide with context and expected results.
- **Example.** For a locked door puzzle, the kit can give the minimal files, callback signatures, result mapping and commands. The website can walk through building the interaction in the editor, illustrate focus and cancellation, and show the finished result. Both can render tested excerpts from the same small Project.
- **Migration.** Eight concept files currently ship byte-for-byte to both audiences via [source collection](../../../editor/src/shared/agent-kit/source.ts) and [Astro](../../../site/src/content.config.ts). Pilot one vertical topic first. Extract volatile assertions, then write each audience's explanation independently. Preserve existing links. Change the shared-page rule in the docs overviews, kit documentation, provenance, refinement guidance, build inputs and site tests together when adopting the new policy. Avoid cloning the eight pages and maintaining them in parallel.

## Keeping it synchronized during development

1. **Start with RML callbacks.** Capture actual registrations through a host-side test using the real binding path. Compare with documented public descriptors in both directions. Fail on missing or stale names, require explicit classification of internal entries, and exercise calls used in built-in Layouts. Give contributors a diff naming the symbol and owner. Use a temporary explicit backlog for existing gaps, failing on additions and removing entries as covered. Keep source-text scans as audit tools only.
2. **Extend existing owners.** Generate Stage compatibility and Material tables directly from their registries. For Lua, enumerate the real bound tables in each relevant context and attach signatures, argument constraints, returns, authority, yield and lifetime metadata near registration. Test behavior where capability checks happen inside the function. Keep generation on the build host. Use the same model for compact Markdown and Astro. Track inputs in the [native build](../../../tools/editor_tool/CMakeLists.txt#L255).
3. **Check examples at the level they claim.** Distinguish schema fragments, copyable files with declared dependencies and runnable Projects. Validate snippets using the source codec. For runnable examples, materialize the full Project in a temporary directory, validate, and execute an observable assertion. Include one forbidden action or wrong outcome to show the test can fail. Select examples by affected surface on each change.
4. **Keep prose review targeted.** Associate a behavior note with stable symbols and named tests. On a changed contract or test, report affected agent and site pages. Require a reviewed disposition for changed public behavior. Pure refactors should not force prose edits or date bumps. Check links, task routes, provenance and example references in both outputs. Preserve review dates as history.
5. **Certify the distributed result.** At integration, relocate a bound CLI outside the checkout, create a blank Project, sync twice, verify payload parity and run selected recipes using only installed resources. Check the matching site channel against the same public IDs and example data. Periodically ask a fresh agent to complete an unseen task with only the CLI and Project. A passing fixture establishes execution, while this exercise tests discoverability.

A useful first acceptance test is to add a temporary public callback without metadata and observe a focused failure. Then change its behavior without renaming it and verify that the example fails. Neither change should be able to leave both publications green with stale instructions.

## Evidence and limits

- Fresh Linux development CLI 1.0.0, `native-cli-dev`. All 100 payload files and the manifest matched fresh generation. All file hashes and relative Markdown file links checked. Repeated sync was unchanged. An isolated generation from committed sources differed only in the Scene reference and raw Scene schema among payload files due to in-progress work.
- [Schema reference suite](../../../editor/src/renderer/test/schema-reference.test.ts) passed all nine tests. [Relocated native CLI checks](../../../tests/native_cli/agent_tools.py) passed. Combining the first YAML example from each record page predictably required external media and companion files. Those examples are fragments.
- A new Room Project validated with an empty-description warning. The development executable returned `CLI_NATIVE_RUNTIME_COMPILER_UNBOUND` on playback. A separate bound Linux build at `f534d4c35` passed a Room assertion, quick-save and quick-load with the 34 Lua presence checks in Bootstrap's `on_ready`. A deliberate failing assertion in that callback failed playback with exit 6. This verifies the probe ran on that build. Current bindings were inspected separately.
- This was a focused audit. No complete platform qualification, site build, editor round-trip, exhaustive binding semantics or visual acceptance was performed. Feature Lab was a source of examples. No runtime behavior changed.
