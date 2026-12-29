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
  type StageMaterialApplication,
} from '../../../../shared/project-schema/authoring-material-applications';
import type { ShaderRole } from '../../../../shared/project-schema/authoring-shaders';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { DurableStageInput, type StageFieldScope } from '../DurableStageInput';

type FixedStep = Pick<
  NonNullable<StageNodeData['simulationSurface']>,
  'fixedFps' | 'maxSubsteps' | 'seed' | 'prewarmSteps' | 'pausePolicy'
>;
const fixedStepSettings = [
  ['fixedFps', 60, 15, 120],
  ['maxSubsteps', 4, 1, 8],
  ['seed', 0, 0, 4294967295],
  ['prewarmSteps', 0, 0, 240],
] as const;

export function StageNumberField({
  label,
  scope,
  field,
  value,
  min,
  max,
  mode = 'integer',
  disabled,
  onCommit,
}: {
  label: string;
  scope: StageFieldScope;
  field: string[];
  value: number;
  min: number;
  max: number;
  mode?: 'integer' | 'decimal';
  disabled: boolean;
  onCommit: (value: number) => Promise<boolean>;
}) {
  return (
    <label className="block space-y-1 text-xs">
      <span className="block">{label}</span>
      <DurableStageInput
        scope={scope}
        field={field}
        value={String(value)}
        disabled={disabled}
        inputMode={mode === 'integer' ? 'numeric' : 'decimal'}
        code="editor.pending-input.number.invalid"
        validate={(raw) => parseProjectNumberText(raw, { mode, min, max }) !== undefined}
        onCommit={(raw) => onCommit(Number(raw))}
      />
    </label>
  );
}

/** Fields of every attachment that steps GPU state at a fixed rate. */
export function StageFixedStepFields({
  value,
  scope,
  disabled,
  onCommit,
}: {
  value: FixedStep;
  scope: StageFieldScope;
  disabled: boolean;
  onCommit: (patch: FixedStep) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
  const pausePolicies = (['gameplay', 'unscaled'] as const).map((policy) => ({
    value: policy,
    label: t(`reactiveDrivers.${policy}`),
  }));
  return (
    <>
      {fixedStepSettings.map(([key, fallback, min, max]) => (
        <StageNumberField
          key={key}
          label={t(`simulationSurface.${key}`)}
          scope={scope}
          field={[key]}
          value={value[key] ?? fallback}
          min={min}
          max={max}
          disabled={disabled}
          onCommit={(next) => onCommit({ [key]: next })}
        />
      ))}
      <label className="block space-y-1 text-xs">
        <span className="block">{t('simulationSurface.pausePolicy')}</span>
        <Select
          value={value.pausePolicy ?? 'gameplay'}
          items={pausePolicies}
          disabled={disabled}
          onValueChange={(pausePolicy) => {
            if (pausePolicy) void onCommit({ pausePolicy });
          }}
        >
          <SelectTrigger aria-label={t('simulationSurface.pausePolicy')}>
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {pausePolicies.map((policy) => (
              <SelectItem key={policy.value} value={policy.value}>
                {policy.label}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
      </label>
    </>
  );
}

/** A required Material application that offers only Materials with one role. */
export function StageRoleMaterialField({
  label,
  role,
  project,
  value,
  disabled,
  excludeSimulationNode,
  onCommit,
}: {
  label: string;
  role: ShaderRole;
  project: AuthoringProject;
  value: StageMaterialApplication;
  disabled: boolean;
  excludeSimulationNode?: string;
  onCommit: (value: StageMaterialApplication) => Promise<boolean>;
}) {
  const materials = Object.values(project.materials)
    .filter(({ id }) => materialRole(project, id) === role)
    .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));
  const materialId = value.material.$ref.id;
  const missing = !materials.some(({ id }) => id === materialId);
  return (
    <div className="space-y-2">
      <label className="block space-y-1 text-xs">
        <span>{label}</span>
        <Select
          value={materialId}
          items={[
            ...materials.map(({ id, label }) => ({ value: id, label })),
            ...(missing ? [{ value: materialId, label: materialId }] : []),
          ]}
          disabled={disabled}
          onValueChange={(id) => {
            if (id && id !== materialId) void onCommit(emptyMaterialApplication(id));
          }}
        >
          <SelectTrigger aria-label={label}>
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {missing && (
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
        value={value}
        hideMaterialSelector
        expectedRole={role}
        excludeSimulationNode={excludeSimulationNode}
        allowClear={false}
        onChange={(material) => {
          if (material && !disabled) void onCommit(material);
        }}
      />
    </div>
  );
}
