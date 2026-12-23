# Persistent Editors and Preview Hosts

What stays alive when a tab is hidden, moved or docked. Read this before changing how an editor or preview is
mounted.

There are two separate policies, both set where an editor is registered
(`editor/src/renderer/workbench/default-editors.tsx`):

| Policy | Values | Decides |
| --- | --- | --- |
| `mountPolicy` | `active-only` (default), `keep-mounted-while-open` | Whether the editor's React tree survives |
| `previewHostPolicy` | `none` (default), `dedicated-while-open`, `pooled-per-tab-group` | Whether its preview iframe survives |

Both last only while the tab is open in the current Project. Closing the tab, closing or switching the Project, or
resetting the workbench removes everything, and reopening starts again.

## Choosing a policy

- **Most editors:** use the defaults. The editor unmounts when hidden and restores its
  [tab state](WORKBENCH.md#tab-state).
- **An editor with an engine preview:** set `previewHostPolicy: 'dedicated-while-open'`. The editor may unmount,
  but the tab keeps its iframe, engine and last picture. Without this setting, the iframe can be removed when the
  set of open tabs changes.
- **An editor with live state that tab state cannot rebuild:** also set
  `mountPolicy: 'keep-mounted-while-open'`. Play needs it for its running game, debugger and recorder. Stage,
  Composition, Typography, Settings and source files use it too.
- **`pooled-per-tab-group`:** one iframe shared by the tabs of a group. No editor uses it now. Choose it only when
  sharing is intended, and test the transfer.

## Persistent editors

`PersistentEditorHostLayer` (`persistent-editor-host.tsx`) is mounted once under the workbench root and holds one
host for each open persistent tab. A tab group shows a `PersistentEditorSlot` instead, and the layer places the host
over it.

- Never move an iframe in the DOM, or into a portal whose target changes with the group. The browser would
  reload it.
- A host is shown only when its tab, group and measured slot agree. Otherwise hide it. Never leave it over its old
  position, although a short blank moment during a move is fine.
- A hidden editor stays mounted but is `inert` and takes no input. Hiding must not stop or reset a running game.
- When a tab moves to another group, do not restore saved tab state over the live editor.
- Find the current group with `WorkbenchEditorLocation`, not from the DOM or a value saved before a move.
- While panes are resized or tabs are dragged, iframes ignore the pointer so that they cannot steal it.
- `workbench-group-services.tsx` passes three group services to these editors: the authoring renderer, the Material
  preview renderer and the preview host pool. Add another only for a real group-level need.

## Preview hosts

`PreviewHostManagerProvider` (`editor/src/renderer/preview/preview-host-pool.tsx`) owns every derived preview
iframe. Editors show one with `DerivedPreviewPane`, which borrows a host through a lease. Play is separate: it
owns its iframe.

- A dedicated host belongs to a tab and pane, so moving the tab or changing the layout keeps it.
- A hidden host has no lease, takes no input and does not run or draw. It is moved off screen at its last size.
  Never shrink it to zero, because that would destroy its render targets.
- Returning to a tab shows the last picture at once and skips loading if the content is unchanged. The content key
  includes the Project instance and every input that affects the preview.
- If the content changed, the old picture stays until the new one is ready. A failed update also keeps it. A
  reloaded iframe starts empty.
- A new lease cancels the previous one's unfinished work, and late replies from an old lease are ignored.
- A failed update waits for a new change. Do not retry it every frame.
- A host that is active but not yet visible must keep running, or it could never finish loading.
- Derived previews have no audio, because many audio devices in one process fail together. Only Play has sound.
- One preview server session serves all hosts. Reloading one iframe does not change the session.

[Focused previews](../preview/FOCUSED_PREVIEWS.md) covers leases and updates, and
[engine preview communication](../preview/ENGINE_PREVIEW_COMMUNICATION.md) covers the messages.

## Testing

`workbench-group.test.tsx`, `persistent-editor-selectors.test.tsx`, `persistent-editor-preview-bridge.test.tsx` and
`preview-host-pool.test.tsx` in `editor/src/renderer/test/`. Cover moving, docking at each edge, resizing, hiding,
returning and closing.

To check by hand: start Play, change something in the debugger, start recording, move and dock the tab, resize,
switch away and back. The game, recording and change must survive. Closing the tab must stop the game.
