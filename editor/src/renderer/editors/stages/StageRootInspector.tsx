import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { Button } from '@/components/ui/button';
import {
  defaultStageToneMapping,
  spatialToneMappingSchema,
  stageHasHdrOutput,
  type CompositionData,
  type StageData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import { SpringWindFields } from './HumanoidModelFields';
import { StageOwnershipPanel } from './StageOwnershipPanel';
import type { StageOutputInspectionControl } from './inspector/StageOutputInspection';
import { StageOutputsPanel } from './inspector/StageOutputsPanel';
import {
  commitStageAudioListener,
  commitStageSpringWind,
  commitStageToneMapping,
} from './spatial-record-editing';

// Composition content is private, so only the Stage's own Nodes can listen.
function stageNodePaths(nodes: readonly StageNodeData[], parent: string[] = []): string[][] {
  return nodes.flatMap((node) => {
    const path = [...parent, node.id];
    return [path, ...stageNodePaths(node.children ?? [], path)];
  });
}

export function StageRootInspector({
  project,
  stageId,
  label,
  data,
  space,
  edit,
  inlineStageId,
  isComposition,
  onError,
  inspection,
}: {
  project?: AuthoringProject | null;
  stageId: string;
  label: string;
  data: StageData | CompositionData;
  space: 'canvas-2d' | 'world-3d';
  edit: boolean;
  inlineStageId?: string;
  isComposition: boolean;
  onError: (message: string | null) => void;
  inspection?: StageOutputInspectionControl;
}) {
  const { t } = useTranslation('workspace');
  const isStage = !isComposition && data.kind === 'stage';
  const isWorldStage = isStage && space === 'world-3d';
  const canChooseToneMapping = isWorldStage || (isStage && stageHasHdrOutput(data.outputs));
  const toneMappingChoices = canChooseToneMapping
    ? spatialToneMappingSchema.options
    : (['none'] as const);
  const setToneMapping = (curve: StageData['toneMapping']) => {
    if (!isStage) return;
    void commitStageToneMapping(stageId, space, data.toneMapping, curve)
      .then((result) =>
        onError(
          result.ok ? null : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
        ),
      )
      .catch((reason: unknown) =>
        onError(reason instanceof Error ? reason.message : String(reason)),
      );
  };
  const setAudioListener = (path: string) => {
    if (!isStage) return;
    void commitStageAudioListener(
      stageId,
      data.audioListener,
      path ? { compositionInstances: [], terminal: path.split('/') } : undefined,
    )
      .then((result) =>
        onError(
          result.ok ? null : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
        ),
      )
      .catch((reason: unknown) =>
        onError(reason instanceof Error ? reason.message : String(reason)),
      );
  };
  const isStandaloneStage = !isComposition && !inlineStageId;

  return (
    <div className="space-y-1.5">
      <div className="flex items-center justify-between gap-2 border-b pb-2">
        <span className="truncate font-medium text-foreground">{label}</span>
        <span className="shrink-0 rounded bg-muted px-1.5 py-0.5 text-[11px] text-muted-foreground">
          {space === 'world-3d' ? t('stageShell.world3d') : t('stageShell.canvas2d')}
        </span>
      </div>

      {isStage && (
        <div className="flex items-center justify-between gap-2">
          <label className="flex flex-1 items-center justify-between gap-2">
            <span>{t('lighting.toneMapping')}</span>
            <select
              className="h-7 rounded border border-input bg-background px-1.5 text-xs"
              disabled={!edit || !canChooseToneMapping}
              value={data.toneMapping ?? defaultStageToneMapping(space)}
              onChange={(event) =>
                setToneMapping(event.currentTarget.value as StageData['toneMapping'])
              }
            >
              {toneMappingChoices.map((mode) => (
                <option key={mode} value={mode}>
                  {t(`lighting.${mode}`)}
                </option>
              ))}
            </select>
          </label>
          <Button
            type="button"
            variant="outline"
            disabled={!edit || data.toneMapping === undefined}
            onClick={() => setToneMapping(undefined)}
          >
            {t('lighting.resetToneMapping')}
          </Button>
        </div>
      )}

      {!isComposition && data.kind === 'stage' && (
        <StageOutputsPanel
          project={project}
          stageId={stageId}
          data={data}
          disabled={!edit}
          onError={onError}
          inspection={edit ? inspection : undefined}
        />
      )}

      {isStage && (
        <div className="space-y-1">
          <label className="flex items-center justify-between gap-2">
            <span>{t('stageShell.audioListener')}</span>
            <select
              className="h-7 min-w-0 rounded border border-input bg-background px-1.5 text-xs"
              disabled={!edit}
              value={data.audioListener?.terminal.join('/') ?? ''}
              onChange={(event) => setAudioListener(event.currentTarget.value)}
            >
              <option value="">{t('stageShell.audioListenerCamera')}</option>
              {stageNodePaths(data.nodes)
                .map((path) => path.join('/'))
                .map((path) => (
                  <option key={path} value={path}>
                    {path}
                  </option>
                ))}
            </select>
          </label>
          <p className="text-muted-foreground">
            {data.audioListener
              ? t('stageShell.audioListenerNodeHint')
              : t('stageShell.audioListenerCameraHint')}
          </p>
        </div>
      )}

      {isStandaloneStage && (
        <StageOwnershipPanel stageId={stageId} disabled={!edit} onError={onError} />
      )}

      {isWorldStage && (
        <fieldset disabled={!edit} className="mb-1">
          <SpringWindFields
            value={data.springWind}
            onChange={(wind) => {
              void commitStageSpringWind(stageId, data.springWind, wind)
                .then((result) =>
                  onError(
                    result.ok
                      ? null
                      : (result.diagnostics[0]?.message ?? t('stageAttachments.rejected')),
                  ),
                )
                .catch((reason: unknown) =>
                  onError(reason instanceof Error ? reason.message : String(reason)),
                );
            }}
          />
        </fieldset>
      )}

      {!isComposition && !isStandaloneStage && !isWorldStage && (
        <p className="text-muted-foreground">{t('stageShell.inlineRootHint')}</p>
      )}
    </div>
  );
}
