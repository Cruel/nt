# Layouts, Typography, Materials, and Localization

Read this guide for runtime UI ownership, typography configuration, Asset/Material/Shader identity,
and localization rules. Exact schemas and contracts live in:

- [`../reference/records/layouts.md`](../reference/records/layouts.md), [`../reference/typography.md`](../reference/typography.md), [`../reference/localization.md`](../reference/localization.md), [`../reference/records/assets.md`](../reference/records/assets.md), [`../reference/records/materials.md`](../reference/records/materials.md)
- [`../reference/rmlui-data-model.md`](../reference/rmlui-data-model.md) — generated `noveltea` model roots, projections, callbacks, and `nt-*` components
- [`../reference/materials.md`](../reference/materials.md) — generated Material roles, parameters, and samplers
- [`../system-layouts/manifest.json`](../system-layouts/manifest.json) — authoritative built-in System Layout roles, contextual Layouts, and baseline RCSS cascade

## Layouts and ActiveText host ownership

- A **Layout** is a directory record (`records/layouts/<id>/layout.yaml` plus companion files when
  `sourceMode: file`; never leave unused companion files on disk when `sourceMode` is `asset` or
  `none`).
- System Layout overrides are **behavioral replacements**, not visual skins: preserve the needed
  data-model bindings, callbacks, focus behavior, custom components, and Lua from the built-in
  source listed in [`../system-layouts/manifest.json`](../system-layouts/manifest.json).
- ActiveText host routing depends on presentation role: `scene-text` hosts Scene text, `dialogue`
  hosts active Dialogue lines, and `game-hud` hosts otherwise. Do not remove `<nt-active-text>` from
  the owning role document.
- Contextual Layouts (Verb Menu, Inventory, VN controls) are distinct from System Layout Roles.
  Activation-triggered Layouts receive an immutable Trigger Context via `Game.mount_context()`;
  always provide a pointer-less fallback for non-contextual mounts.
- Detailed RmlUi/RCSS/Lua rules live in [`../technical/LAYOUTS.md`](../technical/LAYOUTS.md),
  [`../technical/RMLUI.md`](../technical/RMLUI.md),
  [`../technical/RMLUI_CUSTOM_COMPONENTS.md`](../technical/RMLUI_CUSTOM_COMPONENTS.md),
  [`../technical/RMLUI_DATA_BINDING.md`](../technical/RMLUI_DATA_BINDING.md), and
  [`../technical/RMLUI_LUA.md`](../technical/RMLUI_LUA.md).

## Typography and ActiveText

- `typography.yaml` (separate from `project.yaml`; `settings.text` is invalid) owns **Font
  Families** (referencing bare Font Asset IDs for regular/bold/italic/boldItalic faces) and reusable
  **Text Styles**.
- Inline formatting uses ActiveText BBCode (`markup: active-text`); bare YAML strings are literal.
  Check [`../technical/ACTIVE_TEXT.md`](../technical/ACTIVE_TEXT.md) for tags, `[icon=asset-id]`,
  pacing rules, and static Stage Text restrictions.

## Assets, Shaders, and Materials

- **Assets** are imported media/resource identities (`image`, `audio`, `video`, `font`, `model`,
  `text`, `data`). Preserve full import/provenance metadata.
- **Materials** are semantic rendering records rooted in engine presets or another Material.
  Project shader code lives under `shaders/` (not a record or Asset).
- For shader authoring invariants (premultiplied alpha, `#include`, sampler/attribute ceilings,
  ActiveText per-glyph rules) see [`../technical/SHADERS.md`](../technical/SHADERS.md); for exact
  preset parameters and reserved inputs see [`../reference/materials.md`](../reference/materials.md).

## Localization preserves semantic identity

- Localization keys off stable **Message IDs**, never matching source prose. Target translations are
  sparse and inherit along `locale → parentLocale → sourceLocale`.
- Managed localizable Lua/RML edits require explicit `noveltea localization sync` (or `reconcile`
  when ambiguous); passive `validate` never mutates tracking.
- A Dialogue Line's cues are declared once in the Dialogue. Each translation may place them at its own displayed
  `start`, `end` and `order`. Keep the order of point cues, because translations may not change it.
- Localized media (Images, Audio, Video) keeps the base Asset ID in gameplay/presentation and swaps
  physical realizations by locale. `AudioPurpose::Voice` resolves `voiceLocale → textLocale →
parentLocale → sourceLocale`; cinematic subtitles resolve independently along the Project locale
  fallback chain.
- Engine-owned player text lives in a reserved Message namespace; projects may override defined
  system Messages without creating unrelated IDs in that namespace.
