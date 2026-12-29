import { useTranslation } from 'react-i18next';
import { Grid3x3, Layers, Move3d } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { Switch } from '@/components/ui/switch';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import type { ViewportBounds, ViewportTransform } from '../../../../shared/preview-protocol';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { resolveMaterialData } from '../../../../shared/project-schema/authoring-materials';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { gridMeshEligible } from '../../../../shared/project-schema/stage-node-attachments';
import type { StageSpace } from '../stage-node-presets';
import { InspectorSection } from './InspectorSection';
import { canvasSubtreeBounds } from '../canvas-subtree-bounds';
import { ScrubNumberField } from './ScrubNumberField';
import { StageRectFields } from './StageRectFields';
import { StageParameterControl } from './StageParameterControl';
import { StageGridMeshField } from './StageGridMeshField';
import { VecField, type Vec3Tuple } from './VecField';

type TransformData = NonNullable<StageNodeData['transform']>;
type TransformVecField = 'position' | 'rotationDeg' | 'scale' | 'pivot';
type LayeringPatch = Partial<
  Pick<
    StageNodeData,
    | 'bounds'
    | 'plane'
    | 'painterOrder'
    | 'zpos'
    | 'zzoom'
    | 'flatten'
    | 'flattenBounds'
    | 'gridMesh'
    | 'flattenMaterialApplication'
  >
>;

export interface StageTransformInspectorProps {
  node: StageNodeData;
  space: StageSpace;
  project: AuthoringProject | null | undefined;
  disabled: boolean;
  readout?: ViewportTransform | null;
  boundsReadout?: ViewportBounds;
  transientScrub?: StageTransientScrubController;
  onCommitTransform: (next: StageNodeData['transform']) => Promise<boolean>;
  onCommitLayering: (patch: LayeringPatch) => Promise<boolean>;
}

const DEFAULT_POS: Vec3Tuple = [0, 0, 0];
const DEFAULT_ROT: Vec3Tuple = [0, 0, 0];
const DEFAULT_SCALE: Vec3Tuple = [1, 1, 1];
const DEFAULT_PIVOT: Vec3Tuple = [0, 0, 0];

function buildTransformScrubOp(
  currentTransform: StageNodeData['transform'],
  field: TransformVecField,
  value: Vec3Tuple,
) {
  if (!currentTransform) {
    return [{ op: 'add' as const, path: '/transform', value: { [field]: value } }];
  }
  return [
    {
      op: currentTransform[field] === undefined ? ('add' as const) : ('replace' as const),
      path: `/transform/${field}`,
      value,
    },
  ];
}

