# Layout

A Layout is an authored RmlUi screen, overlay or reusable piece of UI. This document covers the record,
its settings, previews and system roles. For Layouts in the running game, see
[Layout Mounts](../ui/LAYOUT_MOUNTS.md), and for code, the [runtime UI guide](../ui/OVERVIEW.md).

The record schema is `layoutDataSchema` in `editor/src/shared/project-schema/authoring-layouts.ts`. IDs follow
the usual [Project rules](PROJECT.md).

## Sources

A Layout has three sources: RML (markup), RCSS (style) and Lua (event handlers). On disk they are
`layout.rml`, `layout.rcss` and `layout.lua` beside `layout.yaml`.

- RML and RCSS come from those files or from a text Asset. Lua comes from its file or is absent, and is
  never an Asset.
- The loaded record holds the text as `inline`, even when it came from a file. Switching to an Asset in the
  editor keeps the inline draft.
- `document` Layouts are complete, with `<rml>` and `<body>`. `fragment` Layouts have no document tags and
  are placed in a host document. Use documents for menus, and fragments for overlays and parts.
- `script.enabled` controls only `layout.lua`. It does not stop event attributes or `<script>` in the RML.
- Keep Lua functions in a namespace, such as `ui.dialogue_box`, to avoid collisions.
- NovelTea's [baseline styles](../ui/RMLUI_RUNTIME_UI.md#baseline-styles) apply first. Do not import them.

## Target, slot and plane

These are different things:

| Setting | Meaning |
| --- | --- |
| `layoutKind` | How the source is written: `document` or `fragment` |
| `target` | What the Layout is for. It decides the default plane and scale |
| Scene slot | One place per Scene: `hud`, `dialogue-box`, `overlay` or `custom` |
| Plane | Where a mounted Layout is drawn, which also sets its order and transitions |

| Target | Plane | UI scale | Text scale |
| --- | --- | --- | --- |
| `default-ui`, `dialogue-ui` | `GameUi` | inherit | inherit |
| `menu-ui` | `MenuOverlay` | inherit | inherit |
| `scene-overlay`, `room-overlay`, `custom-overlay` | `WorldOverlay` | ignore | inherit |

`scalePolicy` overrides the last two columns, and a mount may override either one again. Scale never changes
plane, input, pause or order.

## Dependencies

List every image, font, style sheet, template, Material, script and data Asset the Layout uses. Previews,
packages and prefetch read only this list. They never discover files by reading RML.

- Scripts are paths under the Project's `scripts/` folder. Data must be a JSON Asset, read with
  `Data.load(assetId)`. Everything else is an Asset or Material reference.
