import { useEffect, useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectItem,
  SelectTrigger,
  SelectValue,
  SelectContent,
} from '@/components/ui/select';
import { projectEdits } from '@/commands/project-editing';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import {
  bindingForTarget,
  modelBindingPatch,
  modelBindingTargets,
  type ModelBindingTarget,
} from '@/project/model-binding-operations';
import type { ModelAssetInspection } from '../../../shared/model-asset-inspection';
import { detectVisemeRig, type VisemeRigSource } from '../../../shared/model-viseme-detection';
import {
  parseAssetData,
  modelTextureChannelValues,
  type ModelTextureChannel,
  type AssetData,
  type ModelBinding,
} from '../../../shared/project-schema/authoring-assets';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { ModelStageImportDialog } from './ModelStageImportDialog';
import { HumanoidAssetMetadata } from './HumanoidAssetMetadata';
import { useVrmaClips } from './useVrmaClips';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { FocusedPreviewPlayhead } from '../stages/FocusedPreviewPlayhead';
import { FocusedControllerControls } from '../stages/FocusedControllerControls';
import { entityIdPattern } from '../../../shared/project-schema/authoring-common';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import type { ModelPreviewInputs } from '../../../shared/focused-preview-contracts';
import { resolveModelOccurrenceEditor } from '../stages/model-occurrence-editing';
import {
  ModelMorphWeightsFields,
  ModelPlaybackFields,
  ModelVisibilityFields,
} from '../stages/ModelPlaybackFields';

type AuditionOverrides = Pick<
  ModelPreviewInputs,
  | 'morphWeights'
  | 'nodeVisibility'
  | 'layers'
  | 'expressionWeights'
  | 'externalVrma'
  | 'springBonePreview'
>;

interface Props {
  assetId: string;
  data: AssetData;
  ownerTabId: string;
  graphRevision: number | null;
}

function ModelClipPreview({
  ownerTabId,
  assetId,
  sceneIndex,
  sourceRevision,
  clipIndex,
  durationMs,
  overrides,
  onError,
}: {
  ownerTabId: string;
  assetId: string;
  sceneIndex: number;
  sourceRevision: string;
  clipIndex: number | null;
  durationMs: number;
  overrides: AuditionOverrides;
  onError: (message: string) => void;
}) {
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [applied, setApplied] = useState<number>();
  const [timelinePlaying, setTimelinePlaying] = useState(false);
  const project = useProjectStore((state) => state.admittedProject);
  const generation =
    lease?.committedFocusedResult()?.sampleGeneration === applied ? applied : undefined;
  const layered = !!overrides.layers?.length;
  const external = overrides.externalVrma;
  return (
    <>
      <DerivedPreviewPane
        ownerTabId={ownerTabId}
        paneId="model-inspection"
        previewMode="stage"
        shortcutFrameMode="passive-preview"
        root={{ kind: 'model-preview', recordId: assetId }}
        inputs={{ sceneIndex, sourceRevision, sampleTimeMs: null, clipIndex, ...overrides }}
        className="h-72 min-w-0 overflow-hidden rounded"
        onLease={setLease}
        onFocusedDocumentApplied={(result) => {
          if (result.disposition !== 'superseded') setApplied(result.sampleGeneration);
        }}
        onFocusedDocumentFailure={onError}
      />
      {(clipIndex !== null || layered || external) && (
        <>
          {!layered && lease && generation && project && (
            <FocusedControllerControls
              lease={lease}
              generation={generation}
              project={project}
              timelinePlaying={timelinePlaying}
              onError={(error) => {
                if (error) onError(error);
              }}
              modelOnly
            />
          )}
          <FocusedPreviewPlayhead
            key={external ? JSON.stringify(external) : layered ? 'layers' : clipIndex}
            lease={lease}
            generation={generation}
            durationMs={Math.min(86_400_000, durationMs)}
            autoPlay={!layered}
            neutralLabel={!layered}
            onPlayingChange={setTimelinePlaying}
            onError={onError}
          />
        </>
      )}
    </>
  );
}

function visemeSourceLabel(source: VisemeRigSource, t: (key: string) => string): string {
  switch (source) {
    case 'vrchat':
      return t('modelInspector.visemeSourceVrchat');
    case 'oculus':
      return t('modelInspector.visemeSourceOculus');
    case 'arkit':
      return t('modelInspector.visemeSourceArkit');
    case 'mixed':
      return t('modelInspector.visemeSourceMixed');
    case 'none':
      return t('modelInspector.visemeSourceNone');
  }
}

