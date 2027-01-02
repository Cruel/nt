import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type {
  StageData,
  StageNodeData,
} from '../../../../shared/project-schema/authoring-spatial';
import { modelOccurrenceSelectors, modelSceneIndex } from '../model-occurrence-editing';
import { castEntriesAtPath, modelSocketIssue, resolveCastProfileModel } from '../model-socket';
import { Selector } from '../StageModelInspector';
import { useModelAssetInspection } from '../../assets/useVrmaClips';

/** Chooses the parent Model or exact Stage Cast entry and Node that this Node follows. */
export function StageModelSocketField({
  node,
  parent,
  project,
  stage,
  parentPath,
  disabled,
  onCommit,
}: {
  node: StageNodeData;
  parent: StageNodeData | undefined;
  project: AuthoringProject;
  stage?: StageData | null;
  parentPath?: readonly string[];
  disabled: boolean;
  onCommit: (socket: StageNodeData['modelSocket']) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const [inspectionError, setInspectionError] = useState<string | null>(null);
  const castEntries = castEntriesAtPath(stage, parentPath);
  const socket = node.modelSocket;
  const selectedCastId = socket?.cast;
  const selectedCast =
    selectedCastId !== undefined
      ? castEntries.find((entry) => entry.id === selectedCastId)
      : undefined;
  const castInfo = selectedCast ? resolveCastProfileModel(selectedCast, project) : null;
  const asset =
    selectedCastId !== undefined
      ? castInfo && !castInfo.suppressed2D
        ? castInfo.asset
        : ''
      : (parent?.model?.asset.$ref.id ?? '');
  const { result } = useModelAssetInspection(asset, setInspectionError);
  const metadata = result?.model;
  const bindings = asset ? (project.assets[asset]?.data.modelBindings ?? []) : [];
  const scene =
    metadata && selectedCastId === undefined && parent?.model
      ? modelSceneIndex(metadata, parent.model.scene, parent.model.sceneOrdinal)
      : metadata && castInfo && !castInfo.suppressed2D
        ? modelSceneIndex(metadata, castInfo.scene, undefined)
        : null;
  const bound = new Set(bindings.map(({ bindingKey }) => bindingKey));
  const selectable =
    metadata && scene !== null ? modelOccurrenceSelectors(metadata, bindings, scene).nodes : [];
  const options = [
    ...selectable
      .filter(({ key }) => bound.has(key))
      .map((option) => ({ ...option, key: `binding:${option.key}` })),
    ...Object.entries(metadata?.humanoid?.bones ?? {}).map(([bone, index]) => ({
      key: `bone:${bone}`,
      index,
      label: t('stageInspector.modelSocket.bone', { bone }),
    })),
  ];
  const value = !socket
    ? ''
    : 'bone' in socket
      ? `bone:${socket.bone}`
      : `binding:${socket.binding}`;
  const targetKey = value.slice(value.indexOf(':') + 1);
  const ownerOptions = [
    ...(parent?.model
      ? [{ key: '', index: 0, label: t('stageInspector.modelSocket.parentModel') }]
      : []),
    ...castEntries.map((entry, index) => {
      const info = resolveCastProfileModel(entry, project);
      const characterName =
        project.characters[entry.character.$ref.id]?.data.displayName ?? entry.character.$ref.id;
      return {
        key: entry.id,
        index,
        label: info?.suppressed2D
          ? t('stageInspector.modelSocket.castEntry2D', {
              id: entry.id,
              character: characterName,
              profile: info.profileId,
            })
          : t('stageInspector.modelSocket.castEntry', {
              id: entry.id,
              character: characterName,
              profile: info?.profileId ?? '',
            }),
      };
    }),
  ];
  const issue =
    modelSocketIssue(node, parent, project, stage, parentPath) ??
    (value &&
    metadata &&
    !castInfo?.suppressed2D &&
    !options.some(({ key }) => key === value)
      ? 'target'
      : null);
  return (
    <div className="space-y-1">
      {castEntries.length > 0 || selectedCastId !== undefined ? (
        <Selector
          label={t('stageInspector.modelSocket.owner')}
          value={selectedCastId ?? ''}
          options={ownerOptions}
          empty={t('stageInspector.modelSocket.none')}
          disabled={disabled}
          onChange={(nextCast) => {
            if (!socket) return;
            const base =
              'bone' in socket
                ? ({ bone: socket.bone } as { bone: typeof socket.bone })
                : { binding: socket.binding };
            void onCommit(
              (nextCast ? { ...base, cast: nextCast } : base) as StageNodeData['modelSocket'],
            );
          }}
        />
      ) : null}
      <Selector
        label={t('stageInspector.modelSocket.label')}
        value={value}
        options={options}
        empty={t('stageInspector.modelSocket.none')}
        disabled={disabled}
        onChange={(key) => {
          const separator = key.indexOf(':');
          const target = key.slice(separator + 1);
          const castField = selectedCastId !== undefined ? { cast: selectedCastId } : {};
          void onCommit(
            separator < 0
              ? undefined
              : key.startsWith('bone:')
                ? ({ bone: target, ...castField } as StageNodeData['modelSocket'])
                : ({ binding: target, ...castField } as StageNodeData['modelSocket']),
          );
        }}
      />
      {issue ? (
        <p role="alert" className="text-[11px] text-destructive">
          {t(`stageInspector.modelSocket.issue.${issue}`, {
            target: issue === 'cast' ? (selectedCastId ?? targetKey) : targetKey,
          })}
        </p>
      ) : castInfo?.suppressed2D ? (
        <p className="text-[11px] text-muted-foreground">
          {t('stageInspector.modelSocket.suppressed2D', {
            id: castInfo.entry.id,
            profile: castInfo.profileId,
          })}
        </p>
      ) : inspectionError ? (
        <p role="alert" className="text-[11px] text-destructive">
          {inspectionError}
        </p>
      ) : metadata && options.length === 0 ? (
        <p className="text-[11px] text-muted-foreground">
          {t('stageInspector.modelSocket.noBindings')}
        </p>
      ) : null}
    </div>
  );
}
