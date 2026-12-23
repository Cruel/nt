import { useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import {
  Box,
  Film,
  Layers,
  Palette,
  PersonStanding,
  Play,
  Smile,
  SunMedium,
  X,
} from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import type { ModelOccurrenceAuditionLayers } from '../../../shared/focused-preview-contracts';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { modelTextureChannelValues } from '../../../shared/project-schema/authoring-assets';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import {
  useModelAssetInspection,
  useModelAssetCatalog,
  vrmaClipOptionKey,
} from '../assets/useVrmaClips';
import { InspectorSection } from './inspector/InspectorSection';
import { HumanoidModelFields } from './HumanoidModelFields';
import {
  ModelActionSelect,
  ModelMorphWeightsFields,
  ModelPlaybackFields,
  ModelVisibilityFields,
} from './ModelPlaybackFields';
import {
  modelDrawableConflict,
  modelSceneIndex,
  modelOccurrenceSelectors,
  modelRootOwnershipTransform,
  modelNodeRestChannels,
  resolveModelOccurrenceEditor,
  type ModelAttachment,
  type ModelSelector,
} from './model-occurrence-editing';

const ref = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
type Override = NonNullable<ModelAttachment['nodeOverrides']>[string];
type Clip = NonNullable<ModelAttachment['clips']>[number];
type SlotOverride = NonNullable<ModelAttachment['materialOverrides']>[string];

const AXIS_BADGE_STYLES = [
  'bg-rose-500/15 text-rose-500 border-rose-500/30',
  'bg-emerald-500/15 text-emerald-500 border-emerald-500/30',
  'bg-sky-500/15 text-sky-500 border-sky-500/30',
] as const;

function CountBadge({ count }: { count: number }) {
  if (count <= 0) return null;
  return (
    <span className="rounded bg-muted px-1.5 py-0.2 text-[10px] font-normal text-muted-foreground">
      {count}
    </span>
  );
}

function Selector({
  label,
  value,
  options,
  disabled,
  onChange,
  empty = '—',
}: {
  label: string;
  value: string;
  options: ModelSelector[];
  disabled: boolean;
  onChange: (key: string) => void;
  empty?: string;
}) {
  const hasUnknown = Boolean(value && !options.some((option) => option.key === value));
  return (
    <div className="space-y-1">
      <span className="block text-[11px] text-muted-foreground">{label}</span>
      <Select
        items={[
          ...(hasUnknown ? [{ value, label: value }] : []),
          ...options.map(({ key, label }) => ({ value: key, label })),
        ]}
        value={value || null}
        placeholderItem={empty}
        disabled={disabled}
        onValueChange={(next) => onChange(next ?? '')}
      >
        <SelectTrigger size="sm" aria-label={label} className="w-full">
          <SelectValue />
        </SelectTrigger>
        <SelectContent>
          {hasUnknown && <SelectItem value={value}>{value}</SelectItem>}
          {options.map((option) => (
            <SelectItem key={option.key} value={option.key}>
              {option.label}
            </SelectItem>
          ))}
        </SelectContent>
      </Select>
    </div>
  );
}

function KeyList({
  action,
  empty,
  label,
  values,
  options,
  disabled,
  onChange,
}: {
  action: string;
  empty?: string;
  label: string;
  values: string[];
  options: ModelSelector[];
  disabled: boolean;
  onChange: (keys: string[]) => void;
}) {
  const { t } = useTranslation('workspace');
  const selected = new Set(
    options.filter((option) => values.includes(option.key)).map((option) => option.index),
  );
  return (
    <div role="group" aria-label={label} className="space-y-1">
      {(values.length > 0 || empty) && (
        <div className="flex justify-between gap-2 text-[11px] text-muted-foreground">
          <span>{label}</span>
          {!values.length && <span>{empty}</span>}
        </div>
      )}
      {values.map((key) => (
        <div
          className="flex items-center justify-between gap-1 rounded bg-muted/40 px-1.5 py-0.5"
          key={key}
        >
          <span className="min-w-0 break-all text-xs">
            {options.find((option) => option.key === key)?.label ?? key}
          </span>
          <Button
            type="button"
            size="icon-xs"
            variant="ghost"
            disabled={disabled}
            aria-label={t('stageModel.remove') + ' ' + key}
            onClick={() => onChange(values.filter((value) => value !== key))}
          >
            <X className="size-3" aria-hidden="true" />
          </Button>
        </div>
      ))}
      <ModelActionSelect
        label={action}
        options={options.filter((option) => !selected.has(option.index))}
        disabled={disabled}
        onChange={(key) => {
          if (key) onChange([...values, key]);
        }}
      />
    </div>
  );
}

export function StageModelInspector({
  node,
  pickedNode,
  project,
  disabled,
  hideHeader = false,
  onShadowsChange,
  onCommit,
  onRegion,
  onError,
  onAudition,
  auditionLayers,
  onAuditionLayers,
  transientScrub,
}: {
  node: StageNodeData;
  pickedNode?: number;
  project: AuthoringProject;
  disabled: boolean;
  hideHeader?: boolean;
  onShadowsChange?: (patch: Pick<ModelAttachment, 'castShadows' | 'receiveShadows'>) => void;
  onCommit: (
    model: StageNodeData['model'],
    transform?: StageNodeData['transform'],
  ) => Promise<boolean>;
  onRegion: (
    field: 'inputRegion' | 'inputRegions',
    value: StageNodeData['inputRegion'] | StageNodeData['inputRegions'],
  ) => Promise<boolean>;
  onError: (error: string | null) => void;
  onAudition?: (clip: string, assetId: string, sourceRevision: string, durationMs: number) => void;
  auditionLayers?: ModelOccurrenceAuditionLayers;
  onAuditionLayers?: (
    layers: ModelOccurrenceAuditionLayers,
    assetId: string,
    sourceRevision: string,
    durationMs: number,
  ) => void;
  transientScrub?: StageTransientScrubController;
}) {
  const { t } = useTranslation('workspace');
  const [pendingAsset, setPendingAsset] = useState('');
  const [pendingScene, setPendingScene] = useState<Pick<ModelAttachment, 'scene' | 'sceneOrdinal'>>(
    {},
  );
  const [inspectedNode, setSelectedNode] = useState('');
  const [draftMode, setDraftMode] = useState<{ key: string; mode: 'replace' | 'additive' } | null>(
    null,
  );
  const [overridesOpen, setOverridesOpen] = useState(pickedNode !== undefined);
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (pickedNode !== undefined) setOverridesOpen(true);
  }, [pickedNode]);

  const commitQueueRef = useRef<Promise<void>>(Promise.resolve());
  const commitSeqRef = useRef(0);
  const pendingPatchSeqRef = useRef(0);
  const latestValueRef = useRef(node.model);
  latestValueRef.current = node.model;
  const latestCommitRef = useRef(onCommit);
  latestCommitRef.current = onCommit;
  const pendingPatchRef = useRef<Partial<ModelAttachment>>({});
  const pendingPatchTimerRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const asset = node.model?.asset.$ref.id ?? pendingAsset;
  const record = project.assets[asset];
  const bindings = record?.data.modelBindings ?? [];
  const { result } = useModelAssetInspection(asset, onError);
  const metadata = result?.model;
  const model = node.model;
  const conflict = modelDrawableConflict(node);
  const { renderableAssetIds, vrmaClips } = useModelAssetCatalog(
    !disabled && !conflict && (!model || !!metadata?.meta),
    asset ? [asset] : [],
  );
  const selection = model ?? pendingScene;
  const scene = metadata
    ? modelSceneIndex(metadata, selection.scene, selection.sceneOrdinal)
    : null;
  const options =
    metadata && scene !== null ? modelOccurrenceSelectors(metadata, bindings, scene) : null;
  let resolved: ReturnType<typeof resolveModelOccurrenceEditor> | null = null;
  if (metadata && model) {
    try {
      resolved = resolveModelOccurrenceEditor(metadata, bindings, model);
    } catch {
      /* retain repair controls */
    }
  }
  const writable = !disabled && !!result?.ok && !metadata?.animationOnly;
  const auditionDuration = (layers: ModelOccurrenceAuditionLayers) =>
    Math.min(
      86_400_000,
      Math.max(
        1,
        ...layers.map((layer) => {
          const clip = resolved?.clips.find((item) => item.key === layer.clip);
          return Math.round(
            ((metadata?.clips[clip?.index ?? -1]?.durationSeconds ?? 0) *
              (layer.loopMode === 'ping-pong' ? 2000 : 1000)) /
              (layer.rate ?? 1),
          );
        }),
      ),
    );
  const submitAuditionLayers = (layers: ModelOccurrenceAuditionLayers) => {
    if (!metadata || !model || !onAuditionLayers) return;
    try {
      resolveModelOccurrenceEditor(metadata, bindings, {
        ...model,
        clips: layers.map(({ fadeMs: _fade, ...clip }) => clip),
      });
      onError(null);
      onAuditionLayers(layers, asset, metadata.sourceRevision, auditionDuration(layers));
    } catch (error) {
      onError(String(error));
    }
  };
  const commit = (
    next: StageNodeData['model'],
    explicitSeq?: number,
    patch?: Partial<ModelAttachment>,
  ) => {
    if (disabled) return Promise.resolve();
    const isStructural = !next || !model;
    if (isStructural && busy) return Promise.resolve();
    let seq: number;
    if (explicitSeq !== undefined) {
      seq = explicitSeq;
    } else {
      commitSeqRef.current += 1;
      seq = commitSeqRef.current;
      transientScrub?.markCommitted(true);
    }
    const run = async () => {
      if (patch) {
        const base = latestValueRef.current;
        if (!base) return;
        next = { ...base, ...patch };
      }
      if (isStructural) setBusy(true);
      try {
        let transform: StageNodeData['transform'];
        if (next) {
          const activeSession = useProjectStore.getState().projectSessionId;
          const activeRevision = useCommandStore.getState().nativeWorkingRevision;
          if (!metadata || !result?.ok || !activeSession || activeRevision === null || conflict)
            throw new Error(t('stageModel.unavailable'));
          resolveModelOccurrenceEditor(metadata, bindings, next);
          transform = modelRootOwnershipTransform(metadata, bindings, node, next);
          const fresh = await window.noveltea.nativeProjectInspectModelAsset(
            activeSession,
            activeRevision,
            asset,
          );
          if (
            !fresh.ok ||
            fresh.model?.sourceRevision !== metadata.sourceRevision ||
            useProjectStore.getState().projectSessionId !== activeSession ||
            useCommandStore.getState().nativeWorkingRevision !== activeRevision
          )
            throw new Error(t('modelInspector.revisionChanged'));
        }
        if (await latestCommitRef.current(next, transform)) {
          if (seq === commitSeqRef.current) {
            onError(null);
            if (!next) setPendingAsset('');
          }
        } else {
          if (seq === commitSeqRef.current) transientScrub?.cancel();
        }
      } catch (error) {
        if (seq === commitSeqRef.current) {
          transientScrub?.cancel();
          onError(error instanceof Error ? error.message : String(error));
        }
      } finally {
        if (isStructural) setBusy(false);
      }
    };
    const queued = commitQueueRef.current.then(run, run);
    commitQueueRef.current = queued;
    return queued;
  };
  const edit = (change: Partial<ModelAttachment>) => {
    const current = latestValueRef.current;
    if (disabled || !current) return;
    commitSeqRef.current += 1;
    pendingPatchSeqRef.current = commitSeqRef.current;
    transientScrub?.markCommitted(true);
    pendingPatchRef.current = { ...pendingPatchRef.current, ...change };
    if (pendingPatchTimerRef.current !== null) return;
    pendingPatchTimerRef.current = setTimeout(() => {
      pendingPatchTimerRef.current = null;
      const merged = pendingPatchRef.current;
      const patchSeq = pendingPatchSeqRef.current;
      pendingPatchRef.current = {};
      const base = latestValueRef.current;
      if (base && Object.keys(merged).length > 0) {
        void commit({ ...base, ...merged }, patchSeq, merged);
      }
    }, 0);
  };
  const setMaterialOverride = (key: string, patch: Partial<SlotOverride>) => {
    if (!model) return;
    const overrides = { ...model.materialOverrides };
    const next = { ...overrides[key], ...patch };
    for (const field of Object.keys(next) as (keyof SlotOverride)[]) {
      if (next[field] === undefined) delete next[field];
    }
    if (Object.keys(next).length) overrides[key] = next;
    else delete overrides[key];
    edit({ materialOverrides: Object.keys(overrides).length ? overrides : undefined });
  };
  const setOverride = (key: string, next?: Override) => {
    if (!model) return;
    const values = { ...model.nodeOverrides };
    if (next && (next.position || next.rotationDeg || next.scale)) values[key] = next;
    else delete values[key];
    edit({ nodeOverrides: Object.keys(values).length ? values : undefined });
  };
  const setClip = (index: number, next?: Clip) => {
    const values = [...(model?.clips ?? [])];
    if (next) values[index] = next;
    else values.splice(index, 1);
    edit({ clips: values.length ? values : undefined });
  };
  const updateShadows = (patch: Pick<ModelAttachment, 'castShadows' | 'receiveShadows'>) => {
    if (onShadowsChange) onShadowsChange(patch);
    else edit(patch);
  };
  const pickedSelector =
    pickedNode === undefined
      ? undefined
      : resolved?.nodes.find(({ index }) => index === pickedNode)?.key;
  const selectionKey = pickedNode === undefined ? inspectedNode : (pickedSelector ?? '');
  const selectionIndex = resolved?.nodes.find((item) => item.key === selectionKey)?.index;
  const selectedNode =
    resolved?.nodes.find(
      (item) =>
        item.index === selectionIndex && Object.hasOwn(model?.nodeOverrides ?? {}, item.key),
    )?.key ?? selectionKey;
  const selectedOverride = model?.nodeOverrides?.[selectedNode];
  const mode = selectedOverride
    ? (selectedOverride.mode ?? 'replace')
    : draftMode?.key === selectedNode
      ? draftMode.mode
      : 'replace';
  const rest = modelNodeRestChannels(
    selectionIndex === undefined ? undefined : metadata?.nodes[selectionIndex],
  );
  const nodeWritable = writable && !!resolved?.writable.some(({ key }) => key === selectedNode);

  const expressionAndMorphCount =
    Object.keys(model?.expressionWeights ?? {}).length +
    Object.keys(model?.morphWeights ?? {}).length;
  const morphOptions = resolved?.morphs ?? options?.morphs ?? [];
  const hasWeights =
    !!metadata?.expressions?.length || morphOptions.length > 0 || expressionAndMorphCount > 0;
  const clipCount = model?.clips?.length ?? 0;
  const hasClips =
    !!options?.clips.length ||
    !!model?.excludedClips?.length ||
    clipCount > 0 ||
    (!!metadata?.meta && vrmaClips.length > 0) ||
    auditionLayers !== undefined;
  const humanoidActiveCount = (model?.gaze ? 1 : 0) + (model?.ik?.length ?? 0);
  const overrideCount =
    Object.keys(model?.materialOverrides ?? {}).length +
    Object.keys(model?.textureOverrides ?? {}).length +
    Object.keys(model?.nodeOverrides ?? {}).length +
    Object.keys(model?.nodeVisibility ?? {}).length;
  const trackableRegions = (node.inputRegions ?? []).filter(
    (region) => region.shape === 'box' || region.shape === 'rect',
  );
  const hasTrackableLegacyRegion =
    !!node.inputRegion && (node.inputRegion.shape === 'box' || node.inputRegion.shape === 'rect');

  return (
    <div
      className={hideHeader ? 'space-y-2 text-xs' : 'mt-4 space-y-2 text-xs'}
      aria-label={t('stageModel.title')}
    >
      {!hideHeader && <h3 className="font-medium">{t('stageModel.title')}</h3>}
      {!model && conflict && <p className="text-muted-foreground">{t('stageModel.conflict')}</p>}

      <InspectorSection
        title={t('stageModel.assetAndScene')}
        icon={<Box className="size-3 text-purple-500" aria-hidden="true" />}
        defaultOpen
      >
        {!model && !disabled && !conflict && (
          <Selector
            label={t('stageModel.asset')}
            value={pendingAsset}
            options={Object.values(project.assets)
              .filter((item) => item.data.kind === 'model' && renderableAssetIds.includes(item.id))
              .map((item, index) => ({ key: item.id, index, label: item.label }))}
            disabled={busy}
            onChange={(key) => {
              setPendingAsset(key);
              setPendingScene({});
            }}
          />
        )}
        {model && (
          <div className="flex items-center justify-between gap-2">
            <span className="truncate font-medium text-foreground">{record?.label ?? asset}</span>
            {!hideHeader && (
              <Button
                type="button"
                size="xs"
                variant="ghost"
                disabled={disabled || busy}
                onClick={() => void commit(undefined)}
              >
                {t('stageModel.remove')}
              </Button>
            )}
          </div>
        )}
        {!!asset && !result && (
          <p className="text-muted-foreground">{t('modelInspector.loading')}</p>
        )}
        {result && !result.ok && (
          <p role="alert" className="text-destructive">
            {result.diagnostics[0]?.message ?? t('stageModel.unavailable')}
          </p>
        )}
        {metadata && (
          <>
            <Selector
              label={t('modelInspector.scene')}
              value={
                selection.sceneOrdinal || selection.scene
                  ? scene === null
                    ? ''
                    : String(scene)
                  : ''
              }
              options={metadata.scenes.map((item, index) => ({
                key: String(index),
                index,
                label:
                  item.name &&
                  metadata.scenes.filter((other) => other.name === item.name).length === 1
                    ? item.name
                    : `${item.name || t('modelInspector.unnamed')} [${index + 1}]`,
              }))}
              disabled={!writable}
              empty={t('stageModel.defaultScene')}
              onChange={(key) => {
                const index = Number(key);
                const item = metadata.scenes[index];
                const name = item?.name;
                const unique =
                  name && metadata.scenes.filter((other) => other.name === name).length === 1;
                const next =
                  key === ''
                    ? { scene: undefined, sceneOrdinal: undefined }
                    : unique
                      ? { scene: name, sceneOrdinal: undefined }
                      : {
                          scene: undefined,
                          sceneOrdinal: { index, sourceRevision: metadata.sourceRevision },
                        };
                if (model) edit(next);
                else setPendingScene(next);
              }}
            />
            {selection.sceneOrdinal &&
              selection.sceneOrdinal.sourceRevision !== metadata.sourceRevision && (
                <p role="alert" className="text-destructive">
                  {t('modelInspector.revisionChanged')}
                </p>
              )}
            {!model && (
              <Button
                type="button"
                size="xs"
                variant="outline"
                disabled={!writable || scene === null}
                onClick={() => void commit({ asset: ref(asset), ...pendingScene })}
              >
                {t('stageModel.attach')}
              </Button>
            )}
            {model && options && (
              <>
                <KeyList
                  label={t('stageModel.roots')}
                  action={t('stageModel.addRoot')}
                  empty={t('stageModel.wholeScene')}
                  values={model.roots ?? []}
                  options={options.nodes}
                  disabled={!writable}
                  onChange={(roots) => edit({ roots: roots.length ? roots : undefined })}
                />
                <div className="grid grid-cols-2 items-center gap-2">
                  <span className="text-[11px] text-muted-foreground">
                    {t('stageModel.rootMode')}
                  </span>
                  <Select
                    items={[
                      { value: 'model-owned', label: t('stageModel.modelOwned') },
                      { value: 'stage-owned', label: t('stageModel.stageOwned') },
                    ]}
                    disabled={!writable}
                    value={model.rootTransformMode ?? 'model-owned'}
                    onValueChange={(next) => {
                      if (next)
                        edit({
                          rootTransformMode: next as ModelAttachment['rootTransformMode'],
                        });
                    }}
                  >
                    <SelectTrigger
                      size="sm"
                      aria-label={t('stageModel.rootMode')}
                      className="w-full"
                    >
                      <SelectValue />
                    </SelectTrigger>
                    <SelectContent>
                      <SelectItem value="model-owned">{t('stageModel.modelOwned')}</SelectItem>
                      <SelectItem value="stage-owned">{t('stageModel.stageOwned')}</SelectItem>
                    </SelectContent>
                  </Select>
                </div>
              </>
            )}
          </>
        )}
      </InspectorSection>

      {metadata && model && options && (
        <>
          {hasWeights && (
            <InspectorSection
              title={t('stageModel.expressionsAndMorphs')}
              icon={<Smile className="size-3 text-amber-500" aria-hidden="true" />}
              badge={<CountBadge count={expressionAndMorphCount} />}
              defaultOpen
            >
              {metadata.expressions?.length || Object.keys(model.expressionWeights ?? {}).length ? (
                <ModelMorphWeightsFields
                  expression
                  min={0}
                  max={1}
                  options={(metadata.expressions ?? []).map(({ name }) => ({
                    key: name,
                    label: name,
                    defaultWeight: 0,
                  }))}
                  value={model.expressionWeights ?? {}}
                  disabled={!writable}
                  onScrub={
                    transientScrub
                      ? (expressionWeights) => {
                          commitSeqRef.current += 1;
                          transientScrub.previewOps([
                            {
                              op: 'add',
                              path: '/model/expressionWeights',
                              value: expressionWeights,
                            },
                          ]);
                        }
                      : undefined
                  }
                  onScrubCancel={
                    transientScrub
                      ? () => {
                          commitSeqRef.current += 1;
                          transientScrub.cancel();
                        }
                      : undefined
                  }
                  onChange={(expressionWeights) =>
                    edit({
                      expressionWeights: Object.keys(expressionWeights).length
                        ? expressionWeights
                        : undefined,
                    })
                  }
                />
              ) : null}
              <ModelMorphWeightsFields
                options={morphOptions}
                value={model.morphWeights ?? {}}
                disabled={!writable}
                onScrub={
                  transientScrub
                    ? (morphWeights) => {
                        commitSeqRef.current += 1;
                        transientScrub.previewOps([
                          { op: 'add', path: '/model/morphWeights', value: morphWeights },
                        ]);
                      }
                    : undefined
                }
                onScrubCancel={
                  transientScrub
                    ? () => {
                        commitSeqRef.current += 1;
                        transientScrub.cancel();
                      }
                    : undefined
                }
                onChange={(morphWeights) =>
                  edit({
                    morphWeights: Object.keys(morphWeights).length ? morphWeights : undefined,
                  })
                }
              />
            </InspectorSection>
          )}

          {hasClips && (
            <InspectorSection
              title={t('stageModel.clipsAndAudition')}
              icon={<Film className="size-3 text-emerald-500" aria-hidden="true" />}
              badge={<CountBadge count={clipCount} />}
              defaultOpen
            >
              {onAuditionLayers &&
                metadata &&
                resolved &&
                !model.clips?.some((clip) => clip.clipAsset) && (
                  <div className="space-y-2">
                    {auditionLayers === undefined ? (
                      <Button
                        type="button"
                        size="xs"
                        variant="outline"
                        className="w-full"
                        disabled={busy || !result?.ok}
                        onClick={() => {
                          const layers = (model.clips ?? []).map((clip) => ({
                            ...clip,
                            layer: clip.layer ?? 0,
                          }));
                          onAuditionLayers(
                            layers,
                            asset,
                            metadata.sourceRevision,
                            auditionDuration(layers),
                          );
                        }}
                      >
                        <Layers className="size-3" aria-hidden="true" />
                        {t('stageModel.auditionLayers')}
                      </Button>
                    ) : (
                      <div
                        role="group"
                        aria-label={t('stageModel.auditionControls')}
                        className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
                      >
                        <div className="text-[11px] font-medium text-foreground">
                          {t('stageModel.auditionControls')}
                        </div>
                        <p className="text-[11px] text-muted-foreground">
                          {t('stageModel.layerAuditionHelp')}
                        </p>
                        {auditionLayers.map((clip, index) => (
                          <ModelPlaybackFields
                            key={index}
                            value={clip}
                            clips={resolved.clips}
                            nodes={resolved.writable}
                            disabled={busy || !result?.ok}
                            audition
                            auditionClock
                            onChange={(patch) =>
                              submitAuditionLayers(
                                auditionLayers.map((item, i) =>
                                  i === index
                                    ? { ...item, ...patch, layer: patch.layer ?? item.layer }
                                    : item,
                                ),
                              )
                            }
                            onRemove={() =>
                              submitAuditionLayers(auditionLayers.filter((_, i) => i !== index))
                            }
                          />
                        ))}
                        <ModelActionSelect
                          label={t('stageModel.addAuditionClip')}
                          options={resolved.clips}
                          disabled={busy || !result?.ok}
                          onChange={(key) => {
                            const layer = Array.from({ length: 8 }, (_, i) => i).find(
                              (i) => !auditionLayers.some((item) => item.layer === i),
                            );
                            if (key && layer !== undefined)
                              submitAuditionLayers([
                                ...auditionLayers,
                                { clip: key, layer, loopMode: 'loop' },
                              ]);
                          }}
                        />
                      </div>
                    )}
                  </div>
                )}
              {onAudition && (
                <ModelActionSelect
                  icon={Play}
                  label={t('stageModel.audition')}
                  options={resolved?.clips ?? []}
                  disabled={busy || !result?.ok}
                  onChange={(key) => {
                    const clip = resolved?.clips.find((item) => item.key === key);
                    if (clip)
                      onAudition(
                        key,
                        asset,
                        metadata.sourceRevision,
                        Math.min(
                          86_400_000,
                          Math.round(metadata.clips[clip.index]!.durationSeconds * 1000),
                        ),
                      );
                  }}
                />
              )}
              {(model.clips ?? []).map((clip, index) => (
                <ModelPlaybackFields
                  key={index}
                  value={clip}
                  clips={resolved?.clips ?? []}
                  externalClips={metadata.meta ? vrmaClips : []}
                  nodes={resolved?.writable ?? []}
                  disabled={!writable}
                  onChange={({ fadeMs: _fade, ...patch }) => setClip(index, { ...clip, ...patch })}
                  onRemove={() => setClip(index)}
                />
              ))}
              <ModelActionSelect
                label={t('stageModel.addClip')}
                disabled={!writable}
                options={resolved?.clips ?? []}
                onChange={(key) => {
                  if (!key) return;
                  const layer = model.clips?.length
                    ? Array.from({ length: 7 }, (_, i) => i + 1).find(
                        (i) => !model.clips?.some((clip) => clip.layer === i),
                      )
                    : 0;
                  if (layer !== undefined)
                    setClip(model.clips?.length ?? 0, { clip: key, ...(layer ? { layer } : {}) });
                }}
              />
              {!!metadata.meta && vrmaClips.length > 0 && (
                <ModelActionSelect
                  label={t('humanoidModel.addVrma')}
                  disabled={!writable}
                  options={vrmaClips.map((item, index) => ({
                    key: vrmaClipOptionKey(item),
                    index,
                    label: item.label,
                  }))}
                  onChange={(key) => {
                    const item = vrmaClips.find((option) => vrmaClipOptionKey(option) === key);
                    const layer = Array.from({ length: 8 }, (_, index) => index).find(
                      (index) => !model.clips?.some((clip) => (clip.layer ?? 0) === index),
                    );
                    if (item && layer !== undefined)
                      setClip(model.clips?.length ?? 0, {
                        clip: item.clip,
                        clipAsset: ref(item.assetId),
                        ...(layer ? { layer } : {}),
                      });
                  }}
                />
              )}
              {(options.clips.length > 0 || !!model.excludedClips?.length) && (
                <div className="border-t border-border/50 pt-2">
                  <KeyList
                    label={t('stageModel.excludedClips')}
                    action={t('stageModel.excludeClip')}
                    values={model.excludedClips ?? []}
                    options={options.clips}
                    disabled={!writable}
                    onChange={(excludedClips) =>
                      edit({ excludedClips: excludedClips.length ? excludedClips : undefined })
                    }
                  />
                </div>
              )}
            </InspectorSection>
          )}

          <InspectorSection
            title={t('stageModel.humanoidSection')}
            icon={<PersonStanding className="size-3 text-sky-500" aria-hidden="true" />}
            badge={<CountBadge count={humanoidActiveCount} />}
            defaultOpen={false}
          >
            <HumanoidModelFields
              embedded
              value={model}
              nodes={resolved?.writable ?? []}
              humanoid={!!metadata.meta}
              disabled={!writable || !resolved}
              onChange={edit}
            />
          </InspectorSection>

          <InspectorSection
            title={t('stageModel.materialsAndNodeOverrides')}
            icon={<Palette className="size-3 text-indigo-500" aria-hidden="true" />}
            badge={<CountBadge count={overrideCount} />}
            open={overridesOpen}
            onOpenChange={setOverridesOpen}
          >
            <div className="space-y-2">
              <div className="text-[11px] font-medium text-muted-foreground">
                {t('stageModel.nodes')}
              </div>
              <Selector
                label={t('stageModel.node')}
                value={selectedNode}
                options={resolved?.nodes ?? options.nodes}
                disabled={pickedNode !== undefined}
                onChange={setSelectedNode}
              />
              {pickedNode !== undefined && !pickedSelector && (
                <p className="text-muted-foreground">
                  #{pickedNode} · {t('stageModel.readOnly')}
                </p>
              )}
              {selectedNode && (
                <div className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0">
                  {!nodeWritable && (
                    <p className="text-muted-foreground">{t('stageModel.readOnly')}</p>
                  )}
                  <div className="space-y-1">
                    <span className="block text-[11px] text-muted-foreground">
                      {t('stageModel.overrideMode')}
                    </span>
                    <Select
                      items={[
                        { value: 'replace', label: 'replace' },
                        { value: 'additive', label: 'additive' },
                      ]}
                      disabled={!nodeWritable}
                      value={mode}
                      onValueChange={(next) => {
                        if (!next) return;
                        const nextMode = next as 'replace' | 'additive';
                        setDraftMode({ key: selectedNode, mode: nextMode });
                        if (selectedOverride)
                          setOverride(selectedNode, { ...selectedOverride, mode: nextMode });
                      }}
                    >
                      <SelectTrigger
                        size="sm"
                        aria-label={t('stageModel.overrideMode')}
                        className="w-full"
                      >
                        <SelectValue />
                      </SelectTrigger>
                      <SelectContent>
                        <SelectItem value="replace">replace</SelectItem>
                        <SelectItem value="additive">additive</SelectItem>
                      </SelectContent>
                    </Select>
                  </div>
                  {(['position', 'rotationDeg', 'scale'] as const).map((key) => (
                    <div
                      key={key}
                      role="group"
                      aria-label={t('stageModel.' + key)}
                      className="space-y-1"
                    >
                      <div className="flex items-center justify-between gap-1">
                        <span className="text-[11px] text-muted-foreground">
                          {t('stageModel.' + key)}
                        </span>
                        {selectedOverride?.[key] && (
                          <Button
                            type="button"
                            size="xs"
                            variant="ghost"
                            disabled={!nodeWritable}
                            onClick={() => {
                              const { [key]: _, ...restChannels } = selectedOverride;
                              setOverride(selectedNode, restChannels);
                            }}
                          >
                            {t('stageModel.clearChannel')}
                          </Button>
                        )}
                      </div>
                      <div className="grid grid-cols-3 gap-1">
                        {[0, 1, 2].map((axis) => (
                          <div
                            key={axis + ':' + (selectedOverride?.[key]?.[axis] ?? '')}
                            className="flex h-6 min-w-0 items-center overflow-hidden rounded border border-input bg-background text-xs focus-within:border-ring focus-within:ring-1 focus-within:ring-ring/40"
                          >
                            <span
                              aria-hidden="true"
                              className={`flex h-full w-5 shrink-0 select-none items-center justify-center border-r font-mono text-[10px] font-semibold uppercase ${AXIS_BADGE_STYLES[axis]}`}
                            >
                              {'XYZ'[axis]}
                            </span>
                            <input
                              aria-label={t('stageModel.' + key) + ' ' + 'XYZ'[axis]}
                              type="number"
                              step="any"
                              className="h-full min-w-0 flex-1 bg-transparent px-1 font-mono text-[11px] text-foreground outline-none disabled:cursor-not-allowed disabled:opacity-50"
                              disabled={!nodeWritable}
                              placeholder="—"
                              defaultValue={selectedOverride?.[key]?.[axis] ?? ''}
                              onBlur={(e) => {
                                const next = e.currentTarget.valueAsNumber;
                                if (
                                  !Number.isFinite(next) ||
                                  (key === 'scale' && !next) ||
                                  selectedOverride?.[key]?.[axis] === next
                                )
                                  return;
                                const vector: [number, number, number] = selectedOverride?.[key]
                                  ? [...selectedOverride[key]!]
                                  : mode === 'replace' && rest?.[key]
                                    ? [...rest[key]!]
                                    : key === 'scale'
                                      ? [1, 1, 1]
                                      : [0, 0, 0];
                                vector[axis] = next;
                                setOverride(selectedNode, {
                                  ...selectedOverride,
                                  mode,
                                  [key]: vector,
                                });
                              }}
                            />
                          </div>
                        ))}
                      </div>
                    </div>
                  ))}
                  {selectedOverride && (
                    <Button
                      type="button"
                      size="xs"
                      variant="outline"
                      className="w-full"
                      disabled={!writable}
                      onClick={() => setOverride(selectedNode)}
                    >
                      {t('stageModel.clearOverride')}
                    </Button>
                  )}
                </div>
              )}
            </div>

            <div className="border-t border-border/50 pt-2">
              <ModelVisibilityFields
                options={resolved?.writable ?? []}
                value={model.nodeVisibility ?? {}}
                disabled={!writable}
                onChange={(nodeVisibility) =>
                  edit({
                    nodeVisibility: Object.keys(nodeVisibility).length ? nodeVisibility : undefined,
                  })
                }
              />
            </div>

            <div className="space-y-2 border-t border-border/50 pt-2">
              <div className="text-[11px] font-medium text-muted-foreground">
                {t('stageModel.textures')}
              </div>
              {(
                resolved?.textures ??
                options.textures.filter(
                  ({ key }) => model.textureOverrides?.[key] || model.materialOverrides?.[key],
                )
              )
                .filter(
                  ({ key, index }) =>
                    model.textureOverrides?.[key] ||
                    model.materialOverrides?.[key] ||
                    !options.textures.some(
                      (other) =>
                        other.index === index &&
                        (model.textureOverrides?.[other.key] ||
                          model.materialOverrides?.[other.key]),
                    ),
                )
                .filter(
                  ({ key, index }, i, all) =>
                    model.materialOverrides?.[key] ||
                    model.textureOverrides?.[key] ||
                    all.findIndex((item) => item.index === index) === i,
                )
                .map(({ key, label, index }) => {
                  const override = model.materialOverrides?.[key];
                  const bound = bindings.find(
                    (binding) =>
                      binding.kind === 'material' &&
                      binding.material &&
                      metadata?.bindings.some(
                        (item) =>
                          item.bindingKey === binding.bindingKey && item.resolvedIndex === index,
                      ),
                  );
                  const inheritedMaterial =
                    bound?.kind === 'material' ? bound.material?.$ref.id : undefined;
                  const materialId = override?.material?.$ref.id ?? inheritedMaterial;
                  const inheritedAlpha =
                    metadata?.materials[index]?.alphaMode.toLowerCase() ?? 'opaque';
                  const inheritedSidedness = metadata?.materials[index]?.doubleSided ?? false;
                  return (
                    <div
                      key={key}
                      role="group"
                      aria-label={label}
                      className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0"
                    >
                      <div className="text-xs font-medium text-foreground">{label}</div>
                      <Selector
                        label={t('lighting.material')}
                        value={override?.material?.$ref.id ?? ''}
                        disabled={!writable}
                        empty={`${t('lighting.inherit')}${inheritedMaterial ? ` (${project.materials[inheritedMaterial]?.label ?? inheritedMaterial})` : ''}`}
                        options={Object.values(project.materials)
                          .filter(
                            (record) =>
                              resolveMaterialData(project, record.id).data?.role === 'engine-3d',
                          )
                          .map((record, matIndex) => ({
                            key: record.id,
                            label: record.label,
                            index: matIndex,
                          }))}
                        onChange={(id) =>
                          setMaterialOverride(key, {
                            material: id ? { $ref: { collection: 'materials', id } } : undefined,
                            // Returning to a raw glTF slot removes only the fields that
                            // require a NovelTea Material, not its channel/pipeline overrides.
                            ...(!id && !inheritedMaterial
                              ? { parameters: undefined, textures: undefined }
                              : {}),
                          })
                        }
                      />
                      {materialId && (
                        <div className="min-w-0">
                          <MaterialApplicationEditor
                            project={project}
                            value={{
                              material: { $ref: { collection: 'materials', id: materialId } },
                              parameters: override?.parameters ?? {},
                              textures: override?.textures ?? {},
                            }}
                            expectedRole="engine-3d"
                            hideMaterialSelector
                            overrideLabel="Model slot override"
                            onChange={(application) => {
                              if (!writable || !application) return;
                              setMaterialOverride(key, {
                                parameters: Object.keys(application.parameters).length
                                  ? application.parameters
                                  : undefined,
                                textures: Object.keys(application.textures).length
                                  ? application.textures
                                  : undefined,
                              });
                            }}
                          />
                        </div>
                      )}
                      <div className="grid grid-cols-2 gap-1.5">
                        <div className="space-y-1">
                          <span className="block text-[11px] text-muted-foreground">
                            {t('lighting.alphaMode')}
                          </span>
                          <Select
                            items={(['opaque', 'mask', 'blend'] as const).map((value) => ({
                              value,
                              label: t(`lighting.${value}`),
                            }))}
                            value={override?.alphaMode ?? null}
                            placeholderItem={`${t('lighting.inherit')} (${inheritedAlpha})`}
                            disabled={!writable}
                            onValueChange={(next) =>
                              setMaterialOverride(key, {
                                alphaMode: (next || undefined) as SlotOverride['alphaMode'],
                              })
                            }
                          >
                            <SelectTrigger
                              size="sm"
                              aria-label={t('lighting.alphaMode')}
                              className="w-full"
                            >
                              <SelectValue />
                            </SelectTrigger>
                            <SelectContent>
                              {(['opaque', 'mask', 'blend'] as const).map((alphaMode) => (
                                <SelectItem key={alphaMode} value={alphaMode}>
                                  {t(`lighting.${alphaMode}`)}
                                </SelectItem>
                              ))}
                            </SelectContent>
                          </Select>
                        </div>
                        <label className="block space-y-1">
                          <span className="block text-[11px] text-muted-foreground">
                            {t('lighting.alphaCutoff')}
                          </span>
                          <Input
                            className="h-6 font-mono text-xs"
                            type="number"
                            min={0}
                            max={1}
                            step={0.01}
                            disabled={!writable}
                            key={override?.alphaCutoff ?? 'inherit'}
                            defaultValue={override?.alphaCutoff ?? ''}
                            placeholder={t('lighting.inherit')}
                            onBlur={(e) => {
                              const value = e.currentTarget.valueAsNumber;
                              if (!e.currentTarget.value && override?.alphaCutoff !== undefined)
                                setMaterialOverride(key, { alphaCutoff: undefined });
                              else if (
                                Number.isFinite(value) &&
                                value >= 0 &&
                                value <= 1 &&
                                value !== override?.alphaCutoff
                              )
                                setMaterialOverride(key, { alphaCutoff: value });
                              else
                                e.currentTarget.value =
                                  override?.alphaCutoff === undefined
                                    ? ''
                                    : String(override.alphaCutoff);
                            }}
                          />
                        </label>
                      </div>
                      <div className="space-y-1">
                        <span className="block text-[11px] text-muted-foreground">
                          {t('lighting.doubleSided')}
                        </span>
                        <Select
                          items={[
                            { value: 'true', label: t('lighting.yes') },
                            { value: 'false', label: t('lighting.no') },
                          ]}
                          value={
                            override?.doubleSided === undefined
                              ? null
                              : String(override.doubleSided)
                          }
                          placeholderItem={`${t('lighting.inherit')} (${t(inheritedSidedness ? 'lighting.yes' : 'lighting.no')})`}
                          disabled={!writable}
                          onValueChange={(next) =>
                            setMaterialOverride(key, {
                              doubleSided: next ? next === 'true' : undefined,
                            })
                          }
                        >
                          <SelectTrigger
                            size="sm"
                            aria-label={t('lighting.doubleSided')}
                            className="w-full"
                          >
                            <SelectValue />
                          </SelectTrigger>
                          <SelectContent>
                            <SelectItem value="true">{t('lighting.yes')}</SelectItem>
                            <SelectItem value="false">{t('lighting.no')}</SelectItem>
                          </SelectContent>
                        </Select>
                      </div>
                      {modelTextureChannelValues
                        .filter(
                          (channel) =>
                            channel === 'baseColor' ||
                            !!materialId ||
                            !metadata?.materials[index]?.unlit,
                        )
                        .map((channel) => (
                          <Selector
                            key={`${key}:${channel}`}
                            label={`${label} · ${channel}`}
                            value={
                              model.textureOverrides?.[key]?.[channel]?.$ref.id ??
                              model.materialOverrides?.[key]?.textureOverrides?.[channel]?.$ref
                                .id ??
                              ''
                            }
                            disabled={!writable}
                            options={Object.values(project.assets)
                              .filter((item) => item.data.kind === 'image')
                              .map((item, imgIndex) => ({
                                key: item.id,
                                index: imgIndex,
                                label: item.label,
                              }))}
                            empty={t('modelInspector.embedded')}
                            onChange={(id) => {
                              if (!model.textureOverrides?.[key]?.[channel]) {
                                const channels = {
                                  ...model.materialOverrides?.[key]?.textureOverrides,
                                };
                                if (id) channels[channel] = ref(id);
                                else delete channels[channel];
                                setMaterialOverride(key, {
                                  textureOverrides: Object.keys(channels).length
                                    ? channels
                                    : undefined,
                                });
                                return;
                              }
                              const values = { ...model.textureOverrides };
                              const channels = { ...values[key] };
                              if (id) channels[channel] = ref(id);
                              else delete channels[channel];
                              if (Object.keys(channels).length) values[key] = channels;
                              else delete values[key];
                              edit({
                                textureOverrides: Object.keys(values).length ? values : undefined,
                              });
                            }}
                          />
                        ))}
                    </div>
                  );
                })}
            </div>

            {(trackableRegions.length > 0 || hasTrackableLegacyRegion) && (
              <div className="space-y-1.5 border-t border-border/50 pt-2">
                <div className="text-[11px] font-medium text-muted-foreground">
                  {t('stageModel.tracking')}
                </div>
                {trackableRegions.map((region) => (
                  <Selector
                    key={region.id}
                    label={region.id}
                    value={region.modelNode ?? ''}
                    options={resolved?.nodes ?? []}
                    disabled={!writable}
                    onChange={(key) => {
                      const next = node.inputRegions?.map((item) =>
                        item.id === region.id ? { ...item, modelNode: key || undefined } : item,
                      );
                      void onRegion('inputRegions', next).catch((error: unknown) =>
                        onError(String(error)),
                      );
                    }}
                  />
                ))}
                {hasTrackableLegacyRegion && node.inputRegion && (
                  <Selector
                    label={t('stageModel.node')}
                    value={node.inputRegion.modelNode ?? ''}
                    options={resolved?.nodes ?? []}
                    disabled={!writable}
                    onChange={(key) => {
                      if (node.inputRegion)
                        void onRegion('inputRegion', {
                          ...node.inputRegion,
                          modelNode: key || undefined,
                        }).catch((error: unknown) => onError(String(error)));
                    }}
                  />
                )}
              </div>
            )}
          </InspectorSection>
        </>
      )}

      {model && (
        <InspectorSection
          title={t('stageModel.shadowsSection')}
          icon={<SunMedium className="size-3 text-amber-400" aria-hidden="true" />}
          defaultOpen={false}
        >
          <label className="flex items-center justify-between gap-2 text-xs">
            <span className="text-muted-foreground">{t('lighting.castShadows')}</span>
            <Switch
              size="sm"
              checked={model.castShadows ?? true}
              disabled={disabled}
              onCheckedChange={(castShadows) => updateShadows({ castShadows })}
            />
          </label>
          <label className="flex items-center justify-between gap-2 text-xs">
            <span className="text-muted-foreground">{t('lighting.receiveShadows')}</span>
            <Switch
              size="sm"
              checked={model.receiveShadows ?? true}
              disabled={disabled}
              onCheckedChange={(receiveShadows) => updateShadows({ receiveShadows })}
            />
          </label>
        </InspectorSection>
      )}
    </div>
  );
}
