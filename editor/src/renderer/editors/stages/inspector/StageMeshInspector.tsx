import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { resolveMaterialData } from '../../../../shared/project-schema/authoring-materials';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { liveFields } from './live-fields';
import { StageSurfaceSourceFields } from './StageSurfaceSourceFields';
import type { SiblingOutput } from '../stage-room-contexts';
import { VecField, type Vec3Tuple } from './VecField';
import { StageParameterControl } from './StageParameterControl';

type MeshData = NonNullable<StageNodeData['mesh']>;

export interface StageMeshInspectorProps {
  node: StageNodeData;
  mesh: MeshData;
  project: AuthoringProject | null | undefined;
  surfaces: readonly string[];
  siblings?: readonly SiblingOutput[];
  disabled: boolean;
  transientScrub?: StageTransientScrubController;
  onCommit: (next: MeshData) => Promise<boolean>;
}

const DEFAULT_MESH_SIZE: Vec3Tuple = [1, 1, 1];

export function StageMeshInspector({
  node,
  mesh,
  project,
  surfaces,
  siblings = [],
  disabled,
  transientScrub,
  onCommit,
}: StageMeshInspectorProps) {
  const { t } = useTranslation('workspace');
  const hasLayoutSurface = Boolean(node.layoutSurface);
  const hasMaterial = Boolean(mesh.materialApplication);
  const isBlendOnly = !hasMaterial && Boolean(mesh.transparent);

  const imageAssets = project
    ? Object.values(project.assets)
        .filter((record) => record.data.kind === 'image')
        .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
    : [];

  const engine3dMaterials = project
    ? Object.values(project.materials)
        .filter((record) => resolveMaterialData(project, record.id).data?.role === 'engine-3d')
        .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
    : [];

  const live = liveFields({
    path: '/mesh',
    data: mesh,
    disabled,
    transientScrub,
    onCommit: (next) => (next ? onCommit(next) : Promise.resolve(false)),
  });

  return (
    <div className="space-y-2">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.mesh.primitive')}
        </span>
        <select
          aria-label={t('stageInspector.mesh.primitive')}
          value={mesh.primitive}
          disabled={disabled || hasLayoutSurface}
          title={hasLayoutSurface ? t('stageInspector.mesh.lockedByLayoutSurface') : undefined}
          onChange={(event) => {
            const primitive = event.currentTarget.value as MeshData['primitive'];
            if (primitive !== mesh.primitive) {
              void live.commit({ ...mesh, primitive });
            }
          }}
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="box">{t('stageInspector.mesh.box')}</option>
          <option value="plane">{t('stageInspector.mesh.plane')}</option>
        </select>
      </label>

      <VecField
        label={t('stageInspector.mesh.size')}
        dimensions={3}
        min={0.001}
        step={0.1}
        {...live.field('size', DEFAULT_MESH_SIZE)}
      />

      {!hasLayoutSurface && (surfaces.length > 0 || siblings.length > 0 || mesh.output) ? (
        <StageSurfaceSourceFields
          allowNone
          value={mesh.output}
          surfaces={surfaces}
          siblings={siblings}
          disabled={disabled}
          onChange={(output) => {
            const { output: _old, ...rest } = mesh;
            if (!output) {
              void live.commit(rest);
              return;
            }
            // The live image takes the place of the texture and Material.
            const { texture: _texture, materialApplication: _material, ...plain } = rest;
            void live.commit({ ...plain, output });
          }}
        />
      ) : null}

      <label className="block space-y-1">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.mesh.texture')}
        </span>
        <select
          aria-label={t('stageInspector.mesh.texture')}
          value={mesh.texture?.$ref.id ?? ''}
          disabled={disabled || Boolean(mesh.output)}
          onChange={(event) => {
            const id = event.currentTarget.value;
            const { texture: _old, ...rest } = mesh;
            void live.commit(
              id ? { ...rest, texture: { $ref: { collection: 'assets', id } } } : rest,
            );
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="">{t('stageInspector.mesh.noTexture')}</option>
          {imageAssets.map((record) => (
            <option key={record.id} value={record.id}>
              {record.label}
            </option>
          ))}
        </select>
      </label>

      {!hasLayoutSurface && !mesh.output && project ? (
        <div className="space-y-1.5">
          <StageParameterControl
            path="materialApplication.material"
            label={t('lighting.material')}
            value={mesh.materialApplication?.material}
          >
            {({ value, readOnly }) => (
              <label className="block space-y-1">
                <span className="text-[11px] text-muted-foreground">{t('lighting.material')}</span>
                <select
                  aria-label={t('lighting.material')}
                  value={value?.$ref.id ?? ''}
                  disabled={disabled || readOnly}
                  onChange={(event) => {
                    const id = event.currentTarget.value;
                    const { materialApplication: _old, ...restMesh } = mesh;
                    if (id) {
                      const { transparent: _transparent, ...cleanRest } = restMesh;
                      void live.commit({
                        ...cleanRest,
                        materialApplication: mesh.materialApplication
                          ? {
                              ...mesh.materialApplication,
                              material: { $ref: { collection: 'materials', id } },
                            }
                          : emptyMaterialApplication(id),
                      });
                    } else {
                      void live.commit(restMesh);
                    }
                  }}
                  className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                >
                  <option value="">{t('lighting.inherit')}</option>
                  {engine3dMaterials.map((record) => (
                    <option key={record.id} value={record.id}>
                      {record.label}
                    </option>
                  ))}
                </select>
              </label>
            )}
          </StageParameterControl>
          {mesh.materialApplication ? (
            <fieldset disabled={disabled} className="min-w-0">
              <MaterialApplicationEditor
                project={project}
                value={mesh.materialApplication}
                expectedRole="engine-3d"
                hideMaterialSelector
                bindingPath="materialApplication"
                overrideLabel="Mesh override"
                onChange={(application) => {
                  if (!disabled && application) {
                    void live.commit({ ...mesh, materialApplication: application });
                  }
                }}
              />
            </fieldset>
          ) : null}
        </div>
      ) : null}

      {!hasMaterial ? (
        <div className="flex items-center justify-between gap-2">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.mesh.transparent')}
          </span>
          <Switch
            size="sm"
            aria-label={t('stageInspector.mesh.transparent')}
            checked={Boolean(mesh.transparent)}
            disabled={disabled}
            onCheckedChange={(checked) => {
              if (checked) {
                const { castShadows: _cast, ...rest } = mesh;
                void live.commit({ ...rest, transparent: true });
              } else {
                const { transparent: _old, ...rest } = mesh;
                void live.commit(rest);
              }
            }}
          />
        </div>
      ) : null}

      <div className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">{t('lighting.castShadows')}</span>
        <Switch
          size="sm"
          aria-label={t('lighting.castShadows')}
          checked={isBlendOnly ? false : (mesh.castShadows ?? true)}
          disabled={disabled || isBlendOnly}
          onCheckedChange={(checked) => void live.commit({ ...mesh, castShadows: checked })}
        />
      </div>

      <div className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">{t('lighting.receiveShadows')}</span>
        <Switch
          size="sm"
          aria-label={t('lighting.receiveShadows')}
          checked={mesh.receiveShadows ?? true}
          disabled={disabled}
          onCheckedChange={(checked) => void live.commit({ ...mesh, receiveShadows: checked })}
        />
      </div>
    </div>
  );
}
