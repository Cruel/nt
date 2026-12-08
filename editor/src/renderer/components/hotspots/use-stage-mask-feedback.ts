import { useEffect, useMemo, useState } from 'react';
import { stageMaskFeedbackPath, type StageMaskFeedback } from './stage-mask-feedback';
import type { StageVisualFocusBaseline, StageVisualRegion } from './stage-visual-focus-session';

export function useStageMaskFeedback(
  sessionId: string | null,
  region: StageVisualRegion | undefined,
  bounds: StageVisualFocusBaseline['bounds'] | undefined,
  visualAssetId: string | null,
  assetRevision: string | undefined,
): StageMaskFeedback | null {
  const maskId = region?.alphaMask?.$ref.id;
  const sourceId = maskId ?? (region?.sampleVisualAlpha ? visualAssetId : null);
  const source = sourceId ? `asset:${sourceId}:${assetRevision ?? ''}` : null;
  const [decoded, setDecoded] = useState<{ source: string; raster: ImageData } | null>(null);
  useEffect(() => {
    setDecoded(null);
    if (!source || !sourceId || !sessionId) return;
    let cancelled = false;
    const load = async () => {
      const result = await window.noveltea.readProjectMaskRaster(sessionId, sourceId);
      if (cancelled || !result) return;
      const raster = new ImageData(
        new Uint8ClampedArray(result.pixels),
        result.width,
        result.height,
      );
      setDecoded({ source, raster });
    };
    void load().catch(() => {
      if (!cancelled) setDecoded(null);
    });
    return () => {
      cancelled = true;
    };
  }, [source, sessionId, sourceId]);
  return useMemo(() => {
    if (!region || !bounds || !source || decoded?.source !== source) return null;
    const path = stageMaskFeedbackPath(region, decoded.raster, bounds);
    return path === null
      ? null
      : { regionId: region.id, path, logicalSize: bounds, tolerance: region.hitTolerance ?? 0 };
  }, [region, bounds, source, decoded]);
}
