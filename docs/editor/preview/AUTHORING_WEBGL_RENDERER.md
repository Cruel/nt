# Authoring WebGL Renderer

Small Material and Shader previews are drawn by the editor itself, in WebGL2, without starting the engine.
All of them in one workbench group share a single renderer, `AuthoringWebGlGroupRenderer`, so that a panel
full of thumbnails does not create a WebGL context for each one.

It is only for lightweight previews. Rooms, Stages and Compositions are drawn by the engine; see
[the guide](OVERVIEW.md). Do not add a browser renderer for them.

What the Material previews put on top of this is in
[Material preview renderer](MATERIAL_PREVIEW_RENDERER.md).

## What the group owns

- one WebGL2 context and scratch canvas
- shader programs, including failed ones and the last good program of each Material
- textures, geometry buffers and Material binding
- one `requestAnimationFrame` loop and clock
- context loss and recovery

`AuthoringWebGlGroupProvider` wraps each workbench group. It creates a new renderer when the Project session
changes and disposes the old one with the group. The WebGL context is created only when the first consumer
registers.

Persistent editors are mounted outside their group. `workbench-group-services.tsx` passes the group's
renderer to them, so moving an editor never needs a second one.

## Adding a consumer

Register an `AuthoringWebGlSceneWork` with an order, its visibility, a render callback and an error
callback.

- Visible work runs in order; equal orders run in registration order. All of it gets the same `timeSeconds`.
- When nothing is visible, the group stops requesting frames. Keep `visible` accurate.
- The frame offers target setup, copying and Material drawing. Keep backgrounds, fixtures and pointer
  behavior in the consumer, not in the shared renderer.

## Invalidation and recovery

- Invalidating Project resources clears Project textures and keeps shader programs. Refresh your own inputs
  before submitting new work.
- Context loss is handled once, here. Work stops with `authoring-webgl.context-lost`, and on restoration the
  caches are rebuilt and visible work continues.
- Disposal marks the renderer as disposed before it releases WebGL, so that the browser's context-loss event
  is not reported as a fault.
- If WebGL2 is missing, the status is `authoring-webgl.webgl2-unavailable` and nothing is scheduled.

## Files and tests

In `editor/src/renderer/authoring-renderer/`: `authoring-webgl-renderer.ts` (scheduling and lifecycle),
`authoring-webgl-backend.ts` (GPU work) and `authoring-webgl-provider.tsx` (React).

Tests are `authoring-webgl-renderer.test.ts` and `persistent-editor-preview-bridge.test.tsx` in
`editor/src/renderer/test/`.
