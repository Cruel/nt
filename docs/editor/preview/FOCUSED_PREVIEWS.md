# Focused Previews

A focused preview shows one record, such as a Room or Layout, without running the game. The engine draws it
from a document prepared for that record. This reference covers how documents are prepared, published and
played. The messages are in [Engine preview communication](ENGINE_PREVIEW_COMMUNICATION.md), and viewport
editing is in [Stage viewport](STAGE_VIEWPORT.md).

## Which route a preview uses

| Route | Records |
| --- | --- |
| Focused document: `DerivedPreviewPane` with `root` | Room, Stage, Composition, Layout, Text Style, Dialogue speech, model Asset, model Character, 3D Material |
| Standalone document: `DerivedPreviewPane` with `previewDocument` | Scene, Dialogue, layered 2D Character |
| Browser renderer | [2D Materials and shader source](MATERIAL_PREVIEW_RENDERER.md) |

Use the focused route for anything new. The standalone route (`load-preview-document`) stays only for the
records listed.

## From edit to picture

1. `DerivedPreviewPane` submits what it wants to `FocusedPreviewFreshnessCoordinator`.
2. The adapter in `focused-preview-adapters.ts` calls `nativeProjectPrepareFocusedWorking()` for the current
   working revision. `tools/project_authoring/native_focused_preview_preparation.cpp` builds the document, and
   `native_focused_room_projection.cpp` beside it builds Rooms. `noveltea render` uses the same code.
3. Main registers the files with `EnginePreviewServer` and returns the document and its resource manifest.
4. `apply-focused-editor-document` sends both. `web/widget.html` downloads the files, checks their size and
   SHA-256, and publishes them all or not at all.
5. `FocusedPreviewPresenter` (`engine/src/host/focused_preview_presenter.cpp`) prepares the new picture beside
   the old one, then swaps them.

### Deciding what is current

The coordinator alone decides whether a result is still wanted.

- One apply runs at a time and only the latest request waits behind it.
- An edit affects a preview if it touches the old **or** the new dependency graph. Otherwise removing a link
  would leave a stale picture. See the [dependency graph](../project/AUTHORING_DEPENDENCY_GRAPH.md).
- A result counts only for the same Project, record, lease and sequence number. The number belongs to the
  iframe, not the editor tab, so it keeps rising when another tab takes over.
- The widget cancels old downloads as soon as a newer request arrives, before the queue reaches it.
- `superseded` means a newer edit overtook preparation. Keep the old picture and continue.
- A failure is not retried until something changes. Focused applies may take 30 seconds.
- An unrelated broken record does not block a preview. A problem inside the preview's own dependencies does, and
  so does one that cannot be tied to a record. Rename, delete and repair always need a complete graph.

### Publishing safely

- Do everything that can fail first: files, Lua, documents, Materials, shaders. The swap itself must not be able
  to fail. `MandatoryPublicationScope` holds the new assets and drops them if preparation fails.
- After a failed edit, the last good picture stays. A record shown for the first time stays hidden until it
  succeeds.
- Resolve Materials against the new document, never the previous one.
- Success also removes any standalone document in the same iframe, or it would cover the new picture.
- The previous Layout's RmlUi document may be destroyed after the new Lua environment is active. A patch in
  `cmake/patches/` makes its listeners keep their own Lua state. Losing it crashes every preview in the renderer.
- RmlUi needs `scheme://path` for documents held in memory. Convert only when calling RmlUi. Asset IDs and
  manifests keep `scheme:/path`.

### Files in the manifest

`editor/src/shared/focused-preview-contracts.ts` and `engine/src/core/editor_runtime_protocol.cpp` share the document shape and size limits.
Change both together.

- Project images and similar use `fetchUrl` with a `noveltea-asset://` address. Compiled shaders and prepared
  media use `fetchProjectRelativePath`. Neither field reaches the engine.
- A compiled shader is accepted only if its fingerprint matches the current source.
- A video is one prepared stream with a width and height, never a list of frames or the original Asset.
- A file that the document needs but the manifest lacks rejects the document.

## Layout environment

A Layout preview carries its display settings with it: resolution, scale policy, bar color and accessibility
limits. They are applied together or not at all. Changing the display profile in the editor sends the Layout
again; there is no separate command. No other kind of record carries this. The standalone route follows the same
rule and restores the previous settings before showing another kind of record.

