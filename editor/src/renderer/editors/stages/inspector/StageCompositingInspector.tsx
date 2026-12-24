import { useTranslation } from 'react-i18next';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  blendModeAllowed,
  defaultStageBlendMode,
  stageBlendModes,
  type StageBlendMode,
} from '../../../../shared/project-schema/stage-node-attachments';

type CompositingData = NonNullable<StageNodeData['compositing']>;

export interface StageCompositingInspectorProps {
  node: StageNodeData;
  compositing: CompositingData;
  disabled: boolean;
  onCommit: (next: CompositingData) => Promise<boolean>;
}

export function StageCompositingInspector({
  node,
  compositing,
  disabled,
  onCommit,
}: StageCompositingInspectorProps) {
  const { t } = useTranslation('workspace');
  const restricted = stageBlendModes.some((mode) => !blendModeAllowed(node, mode));
  return (
    <div className="space-y-1.5">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.blendMode')}
        </span>
        <select
          aria-label={t('stageInspector.compositing.blendMode')}
          value={compositing.blendMode ?? defaultStageBlendMode}
          disabled={disabled}
          onChange={(event) => {
            const blendMode = event.currentTarget.value as StageBlendMode;
            const { blendMode: _old, ...rest } = compositing;
            void onCommit(blendMode === defaultStageBlendMode ? rest : { ...rest, blendMode });
          }}
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {stageBlendModes.map((mode) => (
            <option key={mode} value={mode} disabled={!blendModeAllowed(node, mode)}>
              {t(`stageInspector.compositing.modes.${mode}`)}
            </option>
          ))}
        </select>
      </label>
      {restricted ? (
        <p className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.requiresTransparentMesh')}
        </p>
      ) : null}
    </div>
  );
}
