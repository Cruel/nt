import { useEffect, useState } from 'react';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import type { ModelAssetInspection } from '../../../shared/model-asset-inspection';

export type VrmaClipOption = {
  assetId: string;
  clip: string;
  label: string;
  durationSeconds: number;
};

export function vrmaClipOptionKey(option: Pick<VrmaClipOption, 'assetId' | 'clip'>) {
  return JSON.stringify({ assetId: option.assetId, clip: option.clip });
}

// Native prepared capability is authoritative; an extension alone is not admission.
type Catalog = {
  inspections: Record<string, ModelAssetInspection>;
  renderableAssetIds: string[];
  vrmaClips: VrmaClipOption[];
};
const emptyCatalog: Catalog = { inspections: {}, renderableAssetIds: [], vrmaClips: [] };
// Deduplicate only overlapping reads. A completed inspection is not cached
// across future requests because physical source bytes can change independently.
const inspectionFlights = new Map<string, Promise<ModelAssetInspection>>();
export function inspectModelAssetOnce(session: string, revision: number, assetId: string) {
  const key = JSON.stringify([session, revision, assetId]);
  const existing = inspectionFlights.get(key);
  if (existing) return existing;
  const flight = Promise.resolve()
    .then(() => window.noveltea.nativeProjectInspectModelAsset(session, revision, assetId))
    .finally(() => inspectionFlights.delete(key));
  inspectionFlights.set(key, flight);
  return flight;
}

export function useModelAssetCatalog(
  enabled: boolean,
  preferredIds: readonly string[] = [],
): Catalog {
  const project = useProjectStore((state) => state.document);
  const session = useProjectStore((state) => state.projectSessionId);
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const preferred = new Set(preferredIds);
  const candidates = JSON.stringify(
    enabled && isAuthoringProjectView(project)
      ? Object.values(project.assets)
          .filter((asset) => asset.data.kind === 'model')
          .sort((left, right) => Number(preferred.has(right.id)) - Number(preferred.has(left.id)))
          .map(({ id, label }) => ({ id, label }))
      : [],
  );
  const key = JSON.stringify([session, revision, candidates]);
  const [state, setState] = useState<{ key: string; catalog: Catalog }>({
    key: '',
    catalog: emptyCatalog,
  });
  useEffect(() => {
    if (!session || revision === null || candidates === '[]') return;
    let active = true;
    void (async () => {
      const catalog: Catalog = { inspections: {}, renderableAssetIds: [], vrmaClips: [] };
      for (const { id, label } of JSON.parse(candidates) as { id: string; label: string }[]) {
        if (!active) return;
        try {
          const result = await inspectModelAssetOnce(session, revision, id);
          if (!active) return;
          catalog.inspections[id] = result;
          const { ok, model } = result;
          if (ok && model && !model.animationOnly && model.scenes.length)
            catalog.renderableAssetIds.push(id);
          const clips = ok && model?.animationOnly ? (model.vrmaClips ?? []) : [];
          for (const clip of clips) {
            if (!clip.name || clips.filter((item) => item.name === clip.name).length !== 1)
              continue;
            catalog.vrmaClips.push({
              assetId: id,
              clip: clip.name,
              label: `${label || id} · ${clip.name}`,
              durationSeconds: clip.durationSeconds,
            });
          }
          // The selected profile is available immediately, even if a later
          // unrelated library takes seconds to inspect.
          setState({
            key,
            catalog: {
              inspections: { ...catalog.inspections },
              renderableAssetIds: [...catalog.renderableAssetIds],
              vrmaClips: [...catalog.vrmaClips],
            },
          });
        } catch {
          // Unadmitted sources remain unavailable until native inspection succeeds.
        }
      }
    })();
    return () => {
      active = false;
    };
  }, [session, revision, candidates, key]);
  return state.key === key ? state.catalog : emptyCatalog;
}

export function useVrmaClips(enabled: boolean) {
  return useModelAssetCatalog(enabled).vrmaClips;
}
