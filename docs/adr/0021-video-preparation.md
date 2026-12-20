# Separate video preparation from Stage editing

The editor and players require compatible video even when the original file plays in a desktop
media player. Preparing each Animation motion on demand has made opening a Stage wait for a full
encode. Baking placement and timing into each copy also makes reuse across edits difficult.

Import will start background preparation of a Web-compatible video for the editor. The Source
Video stays authoritative. The editor will publish an editable Stage with a placeholder for each
pending video, preserving the Stage Node's identity, bounds and transforms. Preparation can
finish without creating an edit, interrupting a gesture or changing the author's selection.
This keeps the [native viewport](0004-native-editor-viewport-authority.md) responsible for
selection and geometry even when a picture is unavailable.

Editor and distribution preparation will share a pipeline and a disposable, persistent local
cache. Reuse depends on the verified source and effective output requirements. Two platforms
with identical requirements can share one result. A different output can be prepared once
from the source and reused on subsequent exports. A compatible original can satisfy a request
directly. Project edits unrelated to the encoded media should never require another encode.

Preview quality may vary. The selected source samples, timing, placement and transparency must
remain consistent with the authored result. This requires mapping motion timing and canvas
geometry to the prepared source independently of its encoded dimensions. Runtime Packages
will contain only the media needed for playback. An editor placeholder cannot satisfy an
export requirement.

## Reuse, sequencing, and safety invariants

- **Two-step key migration (`#868` before `#869`):** While the encoder filter still performs
  trimming, sampling, scaling, and padding, the cache key must retain every input that changes the
  encoded bytes even after removing `animationId` and `motionId` from physical identity and package
  paths. Only once `#869` moves trimming, sampling, and canvas geometry out of the encode can those
  inputs leave the physical cache key.
- **Effective picture recipe & GOP:** Prepared Video is video-only with separate mask and audio
  artifacts. Reuse across editor preview and export occurs when the effective picture recipe
  (source, encoder/tool identity, dimensions, color conversion, quality, and keyframe spacing) is
  identical; differing recipes intentionally produce distinct cache entries.
- **Saved export & cross-process publication:** Saved exports must consult and populate the same
  verified cache root while preserving source-revision checks and saved-vs-unsaved isolation.
  Concurrent editor and CLI producers reuse staging + atomic rename publication so partial, stale,
  or displaced results are never served. A cancelled consumer must not terminate work still needed
  by another consumer.
- **Scheduling & failure distinction:** Automatic import preparation remains queued behind
  immediate metadata and bounded first-frame thumbnail extraction. When the single Balanced worker
  is busy with speculative batch work, demanded clips (placed, previewed, or Play-requested)
  preempt or overtake it (cooperative cancel-and-requeue or bounded thread sharing). Cancellation,
  timeout, diagnostic-output overflow, and oversized encoded output must be reported as distinct
  failure kinds, with FFmpeg process groups terminated on editor shutdown.
- **Unified limits & early failure:** Source admission, logical canvas, and decoded output limits
  must be reconciled across authoring, preparation, and decoders (for example, `8192×8192` native
  decoder side limit vs. `10000×10000` authoring/prep), and undeliverable oversized outputs must
  abort early instead of failing only after encoding finishes.