export function ModelAssetInspector({ assetId, data, ownerTabId, graphRevision }: Props) {
  const { t } = useTranslation('workspace');
  const project = useProjectStore((state) => state.document);
  const session = useProjectStore((state) => state.projectSessionId);
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const [refresh, setRefresh] = useState(0);
  const [inspection, setInspection] = useState<{
    session: string;
    revision: number;
    refresh: number;
    graphRevision: number | null;
    assetId: string;
    result: ModelAssetInspection;
  } | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [extracting, setExtracting] = useState(false);
  const [scene, setScene] = useState<{ index: number; sourceRevision: string } | null>(null);
  const [audition, setAudition] = useState<{
    index: number;
    scene: number;
    sourceRevision: string;
  } | null>(null);
  const [editing, setEditing] = useState<{ key: string | null; targetId?: string } | null>(null);
  const [auditionOverrides, setAuditionOverrides] = useState<{
    key: string;
    value: AuditionOverrides;
  } | null>(null);

  useEffect(() => {
    let active = true;
    setError(null);
    setEditing(null);
    if (!session || revision === null) return;
    void window.noveltea.nativeProjectInspectModelAsset(session, revision, assetId).then(
      (result) => {
        if (active) setInspection({ session, revision, refresh, assetId, graphRevision, result });
      },
      (failure: unknown) => {
        if (active) setError(failure instanceof Error ? failure.message : String(failure));
      },
    );
    return () => {
      active = false;
    };
  }, [session, revision, assetId, refresh, graphRevision]);

  const result =
    inspection?.session === session &&
    inspection.revision === revision &&
    inspection.assetId === assetId &&
    inspection.refresh === refresh &&
    inspection.graphRevision === graphRevision
      ? inspection.result
      : null;
  const model = result?.model;
  const [auditionOpened, setAuditionOpened] = useState(false);
  const vrmaClips = useVrmaClips(auditionOpened && !!model?.meta && !model.animationOnly);
  const targets = useMemo(() => (model ? modelBindingTargets(model) : []), [model]);
  const imageAssets = useMemo(
    () =>
      isAuthoringProjectView(project)
        ? Object.values(project.assets).filter(
            (record) => parseAssetData(record.data)?.kind === 'image',
          )
        : [],
    [project],
  );
  const sceneIndex =
    model && scene?.sourceRevision === model.sourceRevision && model.scenes[scene.index]
      ? scene.index
      : (model?.defaultScene ?? (model?.scenes.length ? 0 : null));
  const bindings = data.modelBindings ?? [];
  const auditionKey = JSON.stringify([assetId, model?.sourceRevision, sceneIndex, bindings]);
  const overrides = auditionOverrides?.key === auditionKey ? auditionOverrides.value : {};
  const externalClip = vrmaClips.find(
    (item) =>
      item.assetId === overrides.externalVrma?.assetId &&
      item.clip === overrides.externalVrma?.clip,
  );
  const setOverrides = (patch: AuditionOverrides) =>
    setAuditionOverrides((previous) => ({
      key: auditionKey,
      value: { ...(previous?.key === auditionKey ? previous.value : {}), ...patch },
    }));
  let previewOptions: ReturnType<typeof resolveModelOccurrenceEditor> | null = null;
  if (model && sceneIndex !== null) {
    try {
      previewOptions = resolveModelOccurrenceEditor(model, bindings, {
        asset: { $ref: { collection: 'assets', id: assetId } },
        sceneOrdinal: { index: sceneIndex, sourceRevision: model.sourceRevision },
      });
    } catch {
      // The native inspection diagnostics remain visible for invalid sources.
    }
  }
  const clipIndex =
    model &&
    audition?.sourceRevision === model.sourceRevision &&
    audition.scene === sceneIndex &&
    model.clips[audition.index]
      ? audition.index
      : null;
  const sceneNodes = new Set<number>();
  if (model && sceneIndex !== null) {
    const pending = [...model.scenes[sceneIndex]!.roots];
    while (pending.length) {
      const index = pending.pop()!;
      if (sceneNodes.has(index)) continue;
      sceneNodes.add(index);
      pending.push(...(model.nodes[index]?.children ?? []));
    }
  }
  const current = editing?.key
    ? bindings.find((binding) => binding.bindingKey === editing.key)
    : undefined;

  async function commit(key: string, next: ModelBinding | null) {
    if (
      !result ||
      revision !== useCommandStore.getState().nativeWorkingRevision ||
      session !== useProjectStore.getState().projectSessionId
    )
      return false;
    const latest = useProjectStore.getState().document;
    const latestData = isAuthoringProjectView(latest)
      ? parseAssetData(latest.assets[assetId]?.data)
      : null;
    if (!latestData) return false;
    try {
      if (!session || revision === null) return false;
      const checked = await window.noveltea.nativeProjectInspectModelAsset(
        session,
        revision,
        assetId,
      );
      if (
        checked.model?.sourceRevision !== model?.sourceRevision ||
        revision !== useCommandStore.getState().nativeWorkingRevision ||
        session !== useProjectStore.getState().projectSessionId
      )
        throw new Error(t('modelInspector.revisionChanged'));
      const patches = modelBindingPatch(assetId, latestData, key, next);
      const outcome = await projectEdits.execute({
        type: 'project.applyPatch',
        label: t('modelInspector.editCommand', { key }),
        payload: patches,
        originSaveUnitId: recordSaveUnitId('assets', assetId),
        persistencePolicy: 'manual-save',
      });
      if (!outcome.ok) {
        setError(outcome.diagnostics[0]?.message ?? t('modelInspector.editFailed'));
        return false;
      }
      setEditing(null);
      return true;
    } catch (failure) {
      setError(failure instanceof Error ? failure.message : String(failure));
      return false;
    }
  }

  async function extract(material: number, existingKey?: string) {
    if (!session || revision === null || !model || extracting) return;
    const target = targets.find((item) => item.id === `material:${material}`);
    if (!target) return;
    const base = `texture-${material + 1}`;
    let key = existingKey ?? base;
    if (!existingKey) {
      for (let suffix = 2; bindings.some((binding) => binding.bindingKey === key); suffix++)
        key = `${base}-${suffix}`;
    }
    const previous = bindings.find((item) => item.bindingKey === key);
    const binding = { ...previous, ...bindingForTarget(target, key, model.sourceRevision) };
    let stagedPath: string | undefined;
    setExtracting(true);
    setError(null);
    try {
      const asset = await window.noveltea.nativeProjectExtractModelTexture(session, revision, {
        assetId,
        material,
        sourceRevision: model.sourceRevision,
      });
      stagedPath = asset.projectRelativePath;
      if (
        session !== useProjectStore.getState().projectSessionId ||
        revision !== useCommandStore.getState().nativeWorkingRevision
      )
        throw new Error(t('modelInspector.revisionChanged'));
      const outcome = await projectEdits.execute({
        type: 'asset.extractModelTexture',
        label: t('modelInspector.extractTexture'),
        originSaveUnitId: 'workflow:model-texture-extraction',
        persistencePolicy: 'auto-commit',
        payload: { asset, modelAssetId: assetId, binding, fileOrigin: 'copied-by-import' },
      });
      if (!outcome.ok)
        throw new Error(outcome.diagnostics[0]?.message ?? t('modelInspector.editFailed'));
      stagedPath = undefined;
    } catch (failure) {
      setError(failure instanceof Error ? failure.message : String(failure));
    } finally {
      if (stagedPath) {
        try {
          await window.noveltea.nativeProjectDiscardModelTexture(session, stagedPath);
        } catch (failure) {
          setError(failure instanceof Error ? failure.message : String(failure));
        }
      }
      setExtracting(false);
    }
  }

  return (
    <section className="space-y-3 rounded border p-3" data-workbench-anchor="asset.model">
      <div className="flex items-center justify-between gap-2">
        <h3 className="text-sm font-medium">{t('modelInspector.title')}</h3>
        <Button size="sm" variant="outline" onClick={() => setRefresh((value) => value + 1)}>
          {t('modelInspector.refresh')}
        </Button>
      </div>
      {error && (
        <p role="alert" className="text-xs text-destructive">
          {error}
        </p>
      )}
      {!result && !error && (
        <p className="text-xs text-muted-foreground">{t('modelInspector.loading')}</p>
      )}
      {result?.diagnostics.map((finding, index) => (
        <p
          key={index}
          className={
            finding.severity === 'error'
              ? 'text-xs text-destructive'
              : 'text-xs text-muted-foreground'
          }
        >
          {finding.message}
        </p>
      ))}
      {model &&
        (() => {
          const morphOptions = (model.meshes ?? []).flatMap((mesh) =>
            mesh.morphTargets
              .filter((target) => target.name)
              .map((target) => ({ key: target.name, targets: [] })),
          );
          const detected = detectVisemeRig(model, morphOptions);
          return (
            <>
              <HumanoidAssetMetadata model={model} />
              {detected.detectedCount > 0 && (
                <p className="text-xs text-muted-foreground">
                  {t('modelInspector.detectedVisemeRig', {
                    source: visemeSourceLabel(detected.source, t),
                    count: detected.detectedCount,
                  })}
                </p>
              )}
              <Label>{t('modelInspector.scene')}</Label>
              <Select
                value={sceneIndex === null ? null : String(sceneIndex)}
                onValueChange={(value) => {
                  if (value !== null) {
                    setAudition(null);
                    setScene({ index: Number(value), sourceRevision: model.sourceRevision });
                  }
                }}
              >
                {model.scenes.map((item, index) => (
                  <SelectItem key={index} value={String(index)}>
                    {item.name || t('modelInspector.unnamed')} [{index + 1}]
                  </SelectItem>
                ))}
              </Select>
              {sceneIndex !== null && !model.animationOnly && (
                <ModelClipPreview
                  key={`${assetId}:${model.sourceRevision}:${sceneIndex}`}
                  ownerTabId={ownerTabId}
                  assetId={assetId}
                  sceneIndex={sceneIndex}
                  sourceRevision={model.sourceRevision}
                  clipIndex={clipIndex}
                  overrides={overrides}
                  durationMs={
                    externalClip
                      ? Math.round(externalClip.durationSeconds * 1000)
                      : clipIndex === null
                        ? Math.max(
                            1,
                            ...(overrides.layers ?? []).map((layer) => {
                              const clip = previewOptions?.clips.find(
                                (item) => item.key === layer.clip,
                              );
                              return Math.round(
                                ((model.clips[clip?.index ?? -1]?.durationSeconds ?? 0) *
                                  (layer.loopMode === 'ping-pong' ? 2000 : 1000)) /
                                  (layer.rate ?? 1),
                              );
                            }),
                          )
                        : Math.round(model.clips[clipIndex]!.durationSeconds * 1000)
                  }
                  onError={setError}
                />
              )}
              {previewOptions && result.ok && !model.animationOnly && (
                <details
                  onToggle={(event) => {
                    if (event.currentTarget.open) setAuditionOpened(true);
                  }}
                >
                  <summary>{t('stageModel.auditionControls')}</summary>
                  {model.expressions?.map((expression) => (
                    <label key={expression.name} className="block text-xs">
                      {t('modelInspector.expressionWeight', { name: expression.name })}
                      <input
                        type="range"
                        className="block w-full"
                        min={0}
                        max={1}
                        step={0.01}
                        value={overrides.expressionWeights?.[expression.name] ?? 0}
                        onChange={(event) =>
                          setOverrides({
                            expressionWeights: {
                              ...overrides.expressionWeights,
                              [expression.name]: Number(event.currentTarget.value),
                            },
                          })
                        }
                      />
                    </label>
                  ))}
                  {model.springBones && (
                    <label className="block text-xs">
                      {t('modelInspector.springBonePreview')}
                      <select
                        className="block w-full rounded border bg-background"
                        value={overrides.springBonePreview ?? 'neutral'}
                        onChange={(event) =>
                          setOverrides({
                            springBonePreview:
                              event.currentTarget.value === 'live' ? 'live' : 'neutral',
                          })
                        }
                      >
                        <option value="neutral">{t('modelInspector.springNeutral')}</option>
                        <option value="live">{t('modelInspector.springLive')}</option>
                      </select>
                    </label>
                  )}
                  {model.meta && (
                    <label className="block text-xs">
                      {t('modelInspector.externalVrma')}
                      <select
                        className="block w-full rounded border bg-background"
                        value={overrides.externalVrma ? JSON.stringify(overrides.externalVrma) : ''}
                        onChange={(event) => {
                          const option = vrmaClips.find(
                            (item) =>
                              JSON.stringify({ assetId: item.assetId, clip: item.clip }) ===
                              event.currentTarget.value,
                          );
                          setAudition(null);
                          setOverrides({
                            layers: undefined,
                            externalVrma: option
                              ? { assetId: option.assetId, clip: option.clip }
                              : undefined,
                          });
                        }}
                      >
                        <option value="">—</option>
                        {vrmaClips.map((item) => {
                          const key = JSON.stringify({ assetId: item.assetId, clip: item.clip });
                          return (
                            <option key={key} value={key}>
                              {item.label}
                            </option>
                          );
                        })}
                      </select>
                    </label>
                  )}
                  {!!overrides.layers?.length && (
                    <p className="text-xs text-muted-foreground">
                      {t('stageModel.layerAuditionHelp')}
                    </p>
                  )}
                  <ModelMorphWeightsFields
                    options={previewOptions.morphs}
                    value={overrides.morphWeights ?? {}}
                    live
                    onChange={(morphWeights) =>
                      setOverrides({
                        morphWeights: Object.keys(morphWeights).length ? morphWeights : undefined,
                      })
                    }
                  />
                  <ModelVisibilityFields
                    options={previewOptions.writable}
                    value={overrides.nodeVisibility ?? {}}
                    onChange={(nodeVisibility) =>
                      setOverrides({
                        nodeVisibility: Object.keys(nodeVisibility).length
                          ? nodeVisibility
                          : undefined,
                      })
                    }
                  />
                  {(overrides.layers ?? []).map((layer, index) => (
                    <ModelPlaybackFields
                      key={index}
                      value={layer}
                      clips={previewOptions!.clips}
                      nodes={previewOptions!.writable}
                      disabled={false}
                      audition
                      onChange={({ clock: _clock, ...patch }) =>
                        setOverrides({
                          layers: overrides.layers!.map((item, i) =>
                            i === index
                              ? { ...item, ...patch, layer: patch.layer ?? item.layer }
                              : item,
                          ),
                        })
                      }
                      onRemove={() => {
                        const layers = overrides.layers!.filter((_, i) => i !== index);
                        setOverrides({ layers: layers.length ? layers : undefined });
                      }}
                    />
                  ))}
                  <label className="block text-xs">
                    {t('stageModel.addClip')}
                    <select
                      className="block w-full rounded border bg-background"
                      value=""
                      onChange={(event) => {
                        const clip = event.currentTarget.value;
                        const layer = Array.from({ length: 8 }, (_, i) => i).find(
                          (i) => !overrides.layers?.some((item) => item.layer === i),
                        );
                        if (!clip || layer === undefined) return;
                        setAudition(null);
                        setOverrides({
                          externalVrma: undefined,
                          layers: [...(overrides.layers ?? []), { layer, clip, loopMode: 'loop' }],
                        });
                      }}
                    >
                      <option value="">—</option>
                      {previewOptions.clips.map((clip) => (
                        <option key={clip.key} value={clip.key}>
                          {clip.label}
                        </option>
                      ))}
                    </select>
                  </label>
                  <Button
                    size="sm"
                    variant="outline"
                    onClick={() => {
                      setAudition(null);
                      setAuditionOverrides(null);
                    }}
                  >
                    {t('stageModel.resetAudition')}
                  </Button>
                </details>
              )}
              {session && revision !== null && sceneIndex !== null && !model.animationOnly && (
                <ModelStageImportDialog
                  key={`${session}:${revision}:${assetId}:${model.sourceRevision}:${sceneIndex}`}
                  session={session}
                  revision={revision}
                  assetId={assetId}
                  model={model}
                  sceneIndex={sceneIndex}
                />
              )}
              <details open>
                <summary className="text-sm">{t('modelInspector.hierarchy')}</summary>
                <div className="max-h-64 overflow-auto text-xs">
                  {targets
                    .filter((target) => target.id.startsWith(`node:${sceneIndex}:`))
                    .map((target) => (
                      <div
                        key={target.id}
                        className="py-1"
                        style={{
                          paddingInlineStart:
                            target.target.kind === 'node'
                              ? (target.target.path.length - 1) * 12
                              : 0,
                        }}
                      >
                        {target.label}
                      </div>
                    ))}
                </div>
              </details>
              {!!model.skins?.length && (
                <details>
                  <summary>
                    {t('modelInspector.skins')} ({model.skins.length})
                  </summary>
                  {model.skins.map((skin, index) => (
                    <div key={index} className="py-2 text-xs">
                      <div className="font-medium">
                        {skin.name || t('modelInspector.unnamed')} ·{' '}
                        {t('modelInspector.joints', { count: skin.joints.length })}
                      </div>
                      {skin.joints.map(({ node }, joint) => (
                        <div className="text-muted-foreground" key={joint}>
                          {model.nodes[node]?.name || `#${node}`}
                        </div>
                      ))}
                    </div>
                  ))}
                </details>
              )}
              {!!model.meshes?.some((mesh) => mesh.morphTargets.length) && (
                <details>
                  <summary>{t('modelInspector.morphTargets')}</summary>
                  {model.meshes.map((mesh, index) =>
                    mesh.morphTargets.map((target, ordinal) => (
                      <div key={index + ':' + ordinal} className="py-1 text-xs">
                        {t('modelInspector.morphTargetInfo', {
                          mesh: index + 1,
                          ordinal: ordinal + 1,
                          name: target.name || t('modelInspector.unnamed'),
                          weight: target.defaultWeight,
                          count: target.sparseDeltaCount,
                        })}
                      </div>
                    )),
                  )}
                </details>
              )}
              <details>
                <summary className="text-sm">
                  {t('modelInspector.clips')} ({model.clips.length})
                </summary>
                {model.clips.map((clip, index) => (
                  <div key={index} className="space-y-1 py-2 text-xs">
                    <div className="font-medium">
                      {clip.name || t('modelInspector.unnamed')} ·{' '}
                      {t('modelInspector.duration', { seconds: clip.durationSeconds })}
                    </div>
                    <Button
                      size="sm"
                      variant="outline"
                      aria-pressed={clipIndex === index}
                      disabled={
                        sceneIndex === null ||
                        (!clip.channels.length && !clip.morphChannels?.length) ||
                        clip.durationSeconds <= 0 ||
                        !clip.channels.every(
                          ({ node }) => sceneNodes.has(node) && model.nodes[node]?.decomposable,
                        ) ||
                        !(clip.morphChannels ?? []).every(({ node }) => sceneNodes.has(node))
                      }
                      onClick={() => {
                        setOverrides({ layers: undefined, externalVrma: undefined });
                        setAudition(
                          clipIndex === index || sceneIndex === null
                            ? null
                            : {
                                index,
                                scene: sceneIndex,
                                sourceRevision: model.sourceRevision,
                              },
                        );
                      }}
                    >
                      {t(clipIndex === index ? 'stageModel.stopAudition' : 'stageModel.audition')}
                    </Button>
                    {clip.channels.map((channel, channelIndex) => (
                      <div key={channelIndex} className="text-muted-foreground">
                        {model.nodes[channel.node]?.name || `#${channel.node}`} · {channel.path} ·{' '}
                        {channel.interpolation} ·{' '}
                        {t('modelInspector.keys', { count: channel.keyCount })}
                      </div>
                    ))}
                    {clip.morphChannels?.map((channel, channelIndex) => (
                      <div key={'morph:' + channelIndex} className="text-muted-foreground">
                        {model.nodes[channel.node]?.name || `#${channel.node}`} ·{' '}
                        {model.meshes?.[model.nodes[channel.node]?.mesh ?? -1]?.morphTargets[
                          channel.target
                        ]?.name || `#${channel.target}`}{' '}
                        · {channel.interpolation} ·{' '}
                        {t('modelInspector.keys', { count: channel.keyCount })}
                      </div>
                    ))}
                  </div>
                ))}
              </details>
              <details open>
                <summary className="text-sm">
                  {t('modelInspector.materials')} ({model.materials.length})
                </summary>
                {model.materials.map((material, index) => {
                  const slot = material.baseColorTexture;
                  const image = slot ? model.images[slot.image] : undefined;
                  const slotBindings = bindings.filter(
                    (binding): binding is Extract<ModelBinding, { kind: 'material' }> =>
                      binding.kind === 'material' &&
                      model.bindings.some(
                        (resolved) =>
                          resolved.bindingKey === binding.bindingKey &&
                          resolved.resolvedIndex === index,
                      ),
                  );
                  // Multiple public aliases can address a slot. Prefer its actual
                  // Image binding so a per-slot edit never creates a second override.
                  const bound =
                    slotBindings.find((binding) => binding.textureOverrides?.baseColor) ??
                    slotBindings.find(
                      (binding) =>
                        binding.material || Object.keys(binding.textureOverrides ?? {}).length > 0,
                    ) ??
                    slotBindings[0];
                  return (
                    <div key={index} className="space-y-1 py-2 text-xs">
                      <div>
                        {material.name || t('modelInspector.unnamed')} · {material.alphaMode}
                      </div>
                      {
                        <div className="flex items-center justify-between gap-2">
                          <span>
                            {t('modelInspector.baseColor')} ·{' '}
                            {slot
                              ? image?.name || image?.mimeType || `#${slot.image}`
                              : t('modelInspector.embedded')}
                            {bound?.textureOverrides?.baseColor && (
                              <span className="block text-muted-foreground">
                                {t('modelInspector.image')}:{' '}
                                {imageAssets.find(
                                  (asset) =>
                                    asset.id === bound.textureOverrides?.baseColor?.$ref.id,
                                )?.label ?? bound.textureOverrides.baseColor.$ref.id}
                              </span>
                            )}
                          </span>
                          <Button
                            size="sm"
                            variant="outline"
                            disabled={extracting}
                            onClick={() =>
                              setEditing({
                                key: bound?.bindingKey ?? null,
                                targetId: `material:${index}`,
                              })
                            }
                          >
                            {t('modelInspector.bindImage')}
                          </Button>
                          {slot && image?.dependency === null && (
                            <Button
                              size="sm"
                              variant="outline"
                              disabled={extracting}
                              onClick={() => void extract(index, bound?.bindingKey)}
                            >
                              {t('modelInspector.extractTexture')}
                            </Button>
                          )}
                        </div>
                      }
                    </div>
                  );
                })}
              </details>
              <details>
                <summary className="text-sm">
                  {t('modelInspector.dependencies')} ({model.dependencies.length})
                </summary>
                {model.dependencies.map((dependency) => (
                  <div className="break-all py-1 text-xs" key={dependency.path}>
                    {dependency.path}
                  </div>
                ))}
              </details>
              <div className="flex items-center justify-between gap-2">
                <h4 className="text-sm font-medium">{t('modelInspector.bindings')}</h4>
                <Button size="sm" variant="outline" onClick={() => setEditing({ key: null })}>
                  {t('modelInspector.add')}
                </Button>
              </div>
              {bindings.map((binding, index) => {
                const resolved = model.bindings.find(
                  (item) => item.bindingKey === binding.bindingKey,
                );
                const findings = result.diagnostics.filter(
                  (item) =>
                    item.path.includes(`/modelBindings/${index}`) &&
                    (item.path.endsWith(`/modelBindings/${index}`) ||
                      item.path.includes(`/modelBindings/${index}/`)),
                );
                return (
                  <div key={binding.bindingKey} className="space-y-1 border-t py-2 text-xs">
                    <div className="flex items-center justify-between gap-2">
                      <span className="font-mono">
                        {binding.bindingKey} · {binding.kind}
                      </span>
                      <div className="flex gap-1">
                        <Button
                          size="sm"
                          variant="outline"
                          onClick={() => setEditing({ key: binding.bindingKey })}
                        >
                          {t('modelInspector.edit')}
                        </Button>
                        <Button
                          size="sm"
                          variant="ghost"
                          onClick={() => void commit(binding.bindingKey, null)}
                        >
                          {t('modelInspector.remove')}
                        </Button>
                      </div>
                    </div>
                    <div className="break-all text-muted-foreground">
                      {binding.kind === 'node'
                        ? [binding.scene, ...binding.path]
                            .map(
                              (part) =>
                                part.name +
                                (part.occurrence === undefined ? '' : ` [${part.occurrence + 1}]`),
                            )
                            .join(' / ')
                        : binding.kind === 'clip'
                          ? binding.clip.name
                          : binding.kind === 'material'
                            ? binding.sourceMaterial.name
                            : 'name' in binding.target
                              ? binding.target.name
                              : JSON.stringify(binding.target)}
                    </div>
                    {resolved?.resolvedIndex === undefined &&
                      !resolved?.resolvedMorphTargets?.length && (
                        <p className="text-destructive">{t('modelInspector.review')}</p>
                      )}
                    {findings.map((finding) => (
                      <p key={finding.code} className="text-destructive">
                        {finding.message}
                      </p>
                    ))}
                    {binding.sourceRevision && binding.sourceRevision !== model.sourceRevision && (
                      <p className="text-muted-foreground">{t('modelInspector.revisionChanged')}</p>
                    )}
                  </div>
                );
              })}
              {editing && (
                <BindingEditor
                  key={`${model.sourceRevision}:${revision}:${editing.key}:${editing.targetId}`}
                  existing={current}
                  initialTarget={editing.targetId}
                  targets={targets}
                  bindings={bindings}
                  images={imageAssets}
                  materials={
                    isAuthoringProjectView(project)
                      ? Object.values(project.materials).filter(
                          (record) =>
                            resolveMaterialData(project, record.id).data?.role === 'engine-3d',
                        )
                      : []
                  }
                  sourceRevision={model.sourceRevision}
                  onCancel={() => setEditing(null)}
                  onCommit={commit}
                />
              )}
            </>
          );
        })()}
    </section>
  );
}

