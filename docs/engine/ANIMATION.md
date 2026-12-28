# Animation and Stage video

An **Animation** is a reusable record that plays raster frames or a range of a video. A **Stage video** plays a
Video Asset directly on a Stage Node, without an Animation. Animations are silent. A Stage video can opt into its soundtrack with
[`visual.audio`](../runtime/AUDIO_PLAYBACK.md#stage-video-audio).

- Record shape and limits:
  [`authoring-animations.ts`](../../editor/src/shared/project-schema/authoring-animations.ts)
- Encoding and caching: [Video preparation](../editor/MEDIA_TOOLS.md)
- Decoding and drawing: [Prepared video playback](../assets/NATIVE_VIDEO.md)
- Phase, clocks and finite operations at runtime:
  [Animation and tweening](../rendering/ANIMATION_AND_TWEENING.md)
- Videos with sound: [Cinematic playback](../runtime/CINEMATIC_PLAYBACK.md)
- Moving a Node, not its picture: [Motion Track](MOTION_TRACK.md)

## The record

An Animation has one logical canvas, one or more **motions**, and a default motion.

- A **sprite motion** is a list of Image Assets, each shown for a whole number of milliseconds. One frame is
  enough.
- A **video motion** points at a Video Asset. It may set a source range and a `frameSampling` policy: keep
  the source timing, resample to a frame rate, or keep a percentage of frames.
- **Markers** name points in a motion. `start` and `end` always exist and cannot be redefined. Markers never
  trigger gameplay.

Rules:

- An Animation holds no gameplay state, no placement, no Material and no loop policy. Those belong to
  whatever uses it.
- It names Assets and semantic settings only, never a prepared file or codec.
- Range, sampling and canvas are applied at runtime to one shared encode. Changing them must not encode
  again.
- The picture keeps its shape and is centered in the canvas. The canvas sets the logical size, whatever the
  size of the encoded video.
- Languages are handled by the Assets. The active language picks the file for loading, drawing, masks and the
  end of a finite motion.
- A new Animation has an empty `default` motion. It can be saved with a warning, is left out of the compiled
  Project, and cannot be used as a Visual. An Animation where only some motions are empty is an error.

## Using it as a Visual

Stage Nodes, Interactables and Character layers can show an image or an Animation. Without a motion ID they
use the default motion. `playback: null` means loop at normal speed from the start, on the default clock.
Otherwise the policy sets once or loop, speed, clock, first marker and an optional loop range between two
markers.

- A loop range needs looping, and its end must come after its start. Anything before the range plays once.
- Playing once holds the last frame.
- Only the first frame or video sample must load before the picture appears. Later video samples load as they
  are needed.
- A Character clip's own Visual must have `playback: null`, because the clip controls its timing.
- Rectangle Hotspots on an Interactable can follow a motion with `motionTracks`. They use the same phase as
  the picture on screen.

A `visual-alpha` Hotspot uses the coverage of the frame on screen, for images, sprites and transparent videos.

Lua can choose another motion for an Interactable definition or instance with
`noveltea.presentation.set_motion_selection` and `clear_motion_selection`. The instance wins over the
definition, and owners rank as they do for Material selections. An invalid choice changes nothing. Saves keep
the choice and its policy, never the frame, position or decoder.

### Finite motions

`PlayMotionOperation` shows another motion once on an Environment, Interactable or Character layer, and then
returns to the original. `TransitionMotionOperation` plays a motion on the way to one that is already
committed in the snapshot.

- They play once, never loop, and follow the usual operation rules for replacing, skipping and checkpoints.
- The first sample is loaded before the operation starts. It completes only when the last sample is really on
  screen. A decoder reaching its end, or an old frame, is not completion.
- Video length comes from the prepared video list, also after a load or reset.
- While one runs, direct playback controls on that target are refused.

## Direct Stage video

A Stage Node can show a Video Asset with its own start, end, autoplay, speed and loop settings. By default it
plays and loops at normal speed.

- Start and end are source milliseconds, and the end is exclusive. An empty end means the end of the source.
- With autoplay off it holds its first picture. Without looping it holds its last.
- Each placement has its own clock and shares the prepared picture.
- **Transparency** is `auto` (use the video's own alpha), `opaque` (ignore it), or `external-mask`. A mask is
  an Image Asset, using its brightness and alpha, or a grayscale Video Asset of matching length. Changing the
  mask does not encode the picture again.
- **Filtering** is `linear` or `nearest`, and only affects drawing.

In the editor, Stages with videos open on a still frame. The transport bar plays or scrubs the selected video
without changing its authored settings, and **Play All** plays the whole Stage. **Create Animation from
Video** replaces the Visual of one Node with a new Animation in a single undo step, keeping its other
settings. The Animation is silent, so an `audio` block is dropped.

## Video markers and Replace Source

A Video Asset can have `videoMarkers`, with different times for some languages in `videoMarkerOverrides`.

- A language without its own time uses its parent language, then the base time.
- Marker times are on the source timeline. A trimmed placement shifts them by its start.
- A marker on the Animation motion wins over a Video Asset marker of the same name.
- Export works out inherited times before it leaves out unselected languages.
- Removing a shared marker keeps its overrides visible, so the author can reset them or restore it.

**Replace Source** changes the file and keeps the Asset's identity, uses, encoding settings, subtitles and
markers. Late results for the old file must never be published over the new one. Markers, trims or ranges that
no longer fit stay editable and are reported. They block export only where the output needs them.

## Raster import

**Import Animation…** creates an Animation from an image sequence, a GIF or an APNG (`.png` or `.apng`). The
code is `editor/src/main/services/raster-animation-import.ts`, and limits are in `raster-import-limits.ts`
beside it.

- Sequence images are ordered by name and must be the same size. Each starts at 100 ms.
- GIF and APNG delays are kept, rounded to at least 1 ms. A zero delay uses the default. The file's loop count
  is ignored.
- Every frame becomes a full-size PNG Image Asset. The originals are kept as binary source Assets, which
  packages leave out by default.
- Files and records are added in one step, so Undo and Redo treat the import as a whole.
- The record's `import` field stores where the frames came from. It is not used for playback, and nothing
  re-imports automatically.

## Checking a change

- `noveltea_asset_tests`: loading the first sample, readiness, finite motions
- `noveltea_render_backend_tests`: phase, revisions, clocks, playback controls, transparency
- `noveltea_presentation_tests`: finite operation rules
- `noveltea_content_tests`: prepared video lists in packages
- `raster-animation-import.test.ts` in `editor/src/renderer/test/`: import
- Feature Lab: **World Composition** for shared Animations and videos, **Hotspots & Cursors** for motion
  selection
- Whole packages: [Prepared video playback](../assets/NATIVE_VIDEO.md#checking-a-change)

## Stage playback controls

A Scene `stage-playback` Event or the Lua handle from `noveltea.presentation.stage_playback(slot, address,
options?)` controls one video or Animation on a mounted Stage. The commands are in
[`stage-playback.ts`](../../editor/src/shared/project-schema/stage-playback.ts) and `StagePlaybackHandle` in
`engine/contracts/lua-api.json`. The target uses the same `slotId` and `address` as Model playback. The owner
defaults to the current Room.

### Taking control

- The first command that succeeds makes the occurrence *controlled*. Getting a handle, reading its status or
  a refused command leaves its autoplay alone.
- Stop, Restart and reaching the end keep control. It ends when the owner expires, the Stage is unmounted, or
  the target or its Visual is replaced.
- Replacement or removal makes the handle invalid. Its waits resolve as `replaced` and do not move to the
  new occurrence.
- A continuous Stage keeps its original owner across Room changes, even if another slot refers to it.
- A finite operation excludes direct control.
- A refused command changes nothing. In Lua it returns false or nil with a diagnostic.

### Commands

- A range is a non-empty, end-exclusive part of the motion or trimmed placement, in whole milliseconds.
  Setting it moves playback to its start. Seek times count from there.
- Frame zero is the first frame that overlaps the range, even partly. Indexed video uses real sample
  lengths. Video without an index refuses frame commands.
- Speed must be above 0 and at most 64.
- Stop holds the start. Restart plays from the start. Play resumes, or starts over after the end.

### Waiting

A `stage-playback` Event can wait straight after its command, and a later `wait` Event with
`waitKind: "playback"` can wait on a Stage occurrence or an earlier `play-video` Event. Lua has the matching
`wait_for_*` methods, which return `(ok, err, outcome)`.

- Waiting for completion needs looping off, and waiting for a loop needs it on.
- Waiting for a position or marker ends when playback reaches or passes it, including by seeking.
- A command that would make a wait impossible is refused, such as turning looping on during a completion
  wait. Use `cancel_waits` first, or `stop`.
- The outcome is `completed`, `skipped`, `stopped`, `replaced`, `cancelled` or `failed`. A Scene continues
  after all of them, and reports a warning for `failed`.

### Callbacks

`:on(event, callback, options?)` calls a function that must not yield. `options` can set the owner and, for
`marker`, one marker name.

- Markers from the Video Asset and the motion fire in order of time, then ID, across loops and dropped frames.
  At most 64 missed loops are replayed.
- Seeking and changing the range never fire the markers or loops they skip, but still end waits they reach.
- Callbacks stop when their owner expires or the playback is replaced or rebuilt.
- An error in a callback is a warning, `playback.callback_failed`.
- Callbacks are never saved. Register them again in `on_ready` or later code.

### Saving

A controlled occurrence stores `controlledPlayback` in its `stageNodes` record: position, speed, looping,
paused or stopped, and range. Without it, playback is ambient and may restart after loading. Loading and
rollback show the saved position and resume only what was playing. They never restore a decoder, a handle or
running Lua.
