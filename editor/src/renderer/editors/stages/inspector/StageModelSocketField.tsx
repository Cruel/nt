import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { modelOccurrenceSelectors, modelSceneIndex } from '../model-occurrence-editing';
import { modelSocketIssue } from '../model-socket';
import { Selector } from '../StageModelInspector';
import { useModelAssetInspection } from '../../assets/useVrmaClips';

/** Chooses the Node of the parent's Model that this Node follows. */
export function StageModelSocketField({
  node,
  parent,
  project,
  disabled,
  onCommit,
}: {
  node: StageNodeData;
  parent: StageNodeData | undefined;
  project: AuthoringProject;
  disabled: boolean;
  onCommit: (socket: StageNodeData['modelSocket']) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const [inspectionError, setInspectionError] = useState<string | null>(null);
  const asset = parent?.model?.asset.$ref.id ?? '';
  const { result } = useModelAssetInspection(asset, setInspectionError);
  const metadata = result?.model;
  const bindings = project.assets[asset]?.data.modelBindings ?? [];
  const scene =
    metadata && parent?.model
      ? modelSceneIndex(metadata, parent.model.scene, parent.model.sceneOrdinal)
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
  const socket = node.modelSocket;
  const value = !socket
    ? ''
    : 'bone' in socket
      ? `bone:${socket.bone}`
      : `binding:${socket.binding}`;
  const issue =
    modelSocketIssue(node, parent, project) ??
    (value && metadata && !options.some(({ key }) => key === value) ? 'target' : null);
  return (
    <div className="space-y-1">
      <Selector
        label={t('stageInspector.modelSocket.label')}
        value={value}
        options={options}
        empty={t('stageInspector.modelSocket.none')}
        disabled={disabled}
        onChange={(key) => {
          const separator = key.indexOf(':');
          const target = key.slice(separator + 1);
          void onCommit(
            separator < 0
              ? undefined
              : key.startsWith('bone:')
                ? ({ bone: target } as StageNodeData['modelSocket'])
                : { binding: target },
          );
        }}
      />
      {issue ? (
        <p role="alert" className="text-[11px] text-destructive">
          {t(`stageInspector.modelSocket.issue.${issue}`, { target: value.split(':')[1] })}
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
