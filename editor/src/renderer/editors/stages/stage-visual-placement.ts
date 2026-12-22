import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import type { StageSpace } from './stage-node-presets';

export function videoVisual(id: string): NonNullable<StageNodeData['visual']> {
  return {
    kind: 'video',
    video: { $ref: { collection: 'assets', id } },
    startMs: 0,
    endMs: null,
    autoplay: true,
    speed: 1,
    loop: true,
    transparency: { mode: 'auto' },
    filtering: 'linear',
  };
}

export async function videoDisplaySize(session: string | null | undefined, id: string) {
  if (!session) return;
  try {
    const status = await window.noveltea.videoPreparationStatus(session, id, false);
    if (status.displaySize) return status.displaySize;
    if (status.state !== 'ready' && status.width && status.height)
      return { width: status.width, height: status.height };
    // After reopening, the import probe may have expired. Read only the original's
    // display metadata, with a bounded fallback for unsupported browser codecs.
    const original = await window.noveltea.resolveProjectOriginalAssetUrl(session, id);
    if (original.ok) {
      const size = await new Promise<{ width: number; height: number } | undefined>((resolve) => {
        const video = document.createElement('video');
        const finish = () => {
          clearTimeout(timer);
          video.onloadedmetadata = null;
          video.onerror = null;
          const { videoWidth: width, videoHeight: height } = video;
          video.removeAttribute('src');
          resolve(width && height ? { width, height } : undefined);
        };
        const timer = setTimeout(finish, 500);
        video.preload = 'metadata';
        video.muted = true;
        video.onloadedmetadata = finish;
        video.onerror = finish;
        video.src = original.url;
      });
      if (size) return size;
    }
    if (status.width && status.height) return { width: status.width, height: status.height };
  } catch {
    // An unavailable probe must leave the new node editable.
  }
}

export function aspectPreservingBounds(
  dimensions: { width: number; height: number } | null | undefined,
  space: StageSpace,
  referenceResolution: { width: number; height: number } = { width: 1920, height: 1080 },
): { x: number; y: number; width: number; height: number } {
  const longest = space === 'world-3d' ? 1 : 256;
  if (!dimensions || dimensions.width <= 0 || dimensions.height <= 0) {
    return { x: -longest / 2, y: -longest / 2, width: longest, height: longest };
  }
  const scale =
    space === 'world-3d'
      ? 1 / Math.max(dimensions.width, dimensions.height)
      : Math.min(
          1,
          referenceResolution.width / dimensions.width,
          referenceResolution.height / dimensions.height,
        );
  const width = Number((dimensions.width * scale).toFixed(4));
  const height = Number((dimensions.height * scale).toFixed(4));
  return { x: -width / 2, y: -height / 2, width, height };
}
