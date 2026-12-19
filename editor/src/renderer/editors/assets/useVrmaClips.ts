import { useEffect, useRef, useState } from 'react';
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
  onlyAsset?: string,
  onError?: (message: string) => void,
): Catalog {
  const project = useProjectStore((state) => state.document);
  const session = useProjectStore((state) => state.projectSessionId);
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const preferred = new Set(preferredIds);
  type Candidate = { id: string; label: string; identity: string; paths: string[] };
  const candidates: Candidate[] = isAuthoringProjectView(project)
    ? Object.values(project.assets)
        .filter(
          (asset) =>
            asset.data.kind === 'model' && (onlyAsset === undefined || asset.id === onlyAsset),
        )
        .sort((left, right) => Number(preferred.has(right.id)) - Number(preferred.has(left.id)))
        .map(({ id, label, data }) => ({
          id,
          label,
          identity: JSON.stringify([session, id, data]),
          paths: [data.source.path, ...(data.modelDependencies ?? [])],
        }))
    : [];
  const candidatesKey = JSON.stringify(candidates);
  // Successful inspections are keyed by the authored asset and invalidated by
  // native source observation, not by unrelated working-revision changes.
  const cache = useRef<Record<string, ModelAssetInspection>>({});
  const invalidated = useRef(new Set<string>());
  const physicalGeneration = useRef(0);
  const onErrorRef = useRef(onError);
  onErrorRef.current = onError;
  const [entries, setEntries] = useState<Record<string, ModelAssetInspection>>({});
  const [physicalEpoch, setPhysicalEpoch] = useState(0);
  useEffect(() => {
    if (!session) return;
    const tracked = JSON.parse(candidatesKey) as Candidate[];
    return window.noveltea.onProjectWorkspaceChanged((event) => {
      if (event.projectSessionId !== session) return;
      const changed = [...event.assetChangedPaths, ...(event.sourceChangedPaths ?? [])];
      const affected = tracked.filter(({ paths }) =>
        paths.some((file) =>
          changed.some(
            (path) => path === file || path.startsWith(`${file}/`) || file.startsWith(`${path}/`),
          ),
        ),
      );
      if (!affected.length) return;
      // Invalidate in-flight observations immediately, even before React runs
      // the effect cleanup. A fresh native read must not join an older flight.
      physicalGeneration.current++;
      for (const { identity } of affected) {
        delete cache.current[identity];
        invalidated.current.add(identity);
      }
      setEntries({ ...cache.current });
      setPhysicalEpoch((current) => current + 1);
    });
  }, [session, candidatesKey]);
  useEffect(() => {
    const requested = JSON.parse(candidatesKey) as Candidate[];
    const identities = new Set(requested.map(({ identity }) => identity));
    // Bound retained metadata to the current Project catalog. The observer
    // stays attached when a temporarily hidden picker is disabled.
    let pruned = false;
    for (const identity of Object.keys(cache.current))
      if (!identities.has(identity)) {
        delete cache.current[identity];
        pruned = true;
      }
    for (const identity of invalidated.current)
      if (!identities.has(identity)) invalidated.current.delete(identity);
    if (pruned) setEntries({ ...cache.current });
    if (!session || revision === null || !enabled) return;
    let active = true;
    const generation = physicalGeneration.current;
    const current = () => active && physicalGeneration.current === generation;
    void (async () => {
      for (const { id, identity } of requested) {
        if (!current()) return;
        if (cache.current[identity]?.ok) continue;
        try {
          const result = await (invalidated.current.has(identity)
            ? window.noveltea.nativeProjectInspectModelAsset(session, revision, id)
            : inspectModelAssetOnce(session, revision, id));
          if (!current()) return;
          invalidated.current.delete(identity);
          cache.current[identity] = result;
          setEntries({ ...cache.current });
        } catch (error) {
          if (current()) onErrorRef.current?.(String(error));
          // Unadmitted sources remain unavailable until native inspection succeeds.
        }
      }
    })();
    return () => {
      active = false;
    };
  }, [session, revision, enabled, candidatesKey, physicalEpoch]);
  if (!enabled || !session) return emptyCatalog;
  const catalog: Catalog = { inspections: {}, renderableAssetIds: [], vrmaClips: [] };
  for (const { id, label, identity } of candidates) {
    const result = entries[identity];
    if (!result) continue;
    catalog.inspections[id] = result;
    const { ok, model } = result;
    if (ok && model && !model.animationOnly && model.scenes.length)
      catalog.renderableAssetIds.push(id);
    const clips = ok && model?.animationOnly ? (model.vrmaClips ?? []) : [];
    for (const clip of clips) {
      if (!clip.name || clips.filter((item) => item.name === clip.name).length !== 1) continue;
      catalog.vrmaClips.push({
        assetId: id,
        clip: clip.name,
        label: `${label || id} · ${clip.name}`,
        durationSeconds: clip.durationSeconds,
      });
    }
  }
  return catalog;
}

export function useVrmaClips(enabled: boolean) {
  return useModelAssetCatalog(enabled).vrmaClips;
}

export function useModelAssetInspection(asset: string, onError: (message: string) => void) {
  const catalog = useModelAssetCatalog(!!asset, [], asset, onError);
  return { result: catalog.inspections[asset] ?? null };
}
