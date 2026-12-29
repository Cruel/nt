import { useTranslation } from 'react-i18next';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { MAX_SIMULATION_ATTACHMENTS } from '../../../../shared/project-schema/authoring-material-applications';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import type { StageFieldScope } from '../DurableStageInput';
import {
  StageFixedStepFields,
  StageNumberField,
  StageRoleMaterialField,
} from './StageGpuStateFields';
import { StageParameterField } from './StageParameterField';
import { StagePointerBrushFields } from './StagePointerBrushFields';

type Surface = NonNullable<StageNodeData['simulationSurface']>;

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
  return (
    <fieldset
      data-workbench-anchor="simulationSurface"
      className="min-w-0 space-y-2"
      disabled={disabled}
    >
      <StageRoleMaterialField
        label={t('simulationSurface.material')}
        role="simulation"
        project={project}
        value={surface.material}
        disabled={disabled}
        excludeSimulationNode={nodePath}
        onCommit={(material) => onCommit({ ...surface, material })}
      />
      <div className="grid grid-cols-2 gap-2">
        {(['width', 'height'] as const).map((axis) => (
          <StageNumberField
            key={axis}
            label={t(`simulationSurface.${axis}`)}
            scope={scope}
            field={['resolution', axis]}
            value={surface.resolution[axis]}
            min={16}
            max={1024}
            disabled={disabled}
            onCommit={(value) =>
              onCommit({ ...surface, resolution: { ...surface.resolution, [axis]: value } })
            }
          />
        ))}
        <StageNumberField
          label={t('simulationSurface.attachmentCount')}
          scope={scope}
          field={['attachmentCount']}
          value={surface.attachmentCount ?? 1}
          min={1}
          max={MAX_SIMULATION_ATTACHMENTS}
          disabled={disabled}
          onCommit={(attachmentCount) => onCommit({ ...surface, attachmentCount })}
        />
        <StageFixedStepFields
          value={surface}
          scope={scope}
          disabled={disabled}
          onCommit={(patch) => onCommit({ ...surface, ...patch })}
        />
      </div>
      <StageParameterField
        address={{ attachment: 'simulationSurface', parameter: 'timeScale' }}
        label={t('simulationSurface.timeScale')}
        value={surface.timeScale}
        disabled={disabled}
        onCommit={(timeScale) =>
          typeof timeScale === 'number' && onCommit({ ...surface, timeScale })
        }
      />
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