Buttons in a focused Layout run in its own Lua environment with the `GameplayLayoutEvent` permissions. Layout
State works. Other game changes and shell commands are blocked.

## Rooms and Hotspots

- The document always contains the Room's complete stack of Stages, even if it is empty. Slots may repeat a
  Stage.
- Clicking picks a mounted Stage, and double-clicking opens it. Room picking never moves anything. Where Stages
  overlap, the topmost visible pixel wins and transparent areas let the click through. If transparency is
  unknown, the area counts as solid.
- An inline Stage is edited in the Room tab with the ordinary Stage editor. Its ID is `room:<room>:<stage>`, and
  it saves with the Room.
- Hotspots change the pointer but do nothing when pressed. A Hotspot with no target yet can be selected in the
  editor but not hit in the preview.
- The Hotspot editor (`HotspotFocusWorkspace.tsx`) previews one region of a Stage through `hotspotFocus`. That
  shows a region with no action yet, without saving the Stage or creating a target.
- Conditions that depend on a running game fail with `runtime_condition_requires_full_preview`. Use Play for
  those. Lua conditions do run here, with read-only access.

## Sibling Stages

A Stage or Composition can show or be masked by the output of a sibling mount, which a standalone preview does
not have. The preview still opens, with placeholders, and `StageRoomContextBar.tsx` names what is missing.

- **Preview in Room** lists every Room and slot that mounts the Stage. The choice is sent as `roomContext`
  (`room`, `slot`) and is never saved. Native preparation then adds that Room's other mounts to the document.
- The added mounts only produce surfaces. Their own viewports stay hidden, and picking stays on the edited Stage.
- A Composition offers its Rooms as links instead. An inline Stage is not mounted by any other Room, so its feeds
  are shown by the Room preview.

## Compositions

A Composition preview has its own document kind. The engine makes a temporary Stage and camera for it. Test
values and the 2D or 3D choice belong to the preview and are not saved. Overrides set on a mounted Composition
belong to the Stage that mounts it.

A static 2D render, and any 3D preview, fits the camera to what the Composition draws. Particle Emitters have
no size to fit. When a Composition draws nothing else, the 2D camera fits the nearest flattened group with
bounds, or a reference-sized area around each emitter. The 3D camera keeps its default distance.

## Time

- `sampleTimeMs` fixes the preview at one moment; without it the preview runs live.
- `set-focused-preview-sample-time` moves the playhead of a document that is already shown. It does not reload
  anything or enter Undo. It is ignored if the document was replaced or a newer request arrived.
- Text Style previews add `textPlaybackAction` to the same command to sample, advance, click or replay text.
- The Dialogue waveform uses a dedicated `dialogue-speech-preview` for the selected Line in the Project's
  default locale. The resident document holds the Line's text and the speaker's default Profile and Pose.
  Each `dialogueSpeechScrub` sample sends working timing markers, speaker Expression placements and
  `revealMode` through `set-focused-preview-sample-time`. Dragging updates the visible sample before a
  gesture commits an Undo step.
- Ordinary mode reveals text at the Voice playhead. Instant and click-ahead complete reveal and advance
  point Expressions while an overlapping temporary span continues to follow the Voice. Samples start
  from the Character's default Expression. A missing or stale track shows zero revealed graphemes
  and that default presentation. Narration uses the same reveal path with no speaker.
  Detached Messages use one visible placeholder per argument. Text that needs Lua or a pattern
  choice starts at zero revealed graphemes.
- Dialogue speech samples use the gameplay timing and Expression rules. Model weights are continuous
  and layered art switches at half weight. Sampling dispatches no cues and starts no audio or scripts.
  Switching Lines or leaving the tab releases the dedicated preview lease.
- Fixed samples must give the same picture whatever was shown before. So they ignore transition history, spring
  bones, automatic speech and blinking.
- The Audio Asset Character audition opts in through `speechAudition` on a fixed sample request and sets
  `framing: 'head'` on its `character-preview` inputs. The request carries up to two working Viseme keyframes
  around the playhead, the recording RMS for that instant, and an optional `continuous` flag (default `false`).
  The presenter accepts it only for the current detached Character document. When scrubbing or paused
  (`continuous: false`), native interpolation and the Character mouth rig apply it immediately and
  deterministically without history, including Expression mouth override and `PP` closure. During live
  audition playback (`continuous: true`), small forward steps (`<= 250 ms`) retain mouth filter state and
  run Twink mouth smoothing across frames, while playback start, loop wraps, larger seeks, replacements, and
  non-continuous samples reset mouth filter state cleanly. Ordinary Character previews keep default full-body
  framing unless `framing: 'head'` is requested, which frames the humanoid `head` bone (or `gazeBinding.head`,
  a unique head joint, or an upper-body/bounds fallback for other rigs).
