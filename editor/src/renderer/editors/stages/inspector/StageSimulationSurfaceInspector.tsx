import { useTranslation } from 'react-i18next';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { parseProjectNumberText } from '@/commands/project-number-input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { materialRole } from '../../../../shared/project-schema/authoring-materials';
import {
  emptyMaterialApplication,
  MAX_SIMULATION_ATTACHMENTS,
} from '../../../../shared/project-schema/authoring-material-applications';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { DurableStageInput, type StageFieldScope } from '../DurableStageInput';
import { StagePointerBrushFields } from './StagePointerBrushFields';

type Surface = NonNullable<StageNodeData['simulationSurface']>;
const settings = [
  ['attachmentCount', 1, 1, MAX_SIMULATION_ATTACHMENTS],
  ['fixedFps', 60, 15, 120],
  ['maxSubsteps', 4, 1, 8],
  ['seed', 0, 0, 4294967295],
  ['prewarmSteps', 0, 0, 240],
] as const;

export function StageSimulationSurfaceInspector({
  surface,
  project,
  scope,
  disabled,
  derivedBounds,
  defaultBounds,
  nodePath,
  onCommit,
}: {
  surface: Surface;
  project: AuthoringProject;
  scope: StageFieldScope;
  disabled: boolean;
  derivedBounds: boolean;
  nodePath: string;
  defaultBounds: NonNullable<StageNodeData['bounds']>;
  onCommit: (value: Surface) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const materials = Object.values(project.materials)
    .filter(({ id }) => materialRole(project, id) === 'simulation')
    .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));
  const materialId = surface.material.material.$ref.id;
  const number = (
    field: string[],
    label: string,
    value: number,
    min: number,
    max: number,
    change: (value: number) => Promise<boolean>,
  ) => (
    <label key={field.join('/')} className="block space-y-1 text-xs">
      <span className="block">{label}</span>
      <DurableStageInput
        scope={scope}
        field={field}
        value={String(value)}
        disabled={disabled}
        inputMode="numeric"
        code="editor.pending-input.number.invalid"
        validate={(raw) => parseProjectNumberText(raw, { mode: 'integer', min, max }) !== undefined}
        onCommit={(raw) => change(Number(raw))}
      />
    </label>
  );
  return (
    <fieldset
      data-workbench-anchor="simulationSurface"
      className="min-w-0 space-y-2"
      disabled={disabled}
    >
      <label className="block space-y-1 text-xs">
        <span>{t('simulationSurface.material')}</span>
        <Select
          value={materialId}
          items={[
            ...materials.map(({ id, label }) => ({ value: id, label })),
            ...(!materials.some(({ id }) => id === materialId)
              ? [{ value: materialId, label: materialId }]
              : []),
          ]}
          disabled={disabled}
          onValueChange={(id) => {
            if (id && id !== materialId)
              void onCommit({ ...surface, material: emptyMaterialApplication(id) });
          }}
        >
          <SelectTrigger aria-label={t('simulationSurface.material')}>
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {!materials.some(({ id }) => id === materialId) && (
              <SelectItem value={materialId} disabled>
                {materialId}
              </SelectItem>
            )}
            {materials.map(({ id, label }) => (
              <SelectItem key={id} value={id}>
                {label}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
      </label>
      <MaterialApplicationEditor
        project={project}
        value={surface.material}
        hideMaterialSelector
        expectedRole="simulation"
        excludeSimulationNode={nodePath}
        allowClear={false}
        onChange={(material) => {
          if (material && !disabled) void onCommit({ ...surface, material });
        }}
      />
      <div className="grid grid-cols-2 gap-2">
        {(['width', 'height'] as const).map((axis) =>
          number(
            ['resolution', axis],
            t(`simulationSurface.${axis}`),
            surface.resolution[axis],
            16,
            1024,
            (value) =>
              onCommit({ ...surface, resolution: { ...surface.resolution, [axis]: value } }),
          ),
        )}
        {settings.map(([key, fallback, min, max]) =>
          number(
            [key],
            t(`simulationSurface.${key}`),
            surface[key] ?? fallback,
            min,
            max,
            (value) => onCommit({ ...surface, [key]: value }),
          ),
        )}
        <label className="block space-y-1 text-xs">
          <span className="block">{t('simulationSurface.pausePolicy')}</span>
          <Select<NonNullable<Surface['pausePolicy']>>
            value={surface.pausePolicy ?? 'gameplay'}
            items={[
              { value: 'gameplay', label: t('reactiveDrivers.gameplay') },
              { value: 'unscaled', label: t('reactiveDrivers.unscaled') },
            ]}
            disabled={disabled}
            onValueChange={(pausePolicy) => {
              if (pausePolicy) void onCommit({ ...surface, pausePolicy });
            }}
          >
            <SelectTrigger aria-label={t('simulationSurface.pausePolicy')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              <SelectItem value="gameplay">{t('reactiveDrivers.gameplay')}</SelectItem>
              <SelectItem value="unscaled">{t('reactiveDrivers.unscaled')}</SelectItem>
            </SelectContent>
          </Select>
        </label>
      </div>
      <StagePointerBrushFields
        value={surface.pointerBrush}
        scope={{ ...scope, pathParts: [...scope.pathParts, 'pointerBrush'] }}
        disabled={disabled}
        derivedBounds={derivedBounds}
        defaultBounds={defaultBounds}
        simulation
        onCommit={(pointerBrush) => onCommit({ ...surface, pointerBrush })}
      />
    </fieldset>
  );
}
