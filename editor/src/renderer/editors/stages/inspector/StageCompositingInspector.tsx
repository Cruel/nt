import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import {
  resolveMaterialData,
  resolvedMaterialUsesCustomShader,
} from '../../../../shared/project-schema/authoring-materials';
import { ColorField } from '@/components/ui/color-field';
import { Switch } from '@/components/ui/switch';
import { ScrubNumberField } from './ScrubNumberField';
import { StageImageSelect } from './StageImageSelect';
import { Button } from '@/components/ui/button';
import {
  attachmentTargetMissing,
  blendModeAllowed,
  childClipAllowed,
  defaultStageBlendMode,
  emissionAllowed,
  emissionRules,
  visualMaskRules,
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
          <EmissionFields
            node={node}
            project={project}
            compositing={compositing}
            disabled={outputDisabled}
            onCommit={onCommit}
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

function EmissionFields({
  node,
  project,
  compositing,
  disabled,
  onCommit,
}: Omit<StageCompositingInspectorProps, 'space'>) {
  const { t } = useTranslation('workspace');
  const { emission, ...rest } = compositing;
  const material = (node.flatten ? node.flattenMaterialApplication : node.materialApplication)
    ?.material.$ref.id;
  const resolved = project && material ? resolveMaterialData(project, material).data : null;
  const allowed =
    emissionAllowed(node) &&
    (!resolved || (resolved.role === 'engine-2d' && !resolvedMaterialUsesCustomShader(resolved)));
  const { mask, ...withoutMask } = emission ?? {};
  const commit = (next: NonNullable<CompositingData['emission']>) =>
    onCommit({ ...rest, emission: next });
  const { tint: _tint, ...withoutTint } = emission ?? {};
  const { strength: _strength, ...withoutStrength } = emission ?? {};
  const label = t('stageInspector.compositing.emission.strength');
  return (
    <div className="space-y-1" data-workbench-anchor="compositing.emission">
      <label className="flex items-center justify-between text-[11px] text-muted-foreground">
        {t('stageInspector.compositing.emission.title')}
        <Switch
          checked={!!emission}
          disabled={disabled || (!allowed && !emission)}
          onCheckedChange={(enabled) => void onCommit(enabled ? { ...rest, emission: {} } : rest)}
        />
      </label>
      {!allowed && (
        <p className="text-[11px] text-muted-foreground">
          {t('stageInspector.compositing.emission.requiresEngine')}
        </p>
      )}
      {emission && (
        <>
          <p className="text-[11px] text-muted-foreground">
            {t('stageInspector.compositing.emission.hint')}
          </p>
          {(compositing.blendMode === 'screen' || compositing.blendMode === 'multiply') && (
            <p className="text-[11px] text-amber-500">
              {t('stageInspector.compositing.emission.limited')}
            </p>
          )}
          <div className="flex items-center justify-between text-[11px] text-muted-foreground">
            {t('stageInspector.compositing.emission.tint')}
            <ColorField
              compact
              clearable={false}
              ariaLabel={t('stageInspector.compositing.emission.tint')}
              value={emission.tint ?? emissionRules.defaultTint}
              disabled={disabled}
              onValueChange={(value) => {
                const tint = value?.slice(0, 7).toLowerCase();
                void commit(
                  !tint || tint === emissionRules.defaultTint
                    ? withoutTint
                    : { ...withoutTint, tint },
                );
              }}
            />
          </div>
          <ScrubNumberField
            label={label}
            ariaLabel={label}
            value={emission.strength ?? emissionRules.defaultStrength}
            min={0}
            max={emissionRules.maximumStrength}
            step={0.1}
            disabled={disabled}
            onCommit={(strength) =>
              commit(
                strength === emissionRules.defaultStrength
                  ? withoutStrength
                  : { ...withoutStrength, strength },
              )
            }
          />
          <StageImageSelect
            label={t('stageInspector.compositing.emission.image')}
            emptyLabel={t('stageInspector.compositing.mask.none')}
            project={project}
            value={mask?.image}
            disabled={disabled}
            onChange={(image) =>
              void commit(image ? { ...emission, mask: { ...mask, image } } : withoutMask)
            }
          />
          {mask && (
            <label className="flex items-center justify-between text-[11px] text-muted-foreground">
              {t('stageInspector.compositing.emission.channel')}
              <select
                className="h-6 rounded border border-input bg-background px-1.5 text-xs"
                disabled={disabled}
                value={mask.channel ?? emissionRules.defaultChannel}
                onChange={(event) => {
                  const channel = event.target.value as NonNullable<typeof mask.channel>;
                  void commit({
                    ...emission,
                    mask:
                      channel === emissionRules.defaultChannel
                        ? { image: mask.image }
                        : { ...mask, channel },
                  });
                }}
              >
                {visualMaskRules.channels.map((channel) => (
                  <option key={channel} value={channel}>
                    {t(`stageInspector.compositing.mask.options.${channel}`)}
                  </option>
                ))}
              </select>
            </label>
          )}
        </>
      )}
    </div>
  );
}
