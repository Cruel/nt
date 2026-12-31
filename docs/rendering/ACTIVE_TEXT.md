# ActiveText

How one line of Dialogue or Scene text is revealed, paged, clicked and saved, and how inline icons work.
For tags and their limits, see the author reference
[ActiveText markup](../../editor/agent-kit/technical/ACTIVE_TEXT.md). For fonts and glyph textures, see
[Fonts and Glyphs](FONTS_AND_GLYPHS.md).

## Markup

- `parse_rich_text()` in `engine/src/core/rich_text.cpp` is the only parser. Authors choose
  ActiveText with `markup: active-text`; all other text is escaped before it reaches the parser.
- Static text (Stage Text, Text Style samples, subtitles) rejects links, pacing tags and `[say="..."]`.
- `[say="..."]...[/say]` gives a span a spoken pronunciation override in ActiveText only. The operand must
  be a nonempty double-quoted Unicode string; literal `[` and `]` are allowed inside quotes, and only `\"`
  and `\\` escapes are accepted. Ordinary inner formatting (`[b]`, `[i]`, `[color]`, `[style]`, `[fx]`,
  etc.) is allowed; nested or misnested `[say]`, pacing tags (`[pause]`, `[wait]`, `[fast]`, `[nw]`),
  `[page]` breaks and `[icon]` are rejected inside `[say]`. Display, `strip_rich_text_tags()`, TextLog and
  Dialogue Window show only the inner displayed text.
- `extract_spoken_text()` in `engine/include/noveltea/core/rich_text.hpp` projects the spoken string
  (substituting `[say]` operands and omitting `[icon]` placeholders and non-spoken markup) together with
  phrase-level mappings from spoken byte/grapheme ranges back to displayed grapheme ranges using
  `libunibreak`.
- An inner `[fx=...]` replaces the outer Material completely. It does not add to it.
- Effects such as wave and shake are Materials that use text shaders. There are no effects in C++.
- Shaping stops wherever markup starts or ends, so one ligature never covers two styles, links or pauses.

## Playback

`update_active_text_playback()` is a pure function: previous state plus input gives the next state. The
focused typography preview uses the same function, so preview and game agree. Default times are in
`ActiveTextPlaybackConfig`.

- `[speed *2]` multiplies the base rate. `[speed 60]` replaces it.
- The player's reveal speed setting changes the base rate, so it does not change absolute speeds.
- Punctuation adds short soft pauses, set by `sentence_pause_seconds` and `clause_pause_seconds`.
- `[pause]` without `lock` is also a soft pause. A click ends it and reveals on.
- Instant reveal skips soft pauses, but not `[wait]` or locked pauses.
- `[fast]` reveals the text before it at once, but never past a `[wait]` or locked pause.
- Skipping passes a locked pause only when the caller says the line was already seen.
- Time stops while gameplay is paused.
- New text fades in, and old text fades out before the box is empty. The continue marker appears only
  when a click would do something.

### Text driven by a Voice

