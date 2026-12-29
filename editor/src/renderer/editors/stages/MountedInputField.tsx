import type { CompositionPropertySource } from '../../../shared/project-schema/authoring-composition-contract';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  CompositionInputControl,
  type CompositionInput,
  type CompositionValue,
} from './CompositionInputControl';
import { mountInputValue } from './composition-contract-editing';
import { CompositionNumericField, isNumericInput } from './CompositionNumericField';
import { StageParameterControl } from './inspector/StageParameterControl';
import type { ParameterValue } from './parameter-control';

export type MountInputSource = CompositionValue | CompositionPropertySource;

/** One input of a mounted Composition: a fixed value, a Global Property read live, or a binding. */
export function MountedInputField({
  name,
  declaration,
  source,
  project,
  disabled,
  onScrub,
  onScrubCancel,
  onSource,
}: {
  name: string;
  declaration: CompositionInput;
  source: MountInputSource | undefined;
  project: AuthoringProject;
  disabled: boolean;
  onScrub?: (value: CompositionValue) => void;
  onScrubCancel?: () => void;
  /** Resolves to `false` if the edit was rejected. */
  onSource: (source: MountInputSource | undefined) => Promise<boolean>;
}) {
  const label = declaration.label ?? name;
  if (isNumericInput(declaration))
    return (
      <StageParameterControl
        path={`inputs.${name}`}
        label={label}
        value={mountInputValue(source, declaration, project) as ParameterValue}
      >
        {({ value, readOnly }) => (
          <CompositionNumericField
            declaration={declaration}
            label={label}
            value={value}
            disabled={disabled}
            readOnly={readOnly}
            onScrub={onScrub}
            onScrubCancel={onScrubCancel}
            onCommit={onSource}
          />
        )}
      </StageParameterControl>
    );
  return (
    <StageParameterControl
      path={`inputs.${name}`}
      label={label}
      value={mountInputValue(source, declaration, project)}
    >
      {({ value, readOnly }) => (
        <CompositionInputControl
          name={name}
          declaration={declaration}
          value={value}
          project={project}
          disabled={disabled || readOnly}
          onValue={(next) => void onSource(next)}
        />
      )}
    </StageParameterControl>
  );
}
