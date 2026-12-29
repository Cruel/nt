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

export type MountInputSource = CompositionValue | CompositionPropertySource;

/** One input of a mounted Composition: a fixed value, or a Global Property read live. */
export function MountedInputField({
  name,
  declaration,
  source,
  project,
  disabled,
  onSource,
}: {
  name: string;
  declaration: CompositionInput;
  source: MountInputSource | undefined;
  project: AuthoringProject;
  disabled: boolean;
  onSource: (source: MountInputSource | undefined) => void;
}) {
  const { t } = useTranslation('workspace');
  const label = declaration.label ?? name;
  const property = isCompositionPropertySource(source) ? source.property : undefined;
  const choices = propertyChoices(project, declaration, 'input');
  return (
    <>
      {property === undefined && (
        <CompositionInputControl
          name={name}
          declaration={declaration}
          value={mountInputValue(source, declaration, project)}
          project={project}
          disabled={disabled}
          onValue={onSource}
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
              if (id) onSource({ kind: 'property', property: id });
              else if (property !== undefined) onSource(undefined);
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