export function StageTransformInspector({
  node,
  space,
  project,
  disabled,
  readout,
  boundsReadout,
  transientScrub,
  onCommitTransform,
  onCommitLayering,
}: StageTransformInspectorProps) {
  const { t } = useTranslation('workspace');
  const is2d = space === 'canvas-2d';
  const dimensions = is2d ? 2 : 3;

  const position: Vec3Tuple = readout?.position ?? node.transform?.position ?? DEFAULT_POS;
  const rotationDeg: Vec3Tuple = readout?.rotationDeg ?? node.transform?.rotationDeg ?? DEFAULT_ROT;
  const scale: Vec3Tuple = readout?.scale ?? node.transform?.scale ?? DEFAULT_SCALE;
  const pivot: Vec3Tuple = readout?.pivot ?? node.transform?.pivot ?? DEFAULT_PIVOT;
  const billboard = node.transform?.billboard ?? 'none';
  const billboardAllowed = !is2d && !node.camera && !node.dropSurface;

  const activeBounds = boundsReadout ?? node.bounds;

  const scrubTransformField = (field: TransformVecField, value: Vec3Tuple) => {
    if (disabled) return;
    transientScrub?.previewOps(buildTransformScrubOp(node.transform, field, value));
  };

  const cancelScrub = transientScrub ? () => transientScrub.cancel() : undefined;

  const scrubNodeField = (
    field: 'bounds' | 'flattenBounds' | 'painterOrder' | 'zpos' | 'gridMesh',
    value: unknown,
  ) => {
    if (disabled) return;
    const current = node[field];
    if (value === undefined) {
      if (current === undefined) {
        transientScrub?.cancel();
        return;
      }
      transientScrub?.previewOps([{ op: 'remove', path: `/${field}` }]);
      return;
    }
    transientScrub?.previewOps([
      {
        op: current === undefined ? 'add' : 'replace',
        path: `/${field}`,
        value,
      },
    ]);
  };

  const commitLayering = async (patch: LayeringPatch): Promise<boolean> => {
    if (disabled) return false;
    transientScrub?.markCommitted(true);
    const ok = await onCommitLayering(patch);
    if (!ok) {
      transientScrub?.cancel();
    }
    return ok;
  };

  const commitTransformField = async <K extends keyof TransformData>(
    field: K,
    value: TransformData[K],
  ): Promise<boolean> => {
    if (disabled) return false;
    transientScrub?.markCommitted(true);
    const next: TransformData = { ...node.transform };
    if (value === undefined) {
      delete next[field];
    } else {
      next[field] = value;
    }
    const cleaned = Object.keys(next).length > 0 ? next : undefined;
    const ok = await onCommitTransform(cleaned);
    if (!ok) {
      transientScrub?.cancel();
    }
    return ok;
  };

  const engine2dMaterials = project
    ? Object.values(project.materials).filter(
        (record) => resolveMaterialData(project, record.id).data?.role === 'engine-2d',
      )
    : [];

  const gridMeshField =
    node.gridMesh || gridMeshEligible(space, node) ? (
      <StageGridMeshField
        value={node.gridMesh}
        disabled={disabled}
        onScrub={transientScrub ? (next) => scrubNodeField('gridMesh', next) : undefined}
        onScrubCancel={cancelScrub}
        onCommit={(gridMesh) => commitLayering({ gridMesh })}
      />
    ) : null;

  return (
    <div className="space-y-1">
      <InspectorSection
        title={t('stageInspector.transform.title')}
        parameters={['transform.']}
        icon={<Move3d className="size-3.5 text-muted-foreground" aria-hidden="true" />}
        defaultOpen
      >
        <VecField
          parameter="transform.position"
          label={t('stageInspector.transform.position')}
          value={position}
          dimensions={dimensions}
          step={is2d ? 1 : 0.1}
          disabled={disabled}
          onScrub={transientScrub ? (next) => scrubTransformField('position', next) : undefined}
          onScrubCancel={cancelScrub}
          onCommit={(next) => commitTransformField('position', next)}
        />

        {is2d ? (
          <div className="space-y-1">
            <div className="text-[11px] text-muted-foreground">
              {t('stageInspector.transform.rotation')}
            </div>
            <StageParameterControl
              path="transform.rotationDeg"
              label={t('stageInspector.transform.rotation')}
              value={rotationDeg}
            >
              {({ value: shown, readOnly }) => (
                <ScrubNumberField
                  axis="z"
                  ariaLabel={t('stageInspector.transform.rotationZ')}
                  value={shown[2]}
                  step={1}
                  suffix="°"
                  disabled={disabled}
                  readOnly={readOnly}
                  onScrub={
                    transientScrub
                      ? (z) =>
                          scrubTransformField('rotationDeg', [rotationDeg[0], rotationDeg[1], z])
                      : undefined
                  }
                  onScrubCancel={cancelScrub}
                  onCommit={(z) =>
                    commitTransformField('rotationDeg', [rotationDeg[0], rotationDeg[1], z])
                  }
                />
              )}
            </StageParameterControl>
          </div>
        ) : (
          <VecField
            parameter="transform.rotationDeg"
            label={t('stageInspector.transform.rotation')}
            value={rotationDeg}
            dimensions={3}
            step={1}
            suffix="°"
            disabled={disabled}
            onScrub={
              transientScrub ? (next) => scrubTransformField('rotationDeg', next) : undefined
            }
            onScrubCancel={cancelScrub}
            onCommit={(next) => commitTransformField('rotationDeg', next)}
          />
        )}

        <VecField
          parameter="transform.scale"
          label={t('stageInspector.transform.scale')}
          value={scale}
          dimensions={dimensions}
          step={0.05}
          disabled={disabled}
          onScrub={transientScrub ? (next) => scrubTransformField('scale', next) : undefined}
          onScrubCancel={cancelScrub}
          onCommit={(next) => commitTransformField('scale', next)}
        />

        <VecField
          parameter="transform.pivot"
          label={t('stageInspector.transform.pivot')}
          value={pivot}
          dimensions={dimensions}
          step={is2d ? 1 : 0.05}
          disabled={disabled}
          onScrub={transientScrub ? (next) => scrubTransformField('pivot', next) : undefined}
          onScrubCancel={cancelScrub}
          onCommit={(next) => commitTransformField('pivot', next)}
        />

        {billboardAllowed ? (
          <label className="flex items-center justify-between gap-2 pt-0.5">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.transform.billboard')}
            </span>
            <select
              aria-label={t('stageInspector.transform.billboard')}
              value={billboard}
              disabled={disabled}
              onChange={(event) => {
                const next = event.currentTarget.value as 'none' | 'y-axis' | 'full';
                void commitTransformField('billboard', next === 'none' ? undefined : next);
              }}
              className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
            >
              <option value="none">{t('stageInspector.transform.billboardNone')}</option>
              <option value="y-axis">{t('stageInspector.transform.billboardYAxis')}</option>
              <option value="full">{t('stageInspector.transform.billboardFull')}</option>
            </select>
          </label>
        ) : null}
      </InspectorSection>

      {is2d ? (
        <InspectorSection
          title={t('stageInspector.layering2d.title')}
          parameters={['flattenMaterialApplication.']}
          icon={<Layers className="size-3.5 text-muted-foreground" aria-hidden="true" />}
          defaultOpen={false}
        >
          <div className="space-y-1.5">
            <div className="flex items-center justify-between">
              <span className="text-[11px] text-muted-foreground">
                {t('stageInspector.layering2d.bounds')}
              </span>
              {activeBounds ? (
                <Button
                  type="button"
                  size="xs"
                  variant="ghost"
                  disabled={disabled}
                  onClick={() => void onCommitLayering({ bounds: undefined })}
                >
                  {t('stageInspector.layering2d.clear')}
                </Button>
              ) : (
                <Button
                  type="button"
                  size="xs"
                  variant="outline"
                  disabled={disabled}
                  onClick={() =>
                    void onCommitLayering({
                      bounds: { x: -128, y: -128, width: 256, height: 256 },
                    })
                  }
                >
                  {t('stageInspector.layering2d.addBounds')}
                </Button>
              )}
            </div>
            {activeBounds ? (
              <div className="grid grid-cols-2 gap-1">
                <ScrubNumberField
                  label="X"
                  ariaLabel={t('stageInspector.layering2d.boundsX')}
                  value={activeBounds.x}
                  step={1}
                  disabled={disabled}
                  onScrub={
                    transientScrub
                      ? (x) => scrubNodeField('bounds', { ...activeBounds, x })
                      : undefined
                  }
                  onScrubCancel={cancelScrub}
                  onCommit={(x) => commitLayering({ bounds: { ...activeBounds, x } })}
                />
                <ScrubNumberField
                  label="Y"
                  ariaLabel={t('stageInspector.layering2d.boundsY')}
                  value={activeBounds.y}
                  step={1}
                  disabled={disabled}
                  onScrub={
                    transientScrub
                      ? (y) => scrubNodeField('bounds', { ...activeBounds, y })
                      : undefined
                  }
                  onScrubCancel={cancelScrub}
                  onCommit={(y) => commitLayering({ bounds: { ...activeBounds, y } })}
                />
                <ScrubNumberField
                  label="W"
                  ariaLabel={t('stageInspector.layering2d.boundsWidth')}
                  value={activeBounds.width}
                  min={0.001}
                  step={1}
                  disabled={disabled}
                  onScrub={
                    transientScrub
                      ? (width) => scrubNodeField('bounds', { ...activeBounds, width })
                      : undefined
                  }
                  onScrubCancel={cancelScrub}
                  onCommit={(width) => commitLayering({ bounds: { ...activeBounds, width } })}
                />
                <ScrubNumberField
                  label="H"
                  ariaLabel={t('stageInspector.layering2d.boundsHeight')}
                  value={activeBounds.height}
                  min={0.001}
                  step={1}
                  disabled={disabled}
                  onScrub={
                    transientScrub
                      ? (height) => scrubNodeField('bounds', { ...activeBounds, height })
                      : undefined
                  }
                  onScrubCancel={cancelScrub}
                  onCommit={(height) => commitLayering({ bounds: { ...activeBounds, height } })}
                />
              </div>
            ) : null}
          </div>

          <label className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.layering2d.plane')}
            </span>
            <select
              aria-label={t('stageInspector.layering2d.plane')}
              value={node.plane ?? ''}
              disabled={disabled}
              onChange={(event) => {
                const value = event.currentTarget.value as
                  | ''
                  | 'world-background'
                  | 'world-content'
                  | 'world-overlay';
                void onCommitLayering({ plane: value || undefined });
              }}
              className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
            >
              <option value="">{t('stageInspector.layering2d.planeDefault')}</option>
              <option value="world-background">
                {t('stageInspector.layering2d.planeBackground')}
              </option>
              <option value="world-content">{t('stageInspector.layering2d.planeContent')}</option>
              <option value="world-overlay">{t('stageInspector.layering2d.planeOverlay')}</option>
            </select>
          </label>

          <ScrubNumberField
            label={t('stageInspector.layering2d.painterOrder')}
            ariaLabel={t('stageInspector.layering2d.painterOrder')}
            value={node.painterOrder ?? 0}
            min={-2147483648}
            max={2147483647}
            step={1}
            precision={0}
            disabled={disabled}
            onScrub={
              transientScrub
                ? (painterOrder) => {
                    const intOrder = Math.trunc(painterOrder);
                    scrubNodeField('painterOrder', intOrder === 0 ? undefined : intOrder);
                  }
                : undefined
            }
            onScrubCancel={cancelScrub}
            onCommit={(painterOrder) =>
              commitLayering({
                painterOrder: Math.trunc(painterOrder) === 0 ? undefined : Math.trunc(painterOrder),
              })
            }
          />
          <ScrubNumberField
            label={t('stageInspector.layering2d.zpos')}
            ariaLabel={t('stageInspector.layering2d.zpos')}
            value={node.zpos ?? 0}
            step={0.1}
            disabled={disabled}
            onScrub={
              transientScrub
                ? (zpos) => scrubNodeField('zpos', zpos === 0 ? undefined : zpos)
                : undefined
            }
            onScrubCancel={cancelScrub}
            onCommit={(zpos) => commitLayering({ zpos: zpos === 0 ? undefined : zpos })}
          />

          <div className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.layering2d.zzoom')}
            </span>
            <Switch
              size="sm"
              aria-label={t('stageInspector.layering2d.zzoom')}
              checked={Boolean(node.zzoom)}
              disabled={disabled}
              onCheckedChange={(checked) =>
                void onCommitLayering({ zzoom: checked ? true : undefined })
              }
            />
          </div>

          <div className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.layering2d.flatten')}
            </span>
            <Switch
              size="sm"
              aria-label={t('stageInspector.layering2d.flatten')}
              checked={Boolean(node.flatten)}
              disabled={disabled}
              onCheckedChange={(checked) =>
                void onCommitLayering(
                  checked
                    ? { flatten: true }
                    : {
                        flatten: undefined,
                        flattenBounds: undefined,
                        flattenMaterialApplication: undefined,
                      },
                )
              }
            />
          </div>

          {gridMeshField}

          {node.flatten ? (
            <div className="space-y-1.5 border-t border-border/60 pt-1.5 first:border-0 first:pt-0">
              <div className="flex items-center justify-between">
                <span className="text-[11px] text-muted-foreground">
                  {t('stageInspector.layering2d.flattenBounds')}
                </span>
                <Button
                  type="button"
                  size="xs"
                  variant={node.flattenBounds ? 'ghost' : 'outline'}
                  disabled={disabled}
                  onClick={() =>
                    void onCommitLayering({
                      flattenBounds: node.flattenBounds
                        ? undefined
                        : (canvasSubtreeBounds(node, project) ?? {
                            x: 0,
                            y: 0,
                            width: 100,
                            height: 100,
                          }),
                    })
                  }
                >
                  {node.flattenBounds
                    ? t('stageInspector.layering2d.clear')
                    : t('stageInspector.layering2d.addFlattenBounds')}
                </Button>
              </div>
              {node.flattenBounds ? (
                <StageRectFields
                  name={t('stageInspector.layering2d.flattenBounds')}
                  value={node.flattenBounds}
                  disabled={disabled}
                  onScrub={
                    transientScrub ? (next) => scrubNodeField('flattenBounds', next) : undefined
                  }
                  onScrubCancel={cancelScrub}
                  onCommit={(flattenBounds) => commitLayering({ flattenBounds })}
                />
              ) : null}
              {project ? (
                <div className="space-y-1">
                  <StageParameterControl
                    path="flattenMaterialApplication.material"
                    label={t('stageInspector.layering2d.flattenMaterial')}
                    value={node.flattenMaterialApplication?.material}
                  >
                    {({ value, readOnly }) => (
                      <label className="block space-y-1">
                        <span className="text-[11px] text-muted-foreground">
                          {t('stageInspector.layering2d.flattenMaterial')}
                        </span>
                        <select
                          aria-label={t('stageInspector.layering2d.flattenMaterial')}
                          value={value?.$ref.id ?? ''}
                          disabled={disabled || readOnly}
                          onChange={(event) => {
                            const id = event.currentTarget.value;
                            void onCommitLayering({
                              flattenMaterialApplication: id
                                ? emptyMaterialApplication(id)
                                : undefined,
                            });
                          }}
                          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                        >
                          <option value="">{t('stageInspector.layering2d.noMaterial')}</option>
                          {engine2dMaterials.map((record) => (
                            <option key={record.id} value={record.id}>
                              {record.label}
                            </option>
                          ))}
                        </select>
                      </label>
                    )}
                  </StageParameterControl>
                  {node.flattenMaterialApplication ? (
                    <fieldset disabled={disabled} className="min-w-0">
                      <MaterialApplicationEditor
                        project={project}
                        value={node.flattenMaterialApplication}
                        expectedRole="engine-2d"
                        hideMaterialSelector
                        bindingPath="flattenMaterialApplication"
                        overrideLabel={t('stageInspector.layering2d.flattenMaterial')}
                        onChange={(application) => {
                          if (!disabled && application) {
                            void onCommitLayering({ flattenMaterialApplication: application });
                          }
                        }}
                      />
                    </fieldset>
                  ) : null}
                </div>
              ) : null}
            </div>
          ) : null}
        </InspectorSection>
      ) : gridMeshField ? (
        <InspectorSection
          title={t('stageInspector.layering2d.gridMesh')}
          icon={<Grid3x3 className="size-3.5 text-muted-foreground" aria-hidden="true" />}
          defaultOpen
        >
          {gridMeshField}
        </InspectorSection>
      ) : null}
    </div>
  );
}