function BindingEditor({
  existing,
  initialTarget,
  targets,
  bindings,
  images,
  materials,
  sourceRevision,
  onCancel,
  onCommit,
}: {
  existing?: ModelBinding;
  initialTarget?: string;
  targets: ModelBindingTarget[];
  bindings: ModelBinding[];
  images: AuthoringProject['assets'][string][];
  materials: AuthoringProject['materials'][string][];
  sourceRevision: string;
  onCancel: () => void;
  onCommit: (key: string, binding: ModelBinding) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const [key, setKey] = useState(existing?.bindingKey ?? '');
  const [targetId, setTargetId] = useState<string | null>(() => {
    if (initialTarget) return initialTarget;
    // A rename of a current morph binding must not force a new selector.
    // A stale ordinal must still be explicitly reconfirmed against this source.
    if (
      existing?.kind !== 'morph' ||
      (existing.sourceRevision && existing.sourceRevision !== sourceRevision)
    )
      return null;
    const selector = existing.target;
    return 'name' in selector
      ? `morph:name:${selector.name}`
      : 'mesh' in selector
        ? `morph:${selector.mesh}:${selector.ordinal}`
        : `morph:node:${selector.node}:${selector.ordinal}`;
  });
  const [channelIds, setChannelIds] = useState<Partial<Record<ModelTextureChannel, string>>>(
    existing?.kind === 'material'
      ? Object.fromEntries(
          modelTextureChannelValues.flatMap((channel) => {
            const id = existing.textureOverrides?.[channel]?.$ref.id;
            return id ? [[channel, id]] : [];
          }),
        )
      : {},
  );
  const [materialId, setMaterialId] = useState(
    existing?.kind === 'material' ? (existing.material?.$ref.id ?? '') : '',
  );
  const [busy, setBusy] = useState(false);
  const target = targets.find((item) => item.id === targetId);
  const candidates = existing
    ? targets.filter((item) => item.target.kind === existing.kind)
    : targets;
  const validKey =
    entityIdPattern.test(key) &&
    !bindings.some((item) => item.bindingKey === key && item.bindingKey !== existing?.bindingKey);
  return (
    <div className="space-y-2 rounded border p-2">
      <Label>{t('modelInspector.key')}</Label>
      <Input
        value={key}
        aria-label={t('modelInspector.key')}
        disabled={(!!existing && existing.kind !== 'morph') || busy}
        onChange={(event) => setKey(event.currentTarget.value)}
      />
      <Label>{t('modelInspector.target')}</Label>
      <Select
        value={targetId}
        onValueChange={setTargetId}
        items={candidates.map((item) => ({
          value: item.id,
          label: `${item.target.kind} · ${item.label}`,
        }))}
      >
        <SelectTrigger>
          <SelectValue placeholder={t('modelInspector.selectTarget')} />
        </SelectTrigger>
        <SelectContent>
          {candidates.map((item) => (
            <SelectItem key={item.id} value={item.id}>
              {item.target.kind} · {item.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
      {target?.target.kind === 'material' && (
        <>
          <Label>{t('modelInspector.image')}</Label>
          <Select
            value={channelIds.baseColor ?? null}
            onValueChange={(id) =>
              setChannelIds((current) => ({ ...current, baseColor: id ?? undefined }))
            }
            items={images.map((image) => ({ value: image.id, label: image.label }))}
            placeholderItem={t('modelInspector.embedded')}
          >
            <SelectTrigger aria-label={t('modelInspector.image')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              {images.map((image) => (
                <SelectItem key={image.id} value={image.id}>
                  {image.label}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
          {modelTextureChannelValues
            .filter((channel) => channel !== 'baseColor')
            .map((channel) => (
              <label key={channel} className="block space-y-1">
                {t(`lighting.${channel}`)}
                <select
                  className="block w-full rounded border bg-background"
                  disabled={busy}
                  value={channelIds[channel] ?? ''}
                  onChange={(event) => {
                    const id = event.currentTarget.value;
                    setChannelIds((current) => ({ ...current, [channel]: id || undefined }));
                  }}
                >
                  <option value="">{t('modelInspector.embedded')}</option>
                  {images.map((image) => (
                    <option key={image.id} value={image.id}>
                      {image.label}
                    </option>
                  ))}
                </select>
              </label>
            ))}
          <label className="block space-y-1">
            {t('lighting.material')}
            <select
              className="block w-full rounded border bg-background"
              disabled={busy}
              value={materialId}
              onChange={(event) => setMaterialId(event.currentTarget.value)}
            >
              <option value="">{t('lighting.inherit')}</option>
              {materials.map((material) => (
                <option key={material.id} value={material.id}>
                  {material.label}
                </option>
              ))}
            </select>
          </label>
        </>
      )}
      <div className="flex justify-end gap-2">
        <Button size="sm" variant="ghost" onClick={onCancel} disabled={busy}>
          {t('modelInspector.cancel')}
        </Button>
        <Button
          size="sm"
          disabled={!target || !validKey || busy}
          onClick={async () => {
            if (!target) return;
            setBusy(true);
            try {
              const next = bindingForTarget(target, key, sourceRevision);
              if (next.kind === 'material') {
                if (materialId)
                  next.material = { $ref: { collection: 'materials', id: materialId } };
                const channels = Object.fromEntries(
                  modelTextureChannelValues.flatMap((channel) => {
                    const id = channelIds[channel];
                    return id ? [[channel, { $ref: { collection: 'assets' as const, id } }]] : [];
                  }),
                );
                next.textureOverrides = Object.keys(channels).length ? channels : undefined;
              }
              if (
                existing &&
                key !== existing.bindingKey &&
                !window.confirm(t('modelInspector.renameWarning'))
              )
                return;
              await onCommit(existing?.bindingKey ?? key, next);
            } finally {
              setBusy(false);
            }
          }}
        >
          {t('modelInspector.apply')}
        </Button>
      </div>
    </div>
  );
}