A Voice with matching [speech timing](../engine/ASSET.md#speech-timing) paces the text it covers. Each frame
`GameHost::line_voice_position()` maps the
[Voice Playhead](../runtime/AUDIO_PLAYBACK.md#voice-playhead-and-dialogue-voice-serialization) to a displayed
position, and the presenter follows it. Between two markers the text moves evenly. Markers at one position hold
it, and markers at one time reveal a burst.

- Inside the span, rates, soft pauses and punctuation pauses do nothing. Text outside it has ordinary pacing.
- The first frame of a Line reports progress 0, so a Voice at the start begins before the first letter shows.
- Without matching timing, without a playhead, or with the player's **Synchronize text to voice** off, the text
  uses ordinary pacing from where it is. It never waits for a Voice that cannot report a position.
- Clicks, instant reveal, `[fast]` and Skip still reveal ahead. Text never moves back: after a backward seek or
  a late start it waits until the Voice passes it.
- `[wait]`, locked pauses and pages hold the text while the Voice plays on. On release the text catches up to
  the Voice, or to the end of the span if the recording is over, but not past the next stop. Validation warns
  about such stops with `speech.voice.hard_stop`.
- Gameplay pause freezes the text even if the recording keeps playing.
- If the next recording is queued, the text waits at its start until the current one ends.
- After a stop, a pause or a jump of more than 250 ms, the text has missed cues. The presenter sends them with
  `skipping`, which drops disposable effects, and with `keeps_voice`, which still queues synchronized Voices.
  Clicks send both too. Semantic Skip sends only `skipping`.
- While recorded audio is replayed the presenter sends no progress and shows what the session has accepted.

### Speech blips

Text Styles (`typography.yaml`) may configure an optional `speechBlip` default (audio Asset, gain,
grapheme cadence, minimum playback interval, pitch jitter, and whitespace/punctuation filtering).
Characters may override `dialogue.speechBlip` or disable inherited blips with `{ enabled: false }`.
Both Dialogue speakers and Scene narration resolve blips through `resolve_speech_blip()`.

- `step_active_text_speech_blip()` in `engine/src/active_text_playback.cpp` is pure and disposable.
  It uses an isolated RNG state (never touching gameplay RNG) and emits at most one blip per update
  even on large frame deltas; missed blips are discarded permanently.
- Blips suppress during soft/locked pauses, `[wait]`, Semantic Skip, instant reveal, click-to-reveal-rest,
  gameplay pause, muted player `speechBlipVolume` or SFX volume, and any active Line-associated Voice
  (including silent gaps inside a recording and `speechSync: false` barks, resuming cleanly once a
  bark ends while ignoring unrelated speakers).
- Blip gain multiplies `config.gain * speechBlipVolume` on `AudioBus::Sfx`. Projects without
  configured blips incur zero blip asset requests, leases, or per-frame audio overhead.

The headless `FastForward` runtime input moves the story. It does not control this playback.

## Clicks

`ActiveTextPresenter::activate()` handles a click on the text in this order:

1. Ignore it during a locked pause, while gameplay is paused, or in the update that turned a timed page.
2. On a link, select that Interactable. It must still be visible and enabled in the Room or inventory.
3. While text is appearing, including a soft pause, reveal up to the next `[wait]`, locked pause or end of page. The same click
   never also continues.
4. At a page break, turn the page. A page timer and a click never turn two pages in one update.
5. Otherwise, send `ContinueInput` to the runtime session.

A page timer starts only when the page is fully revealed. `[nw]` at the end sends Continue without a click,
but only when the runtime session allows it, and only once.

## Progress and saving

The presenter reports the revealed fraction and page with `AdvanceDialogueRevealInput`. The Dialogue state
saves only that. Pause timers, page timers and layout are rebuilt after a load, rollback, resize or locale
change.

- Saved progress counts code points across all pages. Playback counts graphemes, meaning visible
  characters. `remap_active_text_progress()` converts through the text that was actually revealed. A
  ratio of lengths would skip a pause after a combining mark.
- Losing the presenter must never change the story.

The TextLog is drawn by RmlUi. It keeps bold, italic, underline, strikethrough, colors, icons and the look of
named styles. It drops links, font and size tags, Materials and pacing. The code is in `runtime_ui_data_model.cpp`.

An icon in the TextLog reserves its space at once, but loads its image only while it is on screen. RmlUi has its
own texture cache, so `reconcile_history_rml_paths()` must release each image that no text uses any more.

## Layout and drawing

- `ActiveTextPresenter::refresh_layout()` shapes the whole page before any of it appears, so words do not
  move while they are revealed.
- `RuntimeUI` refuses to start without the renderer's text shaper.
- Prefetch requires the regular face of each family that the text uses, its explicit Materials and
  packaged icons before the new text is published. An unknown font or invalid Material is an error.
- Each glyph carries its reveal progress, line and cluster index. Text shaders read them. See
  [Shader](../engine/SHADER.md#activetext).
- If a Material cannot be bound, ActiveText falls back to the built-in text Material and reports it.

## Inline icons

`[icon=asset-id]` becomes one U+FFFC character with its own run. It counts as one unit for reveal and
page length.

- It is its own shaped span. It skips font shaping and fallback, but takes part in bidirectional ordering
  and line breaking.
- Its size comes from the compiled image dimensions, so the space is right before the texture arrives.
- `center` uses half the cap height. A face without a cap height uses 70% of its ascender. The line grows
  when the icon is taller.
- Icons draw through the normal textured quad program, after shadows and before underline and strike.
  Clipping, tint and reveal apply. Text Materials do not deform them.
- The image follows the text locale, including localized Asset mappings.
- A missing icon in ActiveText leaves its space and warns once per Asset. In Stage Text it rejects the new
  Stage, and the previous one stays.
- Icons built by Lua must be listed in `additionalDependencies`, or an export that drops unused Assets
  leaves them out.
