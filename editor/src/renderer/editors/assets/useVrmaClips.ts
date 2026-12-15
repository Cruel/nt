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
export function useModelAssetCatalog(enabled: boolean): Catalog {
  const project = useProjectStore((state) => state.document);
  const session = useProjectStore((state) => state.projectSessionId);
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const candidates = JSON.stringify(
    enabled && isAuthoringProjectView(project)
      ? Object.values(project.assets)
          .filter((asset) => asset.data.kind === 'model')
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
          const result = await window.noveltea.nativeProjectInspectModelAsset(
            session,
            revision,
            id,
          );
          catalog.inspections[id] = result;
          const { ok, model } = result;
          if (ok && model && !model.animationOnly && model.scenes.length)
            catalog.renderableAssetIds.push(id);
          if (!ok || !model?.animationOnly || !model.vrmaClips) continue;
          for (const clip of model.vrmaClips) {
            if (
              !clip.name ||
              model.vrmaClips.filter((item) => item.name === clip.name).length !== 1
            )
              continue;
            catalog.vrmaClips.push({
              assetId: id,
              clip: clip.name,
              label: `${label || id} · ${clip.name}`,
              durationSeconds: clip.durationSeconds,
            });
          }
        } catch {
          // Unadmitted sources remain unavailable until native inspection succeeds.
        }
      }
      if (active) setState({ key, catalog });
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
