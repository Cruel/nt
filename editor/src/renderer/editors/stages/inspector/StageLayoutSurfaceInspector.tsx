import { useTranslation } from 'react-i18next';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { resolveMaterialData } from '../../../../shared/project-schema/authoring-materials';
import {
  MAX_STAGE_SURFACE_AXIS,
  MAX_STAGE_SURFACE_PIXELS,
  type StageNodeData,
} from '../../../../shared/project-schema/authoring-spatial';

type LayoutSurfaceData = NonNullable<StageNodeData['layoutSurface']>;

const ENTITY_ID_PATTERN = /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/;
const HIGH_COST_BYTES_WARNING = 16 * 1024 * 1024;
const PX_WIDTH_RE = /\bwidth\s*:\s*(\d+(?:\.\d+)?)\s*px\b/i;
const PX_HEIGHT_RE = /\bheight\s*:\s*(\d+(?:\.\d+)?)\s*px\b/i;

function formatBytes(bytes: number): string {
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
  return `${Math.round(bytes / 1024)} KiB`;
}

function layoutFixedPxOverflow(
  project: AuthoringProject | null | undefined,
  layoutId: string,
  width: number,
  height: number,
): { width: number; height: number } | null {
  const layout = project?.layouts[layoutId]?.data;
  if (!layout) return null;
  const sources = [
    layout.rcss.sourceMode === 'inline' ? layout.rcss.sourceText : '',
    layout.rml.sourceMode === 'inline' ? layout.rml.sourceText : '',
  ].join('\n');
  const wMatch = PX_WIDTH_RE.exec(sources);
  const hMatch = PX_HEIGHT_RE.exec(sources);
  const fixedW = wMatch ? Number(wMatch[1]) : 0;
  const fixedH = hMatch ? Number(hMatch[1]) : 0;
  if (fixedW > width || fixedH > height) return { width: fixedW, height: fixedH };
  return null;
}

export interface StageLayoutSurfaceInspectorProps {
  layoutSurface: LayoutSurfaceData;
  meshSize?: readonly [number, number, number];
  project: AuthoringProject | null | undefined;
  disabled: boolean;
  onCommit: (next: LayoutSurfaceData) => Promise<boolean>;
}

export function StageLayoutSurfaceInspector({
  layoutSurface,
  meshSize,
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

  const pixels = layoutSurface.width * layoutSurface.height;
  const colorBytes = pixels * 4;
  const scratchBytes = pixels * 4;
  const materialBytes = layoutSurface.materialApplication ? pixels * 8 : 0;
  const totalBytes = colorBytes + scratchBytes + materialBytes;
  const exceedsLimit = pixels > MAX_STAGE_SURFACE_PIXELS;
  const highCost = !exceedsLimit && totalBytes > HIGH_COST_BYTES_WARNING;
  const planeAspect = meshSize && meshSize[0] > 0 && meshSize[1] > 0 ? meshSize[0] / meshSize[1] : null;
  const panelAspect = layoutSurface.width / Math.max(1, layoutSurface.height);
  const aspectMismatch =
    planeAspect !== null && Math.abs(panelAspect / planeAspect - 1) > 0.01;
  const overflow = layoutFixedPxOverflow(
    project,
    layoutSurface.layout.$ref.id,
    layoutSurface.width,
    layoutSurface.height,
  );
  const textScaleInherits =
    (project?.layouts[layoutSurface.layout.$ref.id]?.data.scalePolicy?.text ?? 'inherit') ===
    'inherit';

  const commitDimension = (field: 'width' | 'height', raw: string, input: HTMLInputElement) => {
    const parsed = Number(raw.trim());
    if (
      !Number.isInteger(parsed) ||
      parsed < 1 ||
      parsed > MAX_STAGE_SURFACE_AXIS ||
      (field === 'width' ? parsed * layoutSurface.height : layoutSurface.width * parsed) >
        MAX_STAGE_SURFACE_PIXELS
    ) {
      input.value = String(layoutSurface[field]);
      return;
    }
    if (parsed !== layoutSurface[field]) {
      void onCommit({ ...layoutSurface, [field]: parsed });
    }
  };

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

      <div className="grid grid-cols-2 gap-1.5">
        <label className="block space-y-1">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.layoutSurface.width')}
          </span>
          <input
            key={`width:${layoutSurface.width}`}
            type="number"
            min={1}
            max={MAX_STAGE_SURFACE_AXIS}
            step={1}
            aria-label={t('stageInspector.layoutSurface.width')}
            defaultValue={layoutSurface.width}
            disabled={disabled}
            onBlur={(event) =>
              commitDimension('width', event.currentTarget.value, event.currentTarget)
            }
            className="block h-6 w-full rounded border border-input bg-background px-1.5 font-mono text-[11px] disabled:opacity-50"
          />
        </label>
        <label className="block space-y-1">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.layoutSurface.height')}
          </span>
          <input
            key={`height:${layoutSurface.height}`}
            type="number"
            min={1}
            max={MAX_STAGE_SURFACE_AXIS}
            step={1}
            aria-label={t('stageInspector.layoutSurface.height')}
            defaultValue={layoutSurface.height}
            disabled={disabled}
            onBlur={(event) =>
              commitDimension('height', event.currentTarget.value, event.currentTarget)
            }
            className="block h-6 w-full rounded border border-input bg-background px-1.5 font-mono text-[11px] disabled:opacity-50"
          />
        </label>
      </div>

      <p className="text-[10px] text-muted-foreground">
        {t('stageInspector.layoutSurface.costSummary', {
          color: formatBytes(colorBytes),
          scratch: formatBytes(scratchBytes),
          material: formatBytes(materialBytes),
          total: formatBytes(totalBytes),
        })}
      </p>
      {exceedsLimit ? (
        <p role="alert" className="text-[10px] text-destructive">
          {t('stageInspector.layoutSurface.limitWarning', {
            maxPixels: MAX_STAGE_SURFACE_PIXELS.toLocaleString(),
          })}
        </p>
      ) : null}
      {highCost ? (
        <p role="status" className="text-[10px] text-amber-600 dark:text-amber-400">
          {t('stageInspector.layoutSurface.costWarning', { total: formatBytes(totalBytes) })}
        </p>
      ) : null}
      {aspectMismatch ? (
        <p role="status" className="text-[10px] text-amber-600 dark:text-amber-400">
          {t('stageInspector.layoutSurface.aspectWarning', {
            panelAspect: panelAspect.toFixed(2),
            planeAspect: planeAspect.toFixed(2),
          })}
        </p>
      ) : null}
      {overflow ? (
        <p role="status" className="text-[10px] text-amber-600 dark:text-amber-400">
          {t('stageInspector.layoutSurface.overflowWarning', {
            fixedWidth: overflow.width,
            fixedHeight: overflow.height,
            width: layoutSurface.width,
            height: layoutSurface.height,
          })}
        </p>
      ) : null}
      {textScaleInherits ? (
        <p className="text-[10px] text-muted-foreground">
          {t('stageInspector.layoutSurface.textScaleHint')}
        </p>
      ) : null}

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
