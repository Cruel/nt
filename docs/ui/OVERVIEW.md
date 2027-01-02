# Runtime UI

## Owns / does not own

Owns the game's interface: menus, HUD, Dialogue and choice screens, inventory, and authored Layouts, all
drawn with RmlUi. Also owns the data and actions Layouts use, and the engine's built-in screens.

Folders: `engine/src/ui/`, `engine/assets/`.

Does not own:

- **ActiveText, fonts and glyphs:** [text](../rendering/TEXT_IMPLEMENTATION.md).
- **Room and Scene pictures, Hotspots:** [rendering](../rendering/OVERVIEW.md).
- **Game rules, choices and saves:** [runtime](../runtime/OVERVIEW.md).
- **Lua functions and permissions:** [Lua](../runtime/LUA_RUNTIME.md).
- **Materials in RCSS:** [materials and shaders](../rendering/MATERIALS_AND_SHADERS.md).
- **The Layout preview window:** [preview](../editor/preview/OVERVIEW.md).
- **Editor screens**, which use React, and developer panels, which use Dear ImGui.

## How it works

1. **Mount.** The runtime session says which Layouts should exist. `PresentationLayoutReconciler` turns
   that into Mounts. `RuntimeSystemLayouts` adds the menus and HUD. `RuntimeLayoutManager` orders them all.
2. **Load.** `LayoutRealizer` gathers a Layout's RML, RCSS and Lua from the compiled Project, or picks a
   built-in document. `RmlUiDocumentRegistry` loads it into an RmlUi context.
3. **Publish.** After each runtime step, `GameHost` passes the new gameplay view to `RuntimeUI`.
   `RuntimeUiDataModel` copies it into the `noveltea` model, and bound RML updates itself.
4. **Input.** SDL events go to contexts from front to back. What the UI does not consume may reach the game.
5. **Act.** A callback or Lua call reaches `RuntimeUiActionGateway`, which checks it. It then sends a typed
   message to the session, or a shell command to the host. The result comes back as the next publication.
6. **Draw.** `RmlUiHost` updates and renders each context through the bgfx adapter. ActiveText is drawn
   between Game UI and menus.

`RuntimeUI` only shows and reports. It never changes game state itself.

## Main files

In `engine/src/ui/rmlui/`:

- `runtime_ui.cpp`: the facade, shell commands, events, Hide UI, Map and ActiveText elements
- `runtime_ui_data_model.cpp`: the `noveltea` model: values, callbacks, Text Log markup
- `runtime_ui_action_gateway.cpp`: checks and sends actions
- `rmlui_host.cpp`, `rmlui_host_frame.cpp`, `rmlui_host_input.cpp`: contexts, scale, frames, input
- `rmlui_document_registry.cpp`: loading, baseline styles, built-in file names
- `rmlui_custom_components.cpp`: `nt-*` elements
- `rmlui_bgfx_noveltea_adapter.cpp`: drawing and Materials
- `stage_image_element.cpp`: a live Stage image as an element, engine-only for now

Elsewhere:

- `engine/src/host/layout_realizer.cpp`: from Layout record to document
- `engine/src/presentation/runtime_layout_manager.cpp`: order and input policy
- `engine/src/presentation/runtime_system_layouts.cpp`: menus, their policy and stack
- `engine/include/noveltea/core/feature_view.hpp`: the gameplay view. `runtime_session.cpp` fills it
- `engine/contracts/rmlui-data-model.json`: model contract
- `engine/assets/system/ui/`: built-in Layouts and baseline styles
- `editor/src/shared/project-schema/authoring-layouts.ts`: Layout schema

## Common changes

### Change a built-in screen

Edit its RML or RCSS in `engine/assets/system/ui/`. The Game HUD is `runtime/runtime_game.rml`, and menus
are in `menu/`. Role behavior, such as blocking input, is in `runtime_system_layouts.cpp`. Screen text is in `nt-tr` elements with `noveltea.*` keys.

### Show a new value in Layouts

1. If the gameplay view lacks it, add it in `feature_view.hpp` and fill it in
   `engine/src/runtime/runtime_session.cpp`. A value the game does not track yet starts in
   [runtime](../runtime/OVERVIEW.md).
2. Add it to the model and its contract:
   [Changing the Contract](RMLUI_DATA_MODEL_CONTRACT.md#changing-the-contract).

### Add an action

1. Add a method to `RuntimeUiActionGateway` that checks the request and sends it.
2. Bind a model callback to it, and update the contract as above.
3. For Lua too, follow [Lua](../runtime/LUA_RUNTIME.md) and call the same method.

### Add a Layout field

Follow [the record route](../engine/RECORD_CHANGE_ROUTE.md#add-a-field). Use the field in
`layout_realizer.cpp`, and in `native_focused_preview_preparation.cpp`
(`tools/project_authoring/`) for previews. Update [Layout](../engine/LAYOUT.md).

### Add a system Layout role

1. Add it to `SystemLayoutRole` in `engine/include/noveltea/core/compiled_project.hpp`, to
   `project_fields.cpp` in `engine/src/core/compiled_project_codec/`, to `systemLayoutRoleValues` in the
   schema, and to `tools/project_authoring/native_authoring_shared.cpp`.
2. Set its policy in `runtime_system_layouts.cpp`.
3. Add a built-in document in `engine/assets/system/ui/`, and map it in `runtime_layout_manager.cpp`,
   `rmlui_document_registry.cpp`, `layout_realizer.cpp` and `engine/src/engine.cpp`.
4. Update the [role table](../engine/LAYOUT.md#system-layout-roles).

### Change who receives input

See [Contexts, order and input](RMLUI_RUNTIME_UI.md#contexts-order-and-input) first.

## Rules

- Never fill documents from native code by element ID. Bind to the `noveltea` model.
- All actions go through the gateway. Do not add new command attributes to RML.
- Never publish or change Layouts inside an RmlUi event. It could destroy the running document.
- Keep RmlUi types and pointers inside `engine/src/ui/rmlui/`.
- Shell Layouts cannot change gameplay. A Layout never gets the session, project JSON or save data.
- Layout state is lost unless committed to a declared [State Slot](LAYOUT_MOUNTS.md#saved-state).
- Focus on a context root or document body does not capture the keyboard.
- Add a C++ element only when data binding cannot do the job.
- Do not edit `rmlui-html4.rcss`. Put engine styles in `noveltea.rcss`.

## Testing

See [Build and Verify](../build/BUILD_AND_VERIFY.md).

- `noveltea_ui_tests`: action checks, licenses, templates
- `noveltea_ui_backend_tests`: model and contract, elements, contexts, whole documents
- `noveltea_presentation_tests`: Layout order, input policy, system roles
- `noveltea_host_tests`: input routing, loading Layouts
- Editor tests named `*layout*` in `editor/src/renderer/test/`

## Read more

- [RmlUi Runtime UI](RMLUI_RUNTIME_UI.md): contexts, scale, Lua events, cursors, Command Builder, player
  controls
- [Data Model Contract](RMLUI_DATA_MODEL_CONTRACT.md): model rules and how to change it
- [Custom Components](RMLUI_CUSTOM_COMPONENTS.md): `nt-tr`, `nt-active-text`, `nt-map-view`, `nt-camera-feed`
- [Layout](../engine/LAYOUT.md): the record, targets, previews, system roles, Scene fades
- [Layout Mounts](LAYOUT_MOUNTS.md): inputs, signals, saved state, popups
