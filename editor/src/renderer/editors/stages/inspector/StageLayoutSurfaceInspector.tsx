import { useTranslation } from 'react-i18next';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { resolveMaterialData } from '../../../../shared/project-schema/authoring-materials';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';

type LayoutSurfaceData = NonNullable<StageNodeData['layoutSurface']>;

const ENTITY_ID_PATTERN = /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/;

export interface StageLayoutSurfaceInspectorProps {
  layoutSurface: LayoutSurfaceData;
  project: AuthoringProject | null | undefined;
  disabled: boolean;
  onCommit: (next: LayoutSurfaceData) => Promise<boolean>;
}

export function StageLayoutSurfaceInspector({
  layoutSurface,
  project,
  disabled,
  onCommit,
}: StageLayoutSurfaceInspectorProps) {
  const { t } = useTranslation('workspace');
  const layouts = project
    ? Object.values(project.layouts).sort(
        (a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id),
      )
    : [];

  const engine2dMaterials = project
    ? Object.values(project.materials)
        .filter((record) => resolveMaterialData(project, record.id).data?.role === 'engine-2d')
        .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
    : [];

  return (
    <div className="space-y-2">
      <label className="block space-y-1">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.layoutSurface.layout')}
        </span>
        <select
          aria-label={t('stageInspector.layoutSurface.layout')}
          value={layoutSurface.layout.$ref.id}
          disabled={disabled}
          onChange={(event) => {
            const id = event.currentTarget.value;
            if (!id) return;
            void onCommit({
              ...layoutSurface,
              layout: { $ref: { collection: 'layouts', id } },
            });
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {!layouts.some((record) => record.id === layoutSurface.layout.$ref.id) ? (
            <option value={layoutSurface.layout.$ref.id}>{layoutSurface.layout.$ref.id}</option>
          ) : null}
          {layouts.map((record) => (
            <option key={record.id} value={record.id}>
              {record.label}
            </option>
          ))}
        </select>
      </label>

      <label className="block space-y-1">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.layoutSurface.surface')}
        </span>
        <input
          key={layoutSurface.surface}
          type="text"
          aria-label={t('stageInspector.layoutSurface.surface')}
          defaultValue={layoutSurface.surface}
          disabled={disabled}
          onBlur={(event) => {
            const surface = event.currentTarget.value.trim();
            if (ENTITY_ID_PATTERN.test(surface) && surface !== layoutSurface.surface) {
              void onCommit({ ...layoutSurface, surface });
            } else {
              event.currentTarget.value = layoutSurface.surface;
            }
          }}
          className="block h-6 w-full rounded border border-input bg-background px-1.5 font-mono text-[11px] disabled:opacity-50"
        />
      </label>

      {project ? (
        <div className="space-y-1.5">
          <label className="block space-y-1">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.layoutSurface.material')}
            </span>
            <select
              aria-label={t('stageInspector.layoutSurface.material')}
              value={layoutSurface.materialApplication?.material.$ref.id ?? ''}
              disabled={disabled}
              onChange={(event) => {
                const id = event.currentTarget.value;
                const { materialApplication: _old, ...rest } = layoutSurface;
                void onCommit(
                  id
                    ? {
                        ...rest,
                        materialApplication: layoutSurface.materialApplication
                          ? {
                              ...layoutSurface.materialApplication,
                              material: { $ref: { collection: 'materials', id } },
                            }
                          : emptyMaterialApplication(id),
                      }
                    : rest,
                );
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
          {layoutSurface.materialApplication ? (
            <fieldset disabled={disabled} className="min-w-0">
              <MaterialApplicationEditor
                project={project}
                value={layoutSurface.materialApplication}
                expectedRole="engine-2d"
                hideMaterialSelector
                overrideLabel={t('stageInspector.layoutSurface.material')}
                onChange={(application) => {
                  if (!disabled && application) {
                    void onCommit({ ...layoutSurface, materialApplication: application });
                  }
                }}
              />
            </fieldset>
          ) : null}
        </div>
      ) : null}
    </div>
  );
}
