# Image Thumbnails and Original Files

How the editor shows images from the Project. Use a cached thumbnail in cards, lists and other small places, and
the original file only when full resolution matters.

Thumbnails here are made from image Assets. Pictures of rendered records, such as Materials or Rooms, are
[previews](preview/PREVIEW_AND_TEST_PLAYBACK.md), not thumbnails.

## Main files

| Job | File |
| --- | --- |
| Sizes, request and error types | `editor/src/shared/image-thumbnails.ts` |
| Generating and caching | `editor/src/main/services/image-thumbnail-service.ts` |
| Clearing the cache | `editor/src/main/services/editor-cache-service.ts` |
| Showing one | `AssetImageThumbnail` in `editor/src/renderer/workspace/AssetImageThumbnail.tsx` |
| Preparing them when a Project opens | `editor/src/renderer/workspace/image-thumbnail-prewarm.ts` |
| Original files | `editor/src/main/services/project-original-asset-service.ts` |

## Sizes

A caller asks for a named profile, never its own size. Each is cropped to fill its shape.

| Profile | Used by |
| --- | --- |
| `list` | Command Palette and most selectors |
| `wide` | Selectors with wide results, such as Room backgrounds |
| `card` | Cards on the Assets page |

Raster images are never enlarged. SVG files are drawn at the exact size. Assets with `nearest` sampling keep
sharp pixels.

## Cache rules

- Thumbnails live in the system cache folder, outside the Project and Electron's `userData`. They never enter
  Project files, recovery data, compiled Projects or packages.
- The key comes from the image content, its metadata, the profile, the sampling mode and the generator version.
  It never uses a path, ID or label, so renaming an Asset reuses its thumbnail.
- Files never change once written. They are written atomically, so several editors can share the cache.
- Change the generator version in `image-thumbnails.ts` when the output for the same input would change.
- Nothing is removed by age or size. **Clear Editor Cache** in Settings deletes the folder and starts a new
  epoch, and visible thumbnails are requested again. **Reset All Settings** does not clear it.
- Changing a tracked file on disk does not change its Asset. The thumbnail changes when the author reimports it.
  If the file and the recorded hash differ, the request fails with `source_revision_mismatch`.

## Requests

- A request names the active Project session and an Asset, never a folder. Main finds the file, checks that it
  is inside the Project, and checks the session again before returning.
- The reply holds a `noveltea-thumbnail://` URL and metadata. Image bytes never cross IPC.
- PNG, JPEG, WebP, GIF and SVG work. Animations show their first frame. SVG files with scripts, stylesheets,
  entities or external resources are refused. Other formats show a symbol instead.
- Only a few images are generated at once, each with a time limit. Visible requests go before prepared ones.
- Opening a Project never waits for thumbnails. Off-screen cards ask only when they become visible.
- A failed thumbnail shows a symbol, and must not break the view around it.

## Original files

`resolveProjectOriginalAssetUrl(projectSessionId, assetId)` returns a `noveltea-asset://` URL for the original
file. As with thumbnails, the renderer cannot supply a path.

Every request checks the session, the location inside the Project, the size and the content hash again, so a URL
stops working when the Project closes. Links are followed only if they stay inside the Project. Files over
128 MiB are refused, or 512 MiB for video.

Use it only for detail views, audio and video, and for editing that depends on exact pixels, such as Hotspots,
Animations, Stage visuals and Material previews. Everywhere else use `AssetImageThumbnail`.

## Testing

The `image-thumbnail*.test.ts` files, `asset-image-thumbnail.test.tsx` and
`project-original-asset-service.test.ts` in `editor/src/renderer/test/`.
