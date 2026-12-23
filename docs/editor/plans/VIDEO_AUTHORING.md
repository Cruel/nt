# Video authoring plan

These decisions are part of [video authoring specification #866](https://github.com/Cruel/nt/issues/866).
See the [audit](../../archive/reports/VIDEO_AUTHORING_AUDIT.md)
for the measured baseline and [Animation](../../engine/ANIMATION.md) for current playback.

## Import and editing

Follow [direct Video Asset placement](../../adr/0020-video-assets-and-playback.md) and
[shared video preparation](../../adr/0021-video-preparation.md). Keep the Source Video
authoritative. On import, reuse a compatible source or cached result when possible.
Otherwise queue Web-compatible preparation even for unused clips. Prioritize visible and
requested clips.
Use a configurable local editor resolution ceiling, initially 720p. Preserve aspect ratio, source
timing and transparency. Never upscale a smaller source.

Until the prepared picture is available, show the first-frame thumbnail or a neutral placeholder
with a video icon and status. Keep the Stage editable, including selection, transforms, the
Inspector, Undo, Redo and Save. When preparation finishes, replace only the visual content.

Show aggregate progress in the status bar and per-job progress, elapsed time, cancellation and
retry in Background Tasks. Show the affected Asset's status in the Project Explorer and Inspector.
Failures preserve the Asset and its placements. Show an error placeholder, report the cause in
Problems and offer Retry and Replace Source.

### Background processing

Start with software encoding. Default to one background encoding job at a time with
limited CPU use. Offer Low, Balanced (default) and Maximum resource settings, plus a
global **Pause Background Processing** action.

- Cancelling preparation keeps the Asset and placements. Show **Preparation Cancelled**
  with a **Resume** action. Reopening a Stage leaves cancelled work alone. Play and
  Export can offer to restart preparation when they need that video.
- Allow immediate editor shutdown. Terminate unfinished encodes cleanly and requeue
  interrupted work when the Project reopens. Retain completed results and distinguish
  interrupted jobs from deliberate cancellations.
- Wait briefly for settings edits to settle before preparing a replacement. Cancel
  obsolete work only when no other request needs it. Continue showing the previous valid
  picture while its replacement is prepared. Export-only changes leave editor media alone.

## Stage placement and playback

Accept a Video Asset directly wherever a Stage Node supports an Image or Animation visual,
including Compositions, 2D Canvas Stages and flat surfaces in 3D World Stages. Dropping a
video creates an editable node immediately. Derive its initial size from source display
dimensions, fitting inside the Project reference resolution without stretching or upscaling.
The prepared picture arriving never changes the node's bounds.

Each placement plays silently and independently, even when several share one Prepared Video.
Default to autoplay and looping at 1× speed over the whole video. With looping disabled,
hold the last frame at the end. Authors can trim the start and end per placement without
changing the Video Asset or encoding again.

Stage editing shows a still frame by default. Offer play, pause, scrubbing and frame stepping
for the selected video, plus **Play All** to preview the Stage in motion. These controls leave
authored settings unchanged. Full game preview follows the authored playback settings.

Offer **Create Animation from Video** on the Video Asset and on a video Stage Node. Reuse
the existing Video Asset and prepared media. From a node, create the Animation and switch
that node's visual reference in one undoable edit, preserving its placement, trim and playback
settings. Other placements remain independent.

## Cinematic Playback

The **Play Video** Scene Event and its Lua equivalent take a Video Asset directly.
Each cinematic belongs to its initiating Scene Invocation by default and stops when that
invocation ends. Authors can choose a longer-lived owner. Stage playback follows its
Stage occurrence and the Stage's continuity policy.

Allow concurrent cinematics with independent playback, presentation order and audio
controls. When one ends, keep any pauses or volume reductions requested by the others.

- Default to fullscreen **Fit**, preserving aspect ratio with letterboxing as needed. Offer
  **Fill** with cropping, **Stretch** and a custom screen rectangle. Allow a background color
  or transparency to reveal the underlying Stage.
- Pause existing music and ambience by default. Offer ducking or uninterrupted playback.
  Give cinematic audio an independent volume control and allow muting embedded audio per Event.
- Default to allowing a deliberate skip. Authors can require a previous viewing or disable
  skipping. Only the foremost cinematic designated for player interaction receives the
  skip action. Authors can exclude background cinematics from player controls. Skipping
  completes the Event normally. Restore prior presentation and audio on completion or skip.
- Gameplay pause freezes picture and audio together. A blocking cinematic defers saves
  until the next valid checkpoint after it ends. Restoring the preceding checkpoint
  restarts the cinematic.
- Asynchronous cinematics allow checkpoints during playback. Save, Load and Rollback
  preserve playback position and settings, restoring audio and subtitles in sync with
  the picture. A looping background cinematic must never indefinitely defer saves.

Resolve the picture, audio and subtitles independently through Project locale fallback.
Support embedded audio or a separate Audio Asset. Reuse the same prepared picture across
languages when only the soundtrack or subtitles differ.

Associate optional localized subtitle tracks with the Video Asset. Import SRT and WebVTT
and render through NovelTea's text system with player controls for visibility and appearance.

## Scene and Lua playback controls

Use the same controls for direct Stage videos, video and sprite Animation motions, and
Cinematic Playback wherever applicable. A Stage target identifies one Stage Node occurrence.
For a cinematic, the Scene target identifies the Playback Instance started by an earlier
**Play Video** Event. Provide target pickers in Scenes and playback handles in Lua.

- Offer Play, Pause, Resume, Stop and Restart. Stop returns to the initial frame. Restart
  begins playing again immediately.
- Support seeking by time, frame or named marker where available. Allow changing the
  playback range, loop setting and positive speed. Time is relative to the selected range.
  For a 30–45 second clip, seeking to 5 seconds shows source time 35 seconds. Show source
  timestamps alongside clip time when editing trims. Defer reverse playback.
- Allow cinematic volume and mute changes during playback.
- Expose position, duration, current frame, playback state, speed and looping to Lua.
- Allow Lua subscriptions for start, pause, resume, marker reached, loop completion,
  playback completion, stop and failure. Disconnect subscriptions when their owner expires.
- Play can run asynchronously. Default **Wait for Completion** on for cinematics and off
  for Stage visuals. A later Event or Lua call can wait on the same Playback Instance.

For explicitly controlled Stage playback, restore the position, playback state, speed,
range and loop settings across Save, Load and Rollback. Ordinary ambient autoplay may restart.
Keep cinematic checkpoint behavior separate as described above.

### Waits and interruptions

**Wait for Completion** requires non-looping playback. Flag invalid combinations in the
editor. **Wait for Loop** resumes at the end of the current iteration while playback
continues. **Wait for Position** resolves when playback reaches or passes a time or marker.

Reject changes that would invalidate an active wait, such as enabling looping during a
completion wait or trimming away an awaited marker. Preserve playback state and diagnose
the conflict. Authors can explicitly cancel the wait or stop playback first.

End pending waits immediately when the targeted instance ends or disappears. Lua can
distinguish `completed`, `skipped`, `stopped`, `replaced`, `cancelled` and `failed`.
Scenes continue by default on intentional interruption and report unexpected failures.
A replacement instance never inherits waits for its predecessor.

### Playback Markers

Edit named markers in the Video Asset Inspector timeline. Share their names across placements
and localized variants, with optional timing overrides per variant. Validate missing and
out-of-range markers during authoring and export. Expose them to Scene and Lua seeks and
waits. Animation motions can add their own markers.

Deliver markers crossed during normal forward playback even when rendering drops
frames. Seeking fires no crossed marker events, but satisfies position waits at or before
the destination.

## Play and export

Play uses editor media by default with an explicit export-quality option. Start without waiting
for videos used only later. Offer two policies for unavailable videos independently of quality.

- **Wait when needed** (default) prioritizes preparation when gameplay reaches the video.
  Pause gameplay with a loading indication while the editor remains usable.
- **Use placeholders** keeps gameplay running with clearly indicated simulated playback.
  Use authored timing for position, markers and completion. This mode is for editor testing
  only.

Export runs in the background. Join matching work already in progress and prioritize distinct
required outputs. A failed required video blocks export. Package only required runtime media.
Simulated playback and placeholders cannot satisfy an export requirement.

## Encoding settings

Project defaults apply unless the Video Asset overrides them. Optional platform overrides take
precedence for that target. The Inspector should show the effective values and their origin.

- Default to lossy color at High quality. Offer Low, Medium, High and Very High presets and
  a separate Lossless option. Explain that lossless encoding preserves the picture supplied
  to the codec after any resizing or color conversion.
- Manage keyframe spacing internally. Favor responsive seeking in the editor and smaller
  files for distribution.
- Default the maximum encoded size to the Project reference resolution. Offer source size,
  2160p, 1440p, 1080p, 720p, 480p and custom bounds. Fit within the maximum while preserving
  aspect ratio. A higher override can preserve detail for zooming. Changing the encoded size
  leaves authored placement and canvas geometry intact.
- Working previews respect both the Asset limit and the editor ceiling. They can use faster
  compression while preserving authored timing and transparency. Export-quality preview
  uses the selected distribution settings.
- Keep alpha lossless by default independently of color compression. Automatic uses embedded
  transparency when present. Opaque discards it. External Mask takes a static Image Asset
  or a grayscale Video Asset. Report incompatible mask timelines before export.
- Show estimated sizes separately from actual cached sizes per profile. **Prepare for Export**
  lets authors build and inspect the selected result without exporting a whole game.

## Display settings

Default Video Assets to Linear filtering and offer Nearest. Changing the filter affects
how the picture is drawn and requires no new encode.

## Cache and replacement

Retain verified results across restarts in a disposable local cache with a configurable disk
budget and a manual clear action. Evict obsolete versions first and protect active files.
Reuse results by verified source and effective output requirements across editor previews,
repeated exports and platforms. Prepare a distinct output from the source only when needed.
After a changed source is admitted, regenerate affected outputs, preserve placements and playback
settings, and diagnose any trims or markers outside the replacement's timeline.

## Acceptance checks

- Import a 20-second clip that requires conversion and immediately drop it onto a Stage.
  Verify that the rest of the Stage renders and selection, transforms, Undo, Redo and Save
  work during encoding. Let preparation finish during a drag and check that the gesture,
  selection and bounds survive.
- Reopen the Stage, trim a second placement, preview the Scene and run Play using the same
  editor profile. Check that none of these actions starts another encode for ready media.
- Cancel one import and interrupt another by closing the editor. Reopen the Project and
  verify that only interrupted work resumes automatically.
- Check both Play policies with a pending video. Compare marker delivery and completion
  with prepared playback. Verify that export always requires real media.
- Export twice, then export to another platform with identical requirements. Check that
  existing results are reused. Change one platform's output settings and verify that only
  the affected output is prepared again.

## Deferred work

- [Investigate pixel-perfect video for pixel art](https://github.com/Cruel/nt/issues/865)
  separately, including exact source color and resolution preservation.
- Leave room for hardware encoding and evaluate it after measuring the software pipeline.
- Defer reverse playback.
