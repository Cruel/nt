# ActiveText markup (BBCode v1)

In Project YAML, write literal text as a bare string. Its brackets are literal.
For formatted inline text use `{ text: "Hello [b]world[/b]", markup: active-text }`.
Localized messages and Lua expressions also opt in with `markup: active-text`.
ActiveText tags are case-sensitive, balanced, and properly nested. Escape literal
brackets in ActiveText as `[[` and `]]`.
Message interpolation arguments are literal, not additional markup.

## Formatting

| Span                                     | Effect                                                                                                      |
| ---------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| `[b]…[/b]`, `[i]…[/i]`                   | Bold, italic (real faces when configured)                                                                   |
| `[u]…[/u]`, `[s]…[/s]`                   | Underline, strikethrough                                                                                    |
| `[font=family-id]…[/font]`               | Font Family ID in `typography.yaml`, or built-in `sys`                                                      |
| `[style=style-id]…[/style]`              | Text Style ID in `typography.yaml`                                                                          |
| `[size=24]…[/size]`                      | Integer pixel size, 4–512                                                                                   |
| `[color=#8fd8ff]…[/color]`               | RGB or RGBA hex (3, 6, or 8 digits)                                                                         |
| `[fx=material-id parameter=value]…[/fx]` | ActiveText Material, optional declared non-renderer-bound parameter operands; inner Material replaces outer |

Font Family IDs are not Font Asset IDs. Declare families with bare Asset IDs for regular and
optional bold/italic/boldItalic faces. Use `[b]` and `[i]` for variants. For example:

```yaml
# typography.yaml
fontFamilies:
  body:
    regular: body-regular
    bold: body-bold
defaultFontFamily: body
```

`[font=body][b]Title[/b][/font]` uses that family's bold face. See `reference/typography.md`
for the exact declarations. Old `[f=...]`, `[/f]`, and `project.yaml` `settings.text` are invalid;
move font configuration to `typography.yaml` rather than adding legacy aliases.

### Inline Image icons

`[icon=asset-id]` inserts an Image Asset as one text reveal unit. It is a void tag:
do not write `[/icon]`. Optional attributes are whitespace-separated, in any order:
`[icon=coin scale=1.25 align=baseline tint=current]`.

| Attribute | Valid values                                           | Default  |
| --------- | ------------------------------------------------------ | -------- |
| `scale`   | Finite number from 0.25 to 4.0                         | 1        |
| `align`   | `center`, `baseline`, `bottom`                         | `center` |
| `tint`    | `none`, `current`, or RGB/RGBA hex (3, 6, or 8 digits) | `none`   |

Use the Image Asset's ID, not a filesystem path. Duplicate or unknown attributes, missing
Assets and non-Image Assets are invalid. Icons are allowed in static Stage Text and Text
Style samples as well as interactive text. Localized Messages may reference different
Image Assets, and localized Asset mappings select the corresponding physical image.
Icon height is the enclosing font size times scale; width preserves the Image's
natural aspect ratio. Baseline alignment places the bottom on the baseline,
bottom alignment uses the line descender, and center alignment uses the font's
cap-height midline. Lines expand to contain taller icons. Inside `[fx=...]`,
icons inherit reveal and tint but are not warped by text shaders. Both Canvas
and World Stage Text, focused editor previews, and `noveltea render stage` /
`noveltea render text-style` support these tokens.
For a Lua text expression that constructs icon markup dynamically, declare each possible
Image Asset in `additionalDependencies.targets` as a record reference to `assets` so it
is included in runtime packages that exclude unused Assets. Interpolated Message arguments
remain literal and cannot inject markup.

## Interactive and pacing markup

| Syntax                             | Effect                                                             |
| ---------------------------------- | ------------------------------------------------------------------ |
| `[obj=id]…[/obj]`                  | Interactable Instance link; links cannot nest                      |
| `[speed 40]…[/speed]`              | Absolute reveal speed (1–1000)                                     |
| `[speed *2]…[/speed]`              | Relative reveal speed (0.1–10)                                     |
| `[pause 500ms]`, `[pause 1s lock]` | Timed pause, optionally locked                                     |
| `[wait]`                           | Wait for advance                                                   |
| `[fast]`                           | Immediately reveal the preceding text without crossing a hard stop |
| `[page]`, `[page 1s]`              | Page break, optionally timed                                       |
| `[nw]`                             | No wait; must end the text                                         |
| `[say="…"]…[/say]`                 | Spoken pronunciation of the span; display shows the inner text     |

`[say]` needs a nonempty double-quoted value, where only `\"` and `\\` are escapes. It may contain
formatting, but not another `[say]`, pacing tags, `[page]` or `[icon]`. It affects speech timing and
generated speech only, never the displayed text or Text Log.

Durations are positive, at most 60 seconds, with `ms` or `s` suffix. Stage Text and Text Style
samples accept formatting and Material spans only, not dialogue pacing, `[say]` or object links.
Composition String content inputs are literal plain text.

## Validation and preview

Run `noveltea validate --json` after editing. `rich_text.invalid_tag` means malformed markup,
an invalid operand, or an unresolved reference; `rich_text.invalid_material_tag` concerns a Material
span. Check the authored text and translations, including inline Dialogue/Scene/Stage sources.
Use `noveltea render text-style <id> --sample '[b]Sample[/b]' --output /tmp/text.png` to preview
static styling. For structured field shapes use the generated reference, not this markup table.
