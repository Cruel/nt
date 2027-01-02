import { useTranslation } from 'react-i18next';
import { useVideoPreparation } from '@/video/useVideoPreparation';
import { useCallback, useMemo, useRef, useState } from 'react';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { TagInput } from '@/components/tags/TagInput';
import { Dialog, DialogDescription, DialogPopup, DialogTitle } from '@/components/ui/dialog';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Select, SelectItem } from '@/components/ui/select';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { ProjectFieldError, useProjectField } from '@/commands/use-project-field';
import type { CommandRequest } from '@/commands/command-types';
import { recordSaveUnitId, structuralSaveUnitId } from '@/project/save-unit-registry';
import {
  buildAssetAliasIndex,
  findAssetAliasUsages,
} from '../../../shared/project-schema/authoring-asset-references';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  collectProjectTags,
  recordEditorMetadata,
} from '../../../shared/project-schema/authoring-tags';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { findUsages } from '../../../shared/project-schema/authoring-references';
import { referenceIndexFromCurrentGraph } from '@/project/authoring-graph-consumers';
import { useCurrentAuthoringDependencyGraphSnapshot } from '@/project/authoring-dependency-graph-runtime';
import { useProjectStore } from '@/project/project-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import {
  buildDefaultRecordTab,
  buildImageGenerationTab,
  type WorkbenchEditorProps,
} from '@/workbench/editor-registry';
import { createAnimationFromVideoAsset } from '@/editors/stages/video-animation-promotion';
import {
  captureScrollViewState,
  isScrollViewState,
  restoreScrollViewState,
  useWorkbenchEditorTabState,
  type WorkbenchTabStatePayload,
  type ScrollViewState,
} from '@/workbench/workbench-tab-state';
import { AssetPreview } from './AssetPreview';
import {
  AudioAssetSpeechPanel,
  type AudioAssetSpeechPanelHandle,
} from '@/components/speech-waveform/AudioAssetSpeechPanel';
import { ModelAssetInspector } from './ModelAssetInspector';
import { VideoEncodingInspector } from './VideoEncodingInspector';
import { VideoMarkersInspector } from './VideoMarkersInspector';
import { AssetAttachments } from './AssetAttachments';
import type { AssetEmbeddedMetadataHandle } from './AssetEmbeddedMetadata';
import {
  DEFAULT_PROJECT_DISPLAY_SETTINGS,
  projectSettingsForEditing,
} from '../../../shared/project-schema/authoring-project-settings';
import type { VideoEncodingSettings } from '../../../shared/project-schema/authoring-video';

function lookupAsset(project: unknown, assetId: string | undefined) {
  if (!assetId || !isAuthoringProjectView(project)) return null;
  return project.assets[assetId] ?? null;
}

