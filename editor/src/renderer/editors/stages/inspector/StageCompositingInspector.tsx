import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { Button } from '@/components/ui/button';
import {
  attachmentTargetMissing,
  blendModeAllowed,
  childClipAllowed,
  defaultStageBlendMode,
  stageBlendModes,
  type StageBlendMode,
} from '../../../../shared/project-schema/stage-node-attachments';
import { StageColorMatrixField } from './StageColorMatrixField';
import { StageParameterField } from './StageParameterField';
import { StageRectFields } from './StageRectFields';
import { StageVisualMaskField } from './StageVisualMaskField';
import type { SiblingOutput } from '../stage-room-contexts';

type CompositingData = NonNullable<StageNodeData['compositing']>;

export interface StageCompositingInspectorProps {
  node: StageNodeData;
  space: string | undefined;
  project: AuthoringProject | null | undefined;
  compositing: CompositingData;
  surfaces?: readonly string[];
  siblings?: readonly SiblingOutput[];
  disabled: boolean;
  onCommit: (next: CompositingData) => Promise<boolean>;
}

export function StageCompositingInspector({
  node,
  space,
  project,
  compositing,
  surfaces = [],
  siblings = [],
  disabled,
  onCommit,
}: StageCompositingInspectorProps) {
  const { t } = useTranslation('workspace');
  const restricted = stageBlendModes.some((mode) => !blendModeAllowed(node, mode));
  // Without a drawable or flattened group only the child clip has an effect.
  const clipOnly = attachmentTargetMissing('compositing', { ...node, compositing: {} });
  const outputDisabled = disabled || clipOnly;
  const { clip } = compositing;
  return (
    <div className="space-y-1.5">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.blendMode')}
        </span>
        <select
          aria-label={t('stageInspector.compositing.blendMode')}
          value={compositing.blendMode ?? defaultStageBlendMode}
          disabled={outputDisabled}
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
      {clipOnly ? (
        <p className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.requiresTarget')}
        </p>
      ) : (
        <>
          <StageColorMatrixField
            value={compositing.colorMatrix}
            disabled={outputDisabled}
            onCommit={(colorMatrix) => {
              const { colorMatrix: _old, ...rest } = compositing;
              return onCommit(colorMatrix ? { ...rest, colorMatrix } : rest);
            }}
          />
          {node.flatten || compositing.blurRadius ? (
            <div className="space-y-1">
              <StageParameterField
                address={{ attachment: 'compositing', parameter: 'blurRadius' }}
                label={t('stageInspector.compositing.blurRadius')}
                value={compositing.blurRadius}
                disabled={outputDisabled}
                onCommit={(blurRadius) => {
                  const { blurRadius: _old, ...rest } = compositing;
                  // Without Flatten, a leftover radius can only be removed.
                  return onCommit(
                    node.flatten && typeof blurRadius === 'number' && blurRadius > 0
                      ? { ...rest, blurRadius }
                      : rest,
                  );
                }}
              />
              <p className="text-[11px] text-muted-foreground">
                {node.flatten
                  ? t('stageInspector.compositing.blurHint')
                  : t('stageInspector.compositing.blurRequiresFlatten')}
              </p>
            </div>
          ) : null}
          <StageVisualMaskField
            node={node}
            project={project}
            value={compositing.mask}
            surfaces={surfaces}
            siblings={siblings}
            disabled={outputDisabled}
            onCommit={(mask) => {
              const { mask: _old, ...rest } = compositing;
              return onCommit(mask ? { ...rest, mask } : rest);
            }}
          />
        </>
      )}
      {childClipAllowed(space) || clip ? (
        <div className="space-y-1">
          <div className="flex items-center justify-between">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.compositing.clip')}
            </span>
            {clip && clipOnly ? null : (
              <Button
                type="button"
                size="xs"
                variant={clip ? 'ghost' : 'outline'}
                disabled={disabled}
                onClick={() => {
                  const { clip: _old, ...rest } = compositing;
                  void onCommit(
                    clip
                      ? rest
                      : {
                          ...rest,
                          clip: node.flattenBounds ??
                            node.bounds ?? { x: 0, y: 0, width: 100, height: 100 },
                        },
                  );
                }}
              >
                {clip
                  ? t('stageInspector.layering2d.clear')
                  : t('stageInspector.compositing.addClip')}
              </Button>
            )}
          </div>
          {clip ? (
            <>
              <StageRectFields
                name={t('stageInspector.compositing.clip')}
                value={clip}
                disabled={disabled}
                onCommit={(next) => onCommit({ ...compositing, clip: next })}
              />
              <p className="text-[11px] text-muted-foreground">
                {t('stageInspector.compositing.clipHint')}
              </p>
            </>
          ) : null}
        </div>
      ) : null}
    </div>
  );
}
