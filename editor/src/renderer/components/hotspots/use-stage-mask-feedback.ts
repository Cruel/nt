import { useEffect, useMemo, useState } from 'react';
import { stageMaskFeedbackPath, type StageMaskFeedback } from './stage-mask-feedback';
import type { StageVisualFocusBaseline, StageVisualRegion } from './stage-visual-focus-session';

// Canvas2D premultiplies its backing pixels. An indexed mask with partial
// alpha can therefore change red indices on readback. Upload an explicitly
// unpremultiplied ImageBitmap to a texture and read that texture directly.
function readMaskBitmap(bitmap: ImageBitmap): ImageData | null {
  const canvas = new OffscreenCanvas(1, 1);
  const gl = canvas.getContext('webgl2', { premultipliedAlpha: false });
  if (!gl) return null;
  const texture = gl.createTexture();
  const framebuffer = gl.createFramebuffer();
  try {
    if (
      !texture ||
      !framebuffer ||
      bitmap.width > gl.getParameter(gl.MAX_TEXTURE_SIZE) ||
      bitmap.height > gl.getParameter(gl.MAX_TEXTURE_SIZE)
    )
      return null;
    gl.bindTexture(gl.TEXTURE_2D, texture);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, bitmap);
    gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0);
    if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) return null;
    const pixels = new Uint8Array(bitmap.width * bitmap.height * 4);
    gl.readPixels(0, 0, bitmap.width, bitmap.height, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
    if (gl.getError() !== gl.NO_ERROR) return null;
    return new ImageData(new Uint8ClampedArray(pixels.buffer), bitmap.width, bitmap.height);
  } finally {
    gl.deleteFramebuffer(framebuffer);
    gl.deleteTexture(texture);
    gl.getExtension('WEBGL_lose_context')?.loseContext();
  }
}

export function useStageMaskFeedback(
  sessionId: string | null,
  region: StageVisualRegion | undefined,
  bounds: StageVisualFocusBaseline['bounds'] | undefined,
  visualUrl: string | null,
  assetRevision: string | undefined,
): StageMaskFeedback | null {
  const maskId = region?.alphaMask?.$ref.id;
  const sourceVisualUrl = maskId ? null : visualUrl;
  const source = maskId
    ? `asset:${maskId}:${assetRevision ?? ''}`
    : region?.sampleVisualAlpha && sourceVisualUrl
      ? `visual:${sourceVisualUrl}`
      : null;
  const [decoded, setDecoded] = useState<{ source: string; raster: ImageData } | null>(null);
  useEffect(() => {
    setDecoded(null);
    if (!source || !sessionId) return;
    let cancelled = false;
    const load = async () => {
      const resolved = maskId
        ? await window.noveltea.resolveProjectOriginalAssetUrl(sessionId, maskId)
        : null;
      const url = resolved?.ok ? resolved.url : maskId ? null : sourceVisualUrl;
      if (!url || cancelled) return;
      const response = await fetch(url);
      if (!response.ok) return;
      const bitmap = await createImageBitmap(await response.blob(), {
        colorSpaceConversion: 'none',
        premultiplyAlpha: 'none',
      });
      try {
        if (cancelled || bitmap.width * bitmap.height > 16_777_216) return;
        const raster = readMaskBitmap(bitmap);
        if (!cancelled && raster) setDecoded({ source, raster });
      } finally {
        bitmap.close();
      }
    };
    void load().catch(() => {
      if (!cancelled) setDecoded(null);
    });
    return () => {
      cancelled = true;
    };
  }, [source, sessionId, maskId, sourceVisualUrl]);
  return useMemo(() => {
    if (!region || !bounds || !source || decoded?.source !== source) return null;
    const path = stageMaskFeedbackPath(region, decoded.raster, bounds);
    return path === null
      ? null
      : { regionId: region.id, path, logicalSize: bounds, tolerance: region.hitTolerance ?? 0 };
  }, [region, bounds, source, decoded]);
}
