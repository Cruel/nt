import { useTranslation } from 'react-i18next';
import { Select, SelectItem } from '@/components/ui/select';
import {
  isCompositionPropertySource,
  type CompositionPropertySource,
} from '../../../shared/project-schema/authoring-composition-contract';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  CompositionInputControl,
  type CompositionInput,
  type CompositionValue,
} from './CompositionInputControl';
import { mountInputValue, propertyChoices } from './composition-contract-editing';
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
  allowProperty = true,
  onScrub,
  onScrubCancel,
  onSource,
}: {
  name: string;
  declaration: CompositionInput;
  source: MountInputSource | undefined;
  project: AuthoringProject;
  disabled: boolean;
  /** Only a mount on a Stage may read a Property. */
  allowProperty?: boolean;
  onScrub?: (value: CompositionValue) => void;
  onScrubCancel?: () => void;
  /** Resolves to `false` if the edit was rejected. */
  onSource: (source: MountInputSource | undefined) => Promise<boolean>;
}) {
  const { t } = useTranslation('workspace');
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
  const property = isCompositionPropertySource(source) ? source.property : undefined;
  const choices = allowProperty ? propertyChoices(project, declaration, 'input') : [];
  return (
    <>
      {property === undefined && (
        <CompositionInputControl
          name={name}
          declaration={declaration}
          value={mountInputValue(source, declaration, project)}
          project={project}
          disabled={disabled}
          onValue={(value) => void onSource(value)}
        />
      )}
      {(property !== undefined || choices.length > 0) && (
        <label className="block space-y-1 text-[11px] text-muted-foreground">
          {t('stageInspector.compositionInstance.propertySource', { label })}
          <Select
            value={property ?? null}
            disabled={disabled}
            placeholderItem={t('stageInspector.compositionInstance.noPropertySource')}
            onValueChange={(id) => {
              if (id) void onSource({ kind: 'property', property: id });
              else if (property !== undefined) void onSource(undefined);
            }}
          >
            {property !== undefined && !choices.some((record) => record.id === property) && (
              <SelectItem value={property} disabled>
                {t('stageInspector.compositionInstance.invalidPropertySource', { id: property })}
              </SelectItem>
            )}
            {choices.map((record) => (
              <SelectItem key={record.id} value={record.id}>
                {record.label} ({record.id})
              </SelectItem>
            ))}
          </Select>
        </label>
      )}
    </>
  );
}