- Records that only Lua names go in `script.additionalDependencies`.
- URLs in RML and RCSS use [`project|/` and `system|/`](../ui/RMLUI_RUNTIME_UI.md#asset-urls).

## Cursors

RCSS `cursor` takes a system name, a named Project cursor, `auto`, `none` or `image(source)`. An unknown
literal name is an error.

- A named cursor brings its own image. Do not list it as a dependency.
- `image(source)` takes one path and nothing else. The image must be in `dependencies.images`, or be a
  `system:/` file. File and network URLs are rejected.
- A direct image clicks at its top left corner, and is fitted into 128x128 pixels if larger.

Who wins when several things request a cursor is in [Cursors](../ui/RMLUI_RUNTIME_UI.md#cursors).

## Validation

`validateLayoutData()` in the schema file reports missing or unsuitable Assets, wrong document tags, empty
RML, invalid namespaces and dependency problems. Native validation in `tools/project_authoring/` makes the
same checks for the CLI. The ID `builtin-inventory` is reserved.

Lua in a Layout is not fully checked before it runs, and dependencies are not worked out from the source.

## Editor and preview

The editor is `editor/src/renderer/editors/layouts/LayoutEditor.tsx`. It changes records with
`layout.replaceData`, and system roles with `project.setSystemLayout`.

- The starting content comes from `defaultLayoutData()`. The document starter shows a saved and an unsaved
  counter. Because it has a State Shape, it cannot be used for a system role until the shape is removed.
- `sampleState.inputs` gives preview values for Mount inputs. An input with no sample and no default makes the
  preview fail. `sampleState.state` gives the preview its starting `session` state. `sampleState.hud`
  seeds isolated mock values for `contract.hud.fields`, bound under `hud.*` in `data-model="noveltea"`
  with `hud_connected = false`; preview mocks never publish to gameplay or saves.
- `contract.feeds` declares named camera feed ports (at most 32) bound by `<nt-camera-feed port="..."/>`
  on custom screen `GameUi` or `Modal` Layouts. The Layout editor sends ephemeral preview images via
  `set-focused-layout-feed-image` through the private Stage image draw route; preview selections are
  never persisted in the Project or published to gameplay.
- The preview mounts the Layout for real, so `Game.mount_context()` works. Preview state survives source
  edits. It resets when the State Shape, its sample or the Project changes. It is never saved.
- Inside a Room preview, the Layout uses the Room's mount. `sampleState` does not apply, and gameplay
  actions do nothing.
- A preview that fails to load leaves the previous one on screen.

See [focused previews](../editor/preview/ENGINE_PREVIEW_COMMUNICATION.md) for the message format.

## System Layout roles

A Project can replace the engine's own screens in `settings.ui.systemLayouts`. Without a replacement, the
built-in Layout is used. `debug-overlay` has none, so a Project that opens it must supply one.

| Role | Plane | Clock | Input | Game |
| --- | --- | --- | --- | --- |
| `game-hud`, `command-builder`, `dialogue`, `scene-text`, `scene-choice` | `GameUi` | gameplay | normal | continues |
| `title`, `pause-menu`, `settings-menu`, `save-menu`, `load-menu`, `licenses` | `MenuOverlay` | unscaled | modal | paused |
| `text-log` | `MenuOverlay` | unscaled | blocks gameplay | continues |
| `modal` | `Modal` | unscaled | modal | paused |
| `debug-overlay` | `Debug` | unscaled | normal | continues |

`runtime_system_layouts.cpp` in `engine/src/presentation/` sets these. A replacement gets the same behavior.

- A system Layout must have an empty contract: no inputs, signals, State Shape, HUD contract or feed
  ports, and must not embed `<nt-camera-feed>`.
- The role decides mounting, input and pause. Content comes from the
  [`noveltea` model](../ui/RMLUI_DATA_MODEL_CONTRACT.md), so a copied built-in Layout works while its
  bindings remain.
- The `dialogue` role shows Dialogue text and choices, plus built-in touch-accessible buttons for
  visible payload-free Line Interrupts and Statement Navigation through the engine-defined
  `ui_dialogue_interrupt` and `ui_statement_navigate` callbacks. Its contract stays empty.
  Coexisting mounted Gameplay or Inventory Layouts can submit declared, explicitly connected Layout
  Signals into a matching Line Interrupt on the foreground waiting Line without broadcasting by
  signal name; an accepted route with `dismissSource: true` dismisses only that exact originating
  Mount occurrence. The Game HUD shows Room descriptions and exploration. While a child Scene shows
  text, the Dialogue behind it cannot advance or be interrupted.
- `command-builder` belongs to the gameplay session. See
  [Command Builder](../ui/RMLUI_RUNTIME_UI.md#command-builder).
- The shell owns the menu stack, and clears it on return to title, Project reload and shutdown. Menus and
  their pause are never saved.

## Showing and hiding in Scenes

`SetLayout` in a Scene shows, swaps or hides a Layout. `none` is immediate. `fade` needs a duration, and may
wait and be skippable.

- During a fade, the new Layout already owns input and pause. The old one stays only as a picture and is
  removed at the end.
- A fade replaces only another fade on the same Mount. Skip, load and reset jump to the final state.
- A Transition Group accepts only `overlay` and `custom` slots with a `WorldOverlay` target. These move
  together with the world. HUD, menus and ActiveText stay outside.
