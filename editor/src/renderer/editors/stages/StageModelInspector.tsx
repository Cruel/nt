import { useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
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
import { HumanoidModelFields } from './HumanoidModelFields';
import {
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

const field = 'block w-full rounded border bg-background px-1 disabled:opacity-50';
const button = 'rounded px-2 py-1 hover:bg-accent disabled:opacity-50';
const ref = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
type Override = NonNullable<ModelAttachment['nodeOverrides']>[string];
type Clip = NonNullable<ModelAttachment['clips']>[number];
type SlotOverride = NonNullable<ModelAttachment['materialOverrides']>[string];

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
  return (
    <label className="block space-y-1">
      {label}
      <select
        className={field}
        value={value}
        disabled={disabled}
        onChange={(e) => onChange(e.currentTarget.value)}
      >
        <option value="">{empty}</option>
        {value && !options.some((option) => option.key === value) && (
          <option value={value}>{value}</option>
        )}
        {options.map((option) => (
          <option key={option.key} value={option.key}>
            {option.label}
          </option>
        ))}
      </select>
    </label>
  );
}

function KeyList({
  label,
  values,
  options,
  disabled,
  onChange,
}: {
  label: string;
  values: string[];
  options: ModelSelector[];
  disabled: boolean;
  onChange: (keys: string[]) => void;
}) {
  const selected = new Set(
    options.filter((option) => values.includes(option.key)).map((option) => option.index),
  );
  return (
    <fieldset className="space-y-1">
      <legend>{label}</legend>
      {values.map((key) => (
        <div className="flex items-center justify-between" key={key}>
          <span className="break-all">{key}</span>
          <button
            type="button"
            className={button}
            disabled={disabled}
            aria-label={label + ': ' + key + ' ×'}
            onClick={() => onChange(values.filter((value) => value !== key))}
          >
            ×
          </button>
        </div>
      ))}
      <Selector
        label={label + ' +'}
        value=""
        options={options.filter((option) => !selected.has(option.index))}
        disabled={disabled}
        onChange={(key) => {
          if (key) onChange([...values, key]);
        }}
      />
    </fieldset>
  );
}

export function StageModelInspector({
  node,
  pickedNode,
  project,
  disabled,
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
  const session = useProjectStore((state) => state.projectSessionId);
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const [pendingAsset, setPendingAsset] = useState('');
  const [pendingScene, setPendingScene] = useState<Pick<ModelAttachment, 'scene' | 'sceneOrdinal'>>(
    {},
  );
  const [inspectedNode, setSelectedNode] = useState('');
  const [draftMode, setDraftMode] = useState<{ key: string; mode: 'replace' | 'additive' } | null>(
    null,
  );
  const [busy, setBusy] = useState(false);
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
  return (
    <section className="mt-4 space-y-2" aria-label={t('stageModel.title')}>
      <h3 className="font-medium">{t('stageModel.title')}</h3>
      {!model && conflict && <p className="text-muted-foreground">{t('stageModel.conflict')}</p>}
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
        <div className="flex items-center justify-between">
          <span>{record?.label ?? asset}</span>
          <button
            type="button"
            className={button}
            disabled={disabled || busy}
            onClick={() => void commit(undefined)}
          >
            {t('stageModel.remove')}
          </button>
        </div>
      )}
      {!!asset && !result && <p>{t('modelInspector.loading')}</p>}
      {result && !result.ok && (
        <p role="alert">{result.diagnostics[0]?.message ?? t('stageModel.unavailable')}</p>
      )}
      {metadata && (
        <>
          <Selector
            label={t('modelInspector.scene')}
            value={
              selection.sceneOrdinal || selection.scene ? (scene === null ? '' : String(scene)) : ''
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
              <p role="alert">{t('modelInspector.revisionChanged')}</p>
            )}
          {!model && (
            <button
              type="button"
              className={button}
              disabled={!writable || scene === null}
              onClick={() => void commit({ asset: ref(asset), ...pendingScene })}
            >
              {t('stageModel.attach')}
            </button>
          )}
          {model && options && (
            <>
              <KeyList
                label={t('stageModel.roots')}
                values={model.roots ?? []}
                options={options.nodes}
                disabled={!writable}
                onChange={(roots) => edit({ roots: roots.length ? roots : undefined })}
              />
              <label className="block">
                {t('stageModel.rootMode')}
                <select
                  className={field}
                  disabled={!writable}
                  value={model.rootTransformMode ?? 'model-owned'}
                  onChange={(e) =>
                    edit({
                      rootTransformMode: e.currentTarget
                        .value as ModelAttachment['rootTransformMode'],
                    })
                  }
                >
                  <option value="model-owned">model-owned</option>
                  <option value="stage-owned">stage-owned</option>
                </select>
              </label>
              <KeyList
                label={t('modelInspector.excludeClips')}
                values={model.excludedClips ?? []}
                options={options.clips}
                disabled={!writable}
                onChange={(excludedClips) =>
                  edit({ excludedClips: excludedClips.length ? excludedClips : undefined })
                }
              />
              <details>
                <summary>{t('stageModel.textures')}</summary>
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
                      <fieldset key={key} className="space-y-1">
                        <legend>{label}</legend>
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
                            .map((record, index) => ({
                              key: record.id,
                              label: record.label,
                              index,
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
                          <fieldset disabled={!writable} className="min-w-0">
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
                          </fieldset>
                        )}
                        <label className="block">
                          {t('lighting.alphaMode')}
                          <select
                            className={field}
                            value={override?.alphaMode ?? ''}
                            disabled={!writable}
                            onChange={(e) =>
                              setMaterialOverride(key, {
                                alphaMode: (e.currentTarget.value ||
                                  undefined) as SlotOverride['alphaMode'],
                              })
                            }
                          >
                            <option value="">
                              {t('lighting.inherit')} ({inheritedAlpha})
                            </option>
                            {(['opaque', 'mask', 'blend'] as const).map((mode) => (
                              <option key={mode} value={mode}>
                                {t(`lighting.${mode}`)}
                              </option>
                            ))}
                          </select>
                        </label>
                        <label className="block">
                          {t('lighting.alphaCutoff')}
                          <input
                            className={field}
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
                        <label className="block">
                          {t('lighting.doubleSided')}
                          <select
                            className={field}
                            value={
                              override?.doubleSided === undefined
                                ? ''
                                : String(override.doubleSided)
                            }
                            disabled={!writable}
                            onChange={(e) =>
                              setMaterialOverride(key, {
                                doubleSided: e.currentTarget.value
                                  ? e.currentTarget.value === 'true'
                                  : undefined,
                              })
                            }
                          >
                            <option value="">
                              {t('lighting.inherit')} (
                              {t(inheritedSidedness ? 'lighting.yes' : 'lighting.no')})
                            </option>
                            <option value="true">{t('lighting.yes')}</option>
                            <option value="false">{t('lighting.no')}</option>
                          </select>
                        </label>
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
                                .map((item, index) => ({ key: item.id, index, label: item.label }))}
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
                      </fieldset>
                    );
                  })}
              </details>
              <details open>
                <summary>{t('stageModel.nodes')}</summary>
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
                  <>
                    {!nodeWritable && (
                      <p className="text-muted-foreground">{t('stageModel.readOnly')}</p>
                    )}
                    <label className="block">
                      {t('stageModel.overrideMode')}
                      <select
                        className={field}
                        disabled={!nodeWritable}
                        value={mode}
                        onChange={(e) => {
                          const next = e.currentTarget.value as 'replace' | 'additive';
                          setDraftMode({ key: selectedNode, mode: next });
                          if (selectedOverride)
                            setOverride(selectedNode, { ...selectedOverride, mode: next });
                        }}
                      >
                        <option value="replace">replace</option>
                        <option value="additive">additive</option>
                      </select>
                    </label>
                    {(['position', 'rotationDeg', 'scale'] as const).map((key) => (
                      <fieldset key={key}>
                        <legend>{t('stageModel.' + key)}</legend>
                        <div className="flex gap-1">
                          {[0, 1, 2].map((axis) => (
                            <input
                              key={axis + ':' + (selectedOverride?.[key]?.[axis] ?? '')}
                              aria-label={t('stageModel.' + key) + ' ' + 'XYZ'[axis]}
                              type="number"
                              step="any"
                              className="w-0 flex-1 rounded border bg-background"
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
                          ))}
                        </div>
                        {selectedOverride?.[key] && (
                          <button
                            type="button"
                            className={button}
                            disabled={!nodeWritable}
                            onClick={() => {
                              const { [key]: _, ...rest } = selectedOverride;
                              setOverride(selectedNode, rest);
                            }}
                          >
                            {t('stageModel.clearChannel')}
                          </button>
                        )}
                      </fieldset>
                    ))}
                    {selectedOverride && (
                      <button
                        type="button"
                        className={button}
                        disabled={!writable}
                        onClick={() => setOverride(selectedNode)}
                      >
                        {t('stageModel.clearOverride')}
                      </button>
                    )}
                  </>
                )}
              </details>
              <details>
                <summary>
                  {t('stageModel.morphWeights')} / {t('stageModel.nodeVisibility')}
                </summary>
                <ModelMorphWeightsFields
                  options={resolved?.morphs ?? options.morphs}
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
                <ModelVisibilityFields
                  options={resolved?.writable ?? []}
                  value={model.nodeVisibility ?? {}}
                  disabled={!writable}
                  onChange={(nodeVisibility) =>
                    edit({
                      nodeVisibility: Object.keys(nodeVisibility).length
                        ? nodeVisibility
                        : undefined,
                    })
                  }
                />
              </details>
              {metadata.expressions?.length ? (
                <ModelMorphWeightsFields
                  expression
                  min={0}
                  max={1}
                  options={metadata.expressions.map(({ name }) => ({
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
              <HumanoidModelFields
                value={model}
                nodes={resolved?.writable ?? []}
                humanoid={!!metadata.meta}
                disabled={!writable || !resolved}
                onChange={edit}
              />
              <details>
                <summary>{t('stageModel.initialClips')}</summary>
                {onAuditionLayers &&
                  metadata &&
                  resolved &&
                  !model.clips?.some((clip) => clip.clipAsset) && (
                    <div className="space-y-2">
                      {auditionLayers === undefined ? (
                        <button
                          type="button"
                          className={button}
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
                          {t('stageModel.auditionLayers')}
                        </button>
                      ) : (
                        <fieldset className="space-y-2 rounded border p-2">
                          <legend>{t('stageModel.auditionControls')}</legend>
                          <p className="text-xs text-muted-foreground">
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
                          <Selector
                            label={t('stageModel.addAuditionClip')}
                            value=""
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
                        </fieldset>
                      )}
                    </div>
                  )}
                {onAudition && metadata && (
                  <Selector
                    label={t('stageModel.audition')}
                    value=""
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
                    onChange={({ fadeMs: _fade, ...patch }) =>
                      setClip(index, { ...clip, ...patch })
                    }
                    onRemove={() => setClip(index)}
                  />
                ))}
                <Selector
                  label={t('stageModel.addClip')}
                  value=""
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
                  <Selector
                    label={t('humanoidModel.addVrma')}
                    value=""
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
              </details>
              <details>
                <summary>{t('stageModel.tracking')}</summary>
                {(node.inputRegions ?? [])
                  .filter((region) => region.shape === 'box' || region.shape === 'rect')
                  .map((region) => (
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
                {node.inputRegion &&
                  (node.inputRegion.shape === 'box' || node.inputRegion.shape === 'rect') && (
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
              </details>
            </>
          )}
        </>
      )}
    </section>
  );
}