export function AssetEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const project = useProjectStore((state) => state.document);
  const projectFilePath = useProjectStore((state) => state.projectFilePath);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const graphSnapshot = useCurrentAuthoringDependencyGraphSnapshot();
  const executeCommand = projectEdits.execute;
  const openTab = useWorkbenchStore((state) => state.openTab);
  const assetId = tab.resource?.entityId;
  const record = lookupAsset(project, assetId);
  const data = parseAssetData(record?.data);
  const projectSettings = useMemo(
    () => (isAuthoringProjectView(project) ? projectSettingsForEditing(project) : null),
    [project],
  );
  const videoSettingsKey = useMemo(
    () =>
      data?.kind === 'video'
        ? JSON.stringify({
            asset: data.videoEncoding ?? null,
            project: projectSettings?.video ?? null,
            ref: projectSettings?.display.referenceResolution ?? null,
          })
        : undefined,
    [
      data?.kind,
      data?.videoEncoding,
      projectSettings?.video,
      projectSettings?.display.referenceResolution,
    ],
  );
  const preparation = useVideoPreparation(
    projectSessionId,
    assetId,
    data?.kind === 'video',
    true,
    data?.contentHash,
    videoSettingsKey,
  );
  const [aliasDraft, setAliasDraft] = useState('');
  const [renameFrom, setRenameFrom] = useState('');
  const [renameTo, setRenameTo] = useState('');
  const [message, setMessage] = useState<string | null>(null);
  const [deleteDialogOpen, setDeleteDialogOpen] = useState(false);
  const editorScrollRef = useRef<HTMLDivElement>(null);
  const metadataStateRef = useRef<AssetEmbeddedMetadataHandle>(null);
  const speechStateRef = useRef<AudioAssetSpeechPanelHandle | null>(null);
  const pendingSpeechStateRef = useRef<unknown>(undefined);
  const pendingScrollRef = useRef<ScrollViewState | null>(null);
  const setSpeechStateHandle = useCallback((handle: AudioAssetSpeechPanelHandle | null) => {
    speechStateRef.current = handle;
    if (handle && pendingSpeechStateRef.current !== undefined) {
      const pending = pendingSpeechStateRef.current;
      pendingSpeechStateRef.current = undefined;
      handle.restoreTabState(pending);
    }
  }, []);
  const finishScrollRestore = useCallback(() => {
    if (!pendingScrollRef.current) return;
    restoreScrollViewState(editorScrollRef.current, pendingScrollRef.current);
    pendingScrollRef.current = null;
  }, []);
  const cancelScrollRestore = () => {
    pendingScrollRef.current = null;
  };
  useWorkbenchEditorTabState(
    tab.id,
    useMemo(
      () => ({
        schema: 'noveltea.editor.asset-detail-tab-state',
        captureTabState: (): WorkbenchTabStatePayload => {
          const speech = speechStateRef.current?.captureTabState();
          return {
            schema: 'noveltea.editor.asset-detail-tab-state',
            payload: {
              aliasDraft,
              renameFrom,
              renameTo,
              scroll: pendingScrollRef.current ?? captureScrollViewState(editorScrollRef.current),
              metadata: metadataStateRef.current?.captureTabState(),
              ...(speech ? { speech } : {}),
            },
          };
        },
        restoreTabState: (state: WorkbenchTabStatePayload) => {
          if (state.schema !== 'noveltea.editor.asset-detail-tab-state') return;
          const payload = state.payload;
          if (!payload || typeof payload !== 'object' || Array.isArray(payload)) return;
          const values = payload as Record<string, unknown>;
          if (typeof values.aliasDraft === 'string') setAliasDraft(values.aliasDraft);
          if (typeof values.renameFrom === 'string') setRenameFrom(values.renameFrom);
          if (typeof values.renameTo === 'string') setRenameTo(values.renameTo);
          if (isScrollViewState(values.scroll)) {
            pendingScrollRef.current = values.scroll;
            restoreScrollViewState(editorScrollRef.current, values.scroll);
          }
          metadataStateRef.current?.restoreTabState(values.metadata);
          if (speechStateRef.current) {
            speechStateRef.current.restoreTabState(values.speech);
            pendingSpeechStateRef.current = undefined;
          } else if (values.speech !== undefined) {
            pendingSpeechStateRef.current = values.speech;
          }
        },
      }),
      [aliasDraft, renameFrom, renameTo],
    ),
  );

  const stableUsages = useMemo(() => {
    if (!assetId || !isAuthoringProjectView(project) || !graphSnapshot) return [];
    return findUsages(referenceIndexFromCurrentGraph(project, graphSnapshot), {
      collection: 'assets',
      id: assetId,
    }).filter((usage) => !(usage.sourceCollection === 'assets' && usage.sourceId === assetId));
  }, [assetId, graphSnapshot, project]);

  const aliasUsages = useMemo(() => {
    if (!data || !isAuthoringProjectView(project)) return [];
    const index = buildAssetAliasIndex(project);
    return data.aliases.flatMap((alias) => findAssetAliasUsages(index, alias));
  }, [data, project]);

  const recordTags = useMemo(
    () =>
      isAuthoringProjectView(project) && assetId
        ? recordEditorMetadata(project, 'assets', assetId).tags
        : [],
    [assetId, project],
  );
  const saveUnitId = recordSaveUnitId('assets', assetId ?? '');
  const samplingField = useProjectField({
    tabId: tab.id,
    saveUnitId,
    path: `/assets/${assetId ?? ''}/data/sampling`,
    value: data?.kind === 'image' ? (data.sampling ?? 'linear') : 'linear',
    label: `Set ${assetId ?? ''} image sampling`,
  });
  const tagsField = useProjectField({
    tabId: tab.id,
    saveUnitId,
    path: `/editor/recordMetadata/assets/${assetId ?? ''}/tags`,
    value: recordTags,
    label: `Update ${assetId ?? ''} tags`,
    buildCommand: (tags) => ({
      type: 'entity.updateMetadata',
      label: `Update ${assetId ?? ''} tags`,
      payload: { collection: 'assets', entityId: assetId, tags },
      originSaveUnitId: saveUnitId,
      persistencePolicy: 'manual-save',
    }),
  });
  const tagSuggestions = useMemo(() => {
    if (!isAuthoringProjectView(project)) return [];
    return collectProjectTags(project, tagsField.value);
  }, [project, tagsField.value]);

  if (!assetId || !record) {
    return <div className="p-4 text-sm text-muted-foreground">Asset record not found.</div>;
  }
  if (!data) {
    return (
      <div className="space-y-3 p-4 text-sm">
        <div className="font-medium">Invalid asset data</div>
        <p className="text-muted-foreground">
          Validation will report the malformed asset record. Use typed asset import or reimport to
          replace it.
        </p>
      </div>
    );
  }

  const assetData = data;

  async function run(
    command: Omit<CommandRequest, 'originSaveUnitId' | 'persistencePolicy'>,
    attribution: Pick<CommandRequest, 'originSaveUnitId' | 'persistencePolicy'> = {
      originSaveUnitId: recordSaveUnitId('assets', assetId!),
      persistencePolicy: 'manual-save',
    },
  ) {
    const result = await executeCommand({ ...command, ...attribution });
    const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    setMessage(failure?.message ?? command.label ?? command.type);
    return result.ok && !failure;
  }

  async function reimport() {
    if (!projectFilePath || !projectSessionId) {
      setMessage('Save the project before reimporting assets.');
      return;
    }
    const result = await window.noveltea.reimportAsset(projectSessionId, assetData.source.path);
    if (!result.success || !result.asset) {
      setMessage(result.error ?? result.diagnostics[0]?.message ?? 'Asset reimport failed.');
      return;
    }
    const sourceRevisions = Object.fromEntries(
      (
        await Promise.all(
          assetData.attachments
            .filter((attachment) => attachment.purpose === 'authoring-source')
            .map(async (attachment) => {
              const inspection = await window.noveltea.inspectProjectAttachmentFile(
                projectSessionId,
                attachment.path,
              );
              return [attachment.path, inspection.contentHash] as const;
            }),
        )
      ).filter((entry): entry is readonly [string, `sha256:${string}`] => !!entry[1]),
    );
    const native = useCommandStore.getState().nativeWorkingRevision !== null;
    const applied = await run(
      {
        type: 'asset.reimportFile',
        label: `Reimport ${assetId}`,
        payload: {
          assetId,
          asset: result.asset,
          sourceRevisions,
          ...(native ? { fileOrigin: 'copied-by-import' as const } : {}),
        },
      },
      native
        ? { originSaveUnitId: structuralSaveUnitId('assets'), persistencePolicy: 'auto-commit' }
        : undefined,
    );
    if (!applied && native)
      await window.noveltea.trashProjectAssetFiles(projectSessionId, [
        result.asset.projectRelativePath,
      ]);
  }

  async function confirmDelete() {
    if (
      await run(
        {
          type: 'asset.deleteAsset',
          label: `Delete ${assetId}`,
          payload: { assetId, force: false },
        },
        {
          originSaveUnitId: structuralSaveUnitId('assets'),
          persistencePolicy: 'auto-commit',
        },
      )
    )
      setDeleteDialogOpen(false);
  }

  const deleteUsageCount = stableUsages.length + aliasUsages.length;

  return (
    <div
      ref={editorScrollRef}
      data-testid="asset-editor-scroll"
      onWheelCapture={cancelScrollRestore}
      onTouchMoveCapture={cancelScrollRestore}
      onPointerDownCapture={cancelScrollRestore}
      onKeyDownCapture={cancelScrollRestore}
      className="flex h-full min-h-0 flex-col overflow-auto bg-background p-4"
    >
      <div className="flex items-start gap-3" data-workbench-anchor="asset.summary">
        <div className="min-w-0 flex-1">
          <div className="flex items-center gap-2">
            <h2 className="truncate text-lg font-semibold">{record.label}</h2>
            <Badge variant="outline">{assetId}</Badge>
            <Badge variant="secondary">{data.kind}</Badge>
          </div>
          <p className="mt-1 font-mono text-xs text-muted-foreground">{data.source.path}</p>
          {data.kind === 'video' && preparation.status ? (
            <div className="mt-1 space-y-1 text-xs" role="status">
              {preparation.status.thumbnail ? (
                <img
                  src={preparation.status.thumbnail}
                  alt=""
                  width={160}
                  height={90}
                  className={
                    preparation.status.pendingReplacement
                      ? 'rounded border border-amber-500/60 opacity-75'
                      : 'rounded border'
                  }
                />
              ) : null}
              <div className="flex flex-wrap items-center gap-2">
                <span>
                  {preparation.status.width
                    ? `${preparation.status.width} × ${preparation.status.height} · `
                    : ''}
                  {t(`videoPreparation.${preparation.status.state}`)}
                  {preparation.status.phase
                    ? ` · ${t(`backgroundTasks.phases.${preparation.status.phase}`)}`
                    : ''}
                  {typeof preparation.status.progress === 'number'
                    ? ` (${Math.round(preparation.status.progress * 100)}%)`
                    : ''}
                  {preparation.status.message ? ` — ${preparation.status.message}` : ''}
                </span>
                {preparation.status.pendingReplacement ? (
                  <Badge variant="outline">{t('videoPreparation.pendingReplacement')}</Badge>
                ) : null}
                {preparation.status.state === 'queued' ||
                preparation.status.state === 'preparing' ? (
                  <Button
                    size="sm"
                    variant="outline"
                    className="h-6 px-2 text-xs"
                    onClick={() => void preparation.cancel()}
                  >
                    {t('backgroundTasks.cancel')}
                  </Button>
                ) : null}
                {preparation.status.state === 'cancelled' ? (
                  <Button
                    size="sm"
                    variant="outline"
                    className="h-6 px-2 text-xs"
                    onClick={() => void preparation.resume()}
                  >
                    {t('backgroundTasks.resume')}
                  </Button>
                ) : null}
                {preparation.status.state === 'failed' ? (
                  <>
                    <Button
                      size="sm"
                      variant="outline"
                      className="h-6 px-2 text-xs"
                      onClick={() => void preparation.retry()}
                    >
                      {t('backgroundTasks.retry')}
                    </Button>
                    <Button
                      size="sm"
                      variant="outline"
                      className="h-6 px-2 text-xs"
                      onClick={() => void reimport()}
                    >
                      {t('backgroundTasks.replaceSource')}
                    </Button>
                  </>
                ) : null}
              </div>
            </div>
          ) : null}
        </div>
        <Button size="sm" variant="outline" onClick={() => openTab(buildImageGenerationTab())}>
          Generate Image
        </Button>
        {data.kind === 'image' ? (
          <Button
            size="sm"
            variant="outline"
            onClick={() =>
              openTab(
                buildImageGenerationTab({
                  sourceAssetId: assetId,
                  mode: 'edit',
                }),
              )
            }
          >
            Edit with ComfyUI
          </Button>
        ) : null}
        {data.kind === 'video' ? (
          <Button
            size="sm"
            variant="outline"
            onClick={() => {
              void createAnimationFromVideoAsset(assetId)
                .then(({ result, animationId, label }) => {
                  if (!result.ok) {
                    setMessage(
                      result.diagnostics[0]?.message ?? 'Create Animation from Video failed.',
                    );
                    return;
                  }
                  const nextTab = buildDefaultRecordTab({
                    id: `animations:${animationId}`,
                    label,
                    type: 'animation',
                    collection: 'animations',
                    entityId: animationId,
                  });
                  if (nextTab) openTab(nextTab);
                })
                .catch((error) =>
                  setMessage(error instanceof Error ? error.message : String(error)),
                );
            }}
          >
            {t('stageInspector.visual.createAnimationFromVideo')}
          </Button>
        ) : null}
        <Button size="sm" variant="outline" onClick={() => void reimport()}>
          {data.kind === 'video' ? t('backgroundTasks.replaceSource') : 'Reimport'}
        </Button>
        <Button size="sm" variant="destructive" onClick={() => setDeleteDialogOpen(true)}>
          Delete
        </Button>
      </div>

      <Dialog open={deleteDialogOpen} onOpenChange={setDeleteDialogOpen}>
        <DialogPopup>
          <DialogTitle>Delete asset?</DialogTitle>
          <DialogDescription>
            {deleteUsageCount > 0
              ? `This asset is referenced by ${deleteUsageCount} usage${deleteUsageCount === 1 ? '' : 's'}. Deleting it will leave missing references for validation to report.`
              : 'This asset has no known stable or alias usages.'}
          </DialogDescription>
          {deleteUsageCount > 0 ? (
            <div className="max-h-56 space-y-3 overflow-auto rounded border p-2 text-xs">
              {stableUsages.length > 0 ? (
                <div>
                  <div className="font-medium">Stable references</div>
                  <div className="mt-1 space-y-1 font-mono text-[10px] text-muted-foreground">
                    {stableUsages.map((usage, index) => (
                      <div key={`stable-${usage.path}-${index}`}>
                        {usage.kind}: {usage.sourceCollection}/{usage.sourceId} {usage.path}
                      </div>
                    ))}
                  </div>
                </div>
              ) : null}
              {aliasUsages.length > 0 ? (
                <div>
                  <div className="font-medium">Alias references</div>
                  <div className="mt-1 space-y-1 font-mono text-[10px] text-muted-foreground">
                    {aliasUsages.map((usage, index) => (
                      <div key={`alias-${usage.path}-${index}`}>
                        {usage.alias}: {usage.sourceCollection}/{usage.sourceId} {usage.path}
                      </div>
                    ))}
                  </div>
                </div>
              ) : null}
            </div>
          ) : null}
          <div className="flex justify-end gap-2">
            <Button size="sm" variant="ghost" onClick={() => setDeleteDialogOpen(false)}>
              Cancel
            </Button>
            <Button size="sm" variant="destructive" onClick={confirmDelete}>
              Delete Asset
            </Button>
          </div>
        </DialogPopup>
      </Dialog>

      {message ? (
        <div className="mt-3 rounded border p-2 text-xs text-muted-foreground">{message}</div>
      ) : null}

      <div className="mt-4 grid gap-4 @5xl:grid-cols-[1fr_320px]">
        <div className="space-y-4">
          {data.kind === 'model' && (
            <ModelAssetInspector
              key={assetId}
              assetId={assetId}
              data={data}
              ownerTabId={tab.id}
              graphRevision={graphSnapshot?.graphRevision ?? null}
            />
          )}
          {data.kind === 'video' ? (
            <>
              <VideoEncodingInspector
                assetId={assetId}
                projectSessionId={projectSessionId}
                assetEncoding={data.videoEncoding}
                projectVideoSettings={projectSettings?.video}
                platformProfiles={isAuthoringProjectView(project) ? project.export.profiles : []}
                referenceResolution={
                  projectSettings?.display.referenceResolution ??
                  DEFAULT_PROJECT_DISPLAY_SETTINGS.referenceResolution
                }
                sourceDimensions={
                  preparation.status?.width && preparation.status?.height
                    ? { width: preparation.status.width, height: preparation.status.height }
                    : null
                }
                durationMs={preparation.status?.endpointMs ?? null}
                onCommit={(next: VideoEncodingSettings | undefined) => {
                  const path = `/assets/${assetId.replaceAll('~', '~0').replaceAll('/', '~1')}/data/videoEncoding`;
                  return run({
                    type: 'project.applyPatch',
                    label: `Update ${assetId} video encoding settings`,
                    payload: next
                      ? [{ op: data.videoEncoding ? 'replace' : 'add', path, value: next }]
                      : data.videoEncoding
                        ? [{ op: 'remove', path }]
                        : [],
                  });
                }}
              />
              <VideoMarkersInspector
                assetId={assetId}
                project={isAuthoringProjectView(project) ? project : null}
                markers={data.videoMarkers}
                markerOverrides={data.videoMarkerOverrides}
                durationMs={preparation.status?.endpointMs ?? null}
                onCommitMarkers={(next) => {
                  const path = `/assets/${assetId.replaceAll('~', '~0').replaceAll('/', '~1')}/data/videoMarkers`;
                  return run({
                    type: 'project.applyPatch',
                    label: `Update ${assetId} video playback markers`,
                    payload: next
                      ? [{ op: data.videoMarkers ? 'replace' : 'add', path, value: next }]
                      : data.videoMarkers
                        ? [{ op: 'remove', path }]
                        : [],
                  });
                }}
                onCommitOverrides={(next) => {
                  const path = `/assets/${assetId.replaceAll('~', '~0').replaceAll('/', '~1')}/data/videoMarkerOverrides`;
                  return run({
                    type: 'project.applyPatch',
                    label: `Update ${assetId} video marker overrides`,
                    payload: next
                      ? [{ op: data.videoMarkerOverrides ? 'replace' : 'add', path, value: next }]
                      : data.videoMarkerOverrides
                        ? [{ op: 'remove', path }]
                        : [],
                  });
                }}
              />
            </>
          ) : null}
          {data.kind === 'image' ? (
            <section className="rounded border p-3" data-workbench-anchor="asset.sampling">
              <h3 className="text-sm font-medium">Image sampling</h3>
              <p className="mt-1 text-xs text-muted-foreground">
                Linear is the default for ordinary artwork and UI. Use nearest for pixel art that
                must retain hard texel edges.
              </p>
              <div className="mt-3 max-w-xs">
                <Label>Filter</Label>
                <Select
                  value={samplingField.value}
                  onValueChange={(value) => {
                    samplingField.change(value as 'linear' | 'nearest');
                    samplingField.endSession();
                  }}
                >
                  <SelectItem value="linear">Linear</SelectItem>
                  <SelectItem value="nearest">Nearest</SelectItem>
                </Select>
                <ProjectFieldError field={samplingField} />
              </div>
            </section>
          ) : null}

          <section className="rounded border p-3" data-workbench-anchor="asset.tags">
            <h3 className="text-sm font-medium">Tags</h3>
            <p className="mt-1 text-xs text-muted-foreground">
              Tags are for user-facing organization and do not affect the asset type.
            </p>
            <div className="mt-3">
              <Label htmlFor="asset-tags">Asset tags</Label>
              <TagInput
                id="asset-tags"
                className="mt-1"
                value={tagsField.value}
                onChange={tagsField.change}
                suggestions={tagSuggestions}
                placeholder="Add tag"
              />
              <ProjectFieldError field={tagsField} />
            </div>
          </section>

          {isAuthoringProjectView(project) ? (
            <AssetAttachments
              assetId={assetId}
              project={project}
              projectSessionId={projectSessionId}
            />
          ) : null}

          <section className="rounded border p-3" data-workbench-anchor="asset.aliases">
            <h3 className="text-sm font-medium">Aliases</h3>
            <div className="mt-2 flex flex-wrap gap-2">
              {data.aliases.length === 0 ? (
                <span className="text-xs text-muted-foreground">No aliases assigned.</span>
              ) : null}
              {data.aliases.map((alias) => (
                <Badge key={alias} variant="outline" className="gap-2">
                  {alias}
                  <button
                    type="button"
                    onClick={() =>
                      run({
                        type: 'asset.removeAlias',
                        label: `Remove alias ${alias}`,
                        payload: { assetId, alias },
                      })
                    }
                  >
                    ×
                  </button>
                </Badge>
              ))}
            </div>
            <div className="mt-3 flex gap-2">
              <Input
                value={aliasDraft}
                onChange={(event) => setAliasDraft(event.currentTarget.value)}
                placeholder="ui.click"
              />
              <Button
                size="sm"
                onClick={async () => {
                  if (
                    await run({
                      type: 'asset.assignAlias',
                      label: `Assign alias ${aliasDraft}`,
                      payload: { assetId, alias: aliasDraft.trim() },
                    })
                  )
                    setAliasDraft('');
                }}
              >
                Add
              </Button>
            </div>
            <div className="mt-3 grid gap-2 @3xl:grid-cols-[1fr_1fr_auto]">
              <Input
                value={renameFrom}
                onChange={(event) => setRenameFrom(event.currentTarget.value)}
                placeholder="old alias"
              />
              <Input
                value={renameTo}
                onChange={(event) => setRenameTo(event.currentTarget.value)}
                placeholder="new alias"
              />
              <Button
                size="sm"
                variant="outline"
                onClick={async () => {
                  if (
                    await run({
                      type: 'asset.renameAlias',
                      label: `Rename alias ${renameFrom}`,
                      payload: { fromAlias: renameFrom.trim(), toAlias: renameTo.trim() },
                    })
                  ) {
                    setRenameFrom('');
                    setRenameTo('');
                  }
                }}
              >
                Rename
              </Button>
            </div>
          </section>

          <section className="rounded border p-3" data-workbench-anchor="asset.metadata">
            <h3 className="text-sm font-medium">Metadata</h3>
            <div className="mt-2 grid gap-2 text-xs text-muted-foreground @3xl:grid-cols-2">
              <div>
                <Label>Original name</Label>
                <div className="font-mono">{data.originalName ?? '—'}</div>
              </div>
              <div>
                <Label>Extension</Label>
                <div className="font-mono">{data.extension ?? '—'}</div>
              </div>
              <div>
                <Label>MIME</Label>
                <div className="font-mono">{data.mimeType ?? '—'}</div>
              </div>
              <div>
                <Label>Imported</Label>
                <div className="font-mono">{data.importedAt ?? '—'}</div>
              </div>
            </div>
          </section>

          <section className="rounded border p-3" data-workbench-anchor="asset.aliasUsages">
            <h3 className="text-sm font-medium">Alias usages</h3>
            {aliasUsages.length === 0 ? (
              <p className="mt-2 text-xs text-muted-foreground">No explicit alias usages found.</p>
            ) : null}
            <div className="mt-2 space-y-1 font-mono text-xs text-muted-foreground">
              {aliasUsages.map((usage, index) => (
                <div key={`${usage.path}-${index}`}>
                  {usage.alias}: {usage.sourceCollection}/{usage.sourceId} {usage.path}
                </div>
              ))}
            </div>
          </section>
        </div>
        <AssetPreview
          assetId={assetId}
          label={record.label}
          data={data}
          metadataStateRef={metadataStateRef}
          onMetadataLayoutReady={finishScrollRestore}
          onAudioLoopCommit={
            data.kind === 'audio'
              ? (loop) => {
                  const path = `/assets/${assetId.replaceAll('~', '~0').replaceAll('/', '~1')}/data/audioLoop`;
                  return run({
                    type: 'project.applyPatch',
                    label: `Set ${assetId} audio loop`,
                    payload: loop
                      ? [{ op: data.audioLoop ? 'replace' : 'add', path, value: loop }]
                      : [{ op: 'remove', path }],
                  });
                }
              : undefined
          }
        />
        {data.kind === 'audio' && (
          <AudioAssetSpeechPanel
            key={`${projectSessionId}:${assetId}:${data.source.path}:${data.contentHash ?? ''}`}
            ref={setSpeechStateHandle}
            ownerTabId={tab.id}
            assetId={assetId}
            assetLabel={record.label}
            authoredDurationSeconds={data.preview?.durationSeconds}
          />
        )}
      </div>
    </div>
  );
}
