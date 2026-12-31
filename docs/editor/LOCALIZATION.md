# Editor Localization

Editor UI text and game text are separate systems. This document covers the editor's own text and which
of its translations have been reviewed. [Game text](#game-text) is covered briefly at the end.

## Locales

| Locale | Role | Status |
| --- | --- | --- |
| `en-US` | Source copy | `source` |
| `pt-BR` | Brazilian Portuguese, the only Portuguese variant | `machine-unreviewed` |
| `pseudo` | Bracketed text for finding missing strings and tight layouts | `pseudo` |

Status values:

- `source`: written directly for the editor.
- `machine-unreviewed`: machine translation that no fluent reader has checked. Good enough for
  development, but not final copy.
- `human-reviewed`: checked by a fluent reader and accepted for release.
- `pseudo`: development only, not a real language.

Update this table when a status changes.

## Files

Each locale has the same four files in `editor/src/renderer/i18n/locales/<locale>/`:

- `common.json`: shared actions and labels
- `menu.json`: the application menu, window controls and About dialog
- `settings.json`: the editor settings page
- `workspace.json`: everything else, including record editors, panels and the Command Palette

`resources.ts` beside them registers the files, and `language-types.ts` lists the languages. A new
language needs an entry in both.

## Conventions

- Put stable text in the locale files, starting with `en-US`. Add every new key to all locales in the same
  change. Text in an experimental UI may stay inline until the UI settles.
- Translate whole messages with values such as `{{projectName}}`. Never join translated fragments in code.
- Use i18next plural suffixes such as `_one` and `_other`, not conditions in code.
- Format dates, times, numbers, percentages and file sizes with the helpers in
  `editor/src/renderer/i18n/formatting.ts`.

`editor/src/renderer/test/i18n-resource-parity.test.ts` fails on missing or extra keys, changed
placeholders and incomplete plurals.

## Reviewing a translation

Before changing a status to `human-reviewed`, check that:

1. Terms such as project, entity, asset, layout, shader, package export and preview are used consistently.
2. The tone matches the source: short UI text, not marketing.
3. Labels next to shortcuts still make sense, because the shortcuts do not change.
4. Placeholders are unchanged and plurals are correct.
5. Buttons, menus, dialogs and panel tabs fit at normal widths.
6. Command Palette search terms include localized words and the English words worth keeping.

## Game text

The Localization workspace (`editor/src/renderer/editors/localization/`) edits the Project's own languages.
Its data model is `editor/src/shared/project-schema/authoring-localization.ts`.

- Translations are sparse. A language may name one parent, and a missing Message shows its parent's
  translation. Inherited text is read-only until the author creates an override for the whole Message.
- **Use source intentionally** counts as translated, not Missing, and can be inherited.
- Falling back to source text at runtime does not make a translation complete.
- A Dialogue Line's translation carries its own cue positions. They use the same text view as the Dialogue
  Editor (`editor/src/renderer/components/cue-text/`): select a mark, drag its boundary or move it with the
  arrow keys, or type Start, End and Order. What a cue does stays locked to the source Line: a Stage direction cue keeps its
  Camera, Node, values and timing, and its place in the source order. Editing the text
  moves positions with the words they mark. Missing, duplicate, out-of-range, reordered or overlapping
  positions are listed per cue with a repair action and block Reviewed until fixed. See
  [Dialogue](../engine/DIALOGUE.md#lines-choices-and-policy) for the rules.
- Compiling copies inherited Messages into each language, so Messages do not follow the parent language at
  runtime. The engine tries the exact language, then a less specific one (`fr-CA`, then `fr`), then the
  source text (`MessageRealizer` in `engine/src/core/message_realization.cpp`). Localized Assets,
  subtitles and fonts do follow the parent at runtime.
- A Project with unresolved Message references still opens, and Problems lists them. Play, Tests and export
  reject it.

For localized images, audio and video, see [Assets](../engine/ASSET.md#localized-variants).