- Editing something else must not restart a running animation. Replacing its model or changing mode does.

## Simulation transport

Simulation Material, Stage and Composition previews have a separate transport for Simulation
Surfaces. Pause freezes the fields. Step advances each eligible field by one fixed substep. Speed
scales the elapsed time fed to the accumulator. Restart clears the fields and runs prewarm again.
The seed and prewarm overrides restart the fields and apply only to the current preview document.
An empty override restores the authored value.

Use the Surface selector when several simulations are mounted. Inject Impulse queues a centered
impulse on the inspected surface. When paused, use Step to apply it. Final shows the Stage
composition or the Material swatch. Raw State displays one attachment with its R, G, B and A
channels in row order. Mid-gray represents zero, darker values are negative,
and brighter values are positive. The inspection pass samples the field for display independently
of the simulation clock and Stage feed outputs. The readout reports the inspected surface's size,
attachment count and format, along with pool slots, simulation views and GPU memory.

## Controllers

Stage, Composition and Room Preview can run Stage Controllers with `set-focused-controller-mode`: `play`,
`pause` or `reset`.

- Controllers run in a separate, temporary host with a read-only view of the authored starting state. They never
  change game data or continue the game's Flow. A finished Activity freezes the preview and shows its result.
- Edit mode, a new document or moving the playhead ends the run and restores the authored Stage.
- `controllerResources` in the document lists what Controllers may use. Its presence does not start one. Static
  CLI renders never receive it.
- The engine reports the real mode with `focused-controller-state`. The editor ignores reports for an older
  document.

## Models and Characters

- Model Asset and Character previews can try out clips, layers, morphs, expressions and an external VRMA. None of
  it is saved.
- Character previews show a Pose, Expression, Appearance, Idle and Gesture through the same code as Rooms, but run
  no project Lua and send no cues.
- A Room document carries its 3D Characters in `modelCharacterCatalog`, for drawing only. It never holds Traits,
  Properties or inventory.
- `springBonePreview` is `neutral` by default. `live` simulates springs only during live play.

## Sound

The Audio Asset audition plays the waveform's verified audio and follows that playhead. It uses a centered
20 ms PCM window for RMS, or 0.125 when PCM is unavailable. Scrubbing stops audio and samples the same mouth
pose for the same time and working track. The audition releases the waveform audio and the dedicated Character
preview when the tab becomes inactive or closes.

Derived previews start without audio (`audio=0`), because many open audio devices in one process can fail
together. Play opts in. Controllers that use sounds open the device when played.

**Audition Audio** starts a mix of effective Audio Sources and enabled direct video soundtracks. The
Camera selector uses the authored lens or the workspace lens for the Stage's listener. An explicit
Audio Listener supplies its pose with the selected Camera's lens. A mount with no available listener
stays silent. Select a Node to solo its Audio Source or its video soundtrack. A one-shot needs a
trigger. Restarting an interval begins a fresh wait.

The selected Node's acoustic readout shows the evaluator's targets before ramping, filters and bus
processing. World guides show range rings, full-opening cones and listener orientation. Canvas
guides show listening bounds and projected pan. A video with no track stays silent, and its soundtrack
mutes outside 1×. Scrubbing stops audition. Starting it again joins the video at the sampled picture.

Audition keeps its own mixer voices and prepared resource leases for the focused document. Leaving
the focused tab, closing it, replacing the document or returning to Edit stops the mix. Static CLI
captures stay silent. Audio, video and bus controls use the same playback paths as the game.

## Tests

- `focused-preview-coordinator.test.ts`, `focused-stage-preview.test.ts`,
  `native-focused-preview-preparation.test.ts` and `preview-widget-focused-command-ingress.test.ts` in
  `editor/src/renderer/test/`
- CTest `native_focused_preview_preparation`: building documents
- `noveltea_host_tests`: `static_focused_render_tests.cpp`
- `*-preview-pooling.test.tsx`: reuse of iframes between tabs
