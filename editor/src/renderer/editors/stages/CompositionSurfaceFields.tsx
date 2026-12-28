import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { surfaceReferenceKey } from '@/components/materials/simulation-surface-options';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { CompositionData } from '../../../shared/project-schema/authoring-spatial';
import { simulationSurfaceTargets } from './simulation-surface-targets';
import { validName } from './composition-contract-editing';

type Surfaces = NonNullable<CompositionData['surfaces']>;

export function CompositionSurfaceFields({
  data,
  project,
  onChange,
}: {
  data: CompositionData;
  project: AuthoringProject;
  onChange: (surfaces: Surfaces) => void;
}) {
  const { t } = useTranslation('workspace');
  const [newName, setNewName] = useState('');
  const choices = simulationSurfaceTargets(project, data.nodes);
  const surfaces = data.surfaces ?? {};
  const availableName = (name: string) => validName(name) && !Object.hasOwn(surfaces, name);
  return (
    <section data-workbench-anchor="surfaces" className="space-y-2">
      <h3 className="text-xs font-semibold">{t('simulationSurface.exports')}</h3>
      {choices.length === 0 && (
        <p className="text-xs text-muted-foreground">{t('simulationSurface.noTargets')}</p>
      )}
      <div className="flex gap-1">
        <Input
          aria-label={t('simulationSurface.newExport')}
          value={newName}
          onChange={(event) => setNewName(event.currentTarget.value)}
        />
        <Button
          size="xs"
          variant="outline"
          disabled={!choices.length || !availableName(newName)}
          onClick={() => {
            onChange({ ...surfaces, [newName]: choices[0]!.reference });
            setNewName('');
          }}
        >
          {t('simulationSurface.addExport')}
        </Button>
      </div>
      {Object.entries(surfaces).map(([name, reference]) => {
        const selected = surfaceReferenceKey(reference);
        return (
          <div key={name} className="space-y-1 rounded border p-2">
            <Input
              defaultValue={name}
              aria-label={t('simulationSurface.exportName', { name })}
              onBlur={(event) => {
                const next = event.currentTarget.value.trim();
                if (availableName(next)) {
                  const renamed = { ...surfaces, [next]: reference };
                  delete renamed[name];
                  onChange(renamed);
                } else event.currentTarget.value = name;
              }}
              onKeyDown={(event) => {
                if (event.key === 'Enter') event.currentTarget.blur();
              }}
            />
            <Select
              value={selected}
              items={[
                ...choices.map(({ reference, label }) => ({
                  value: surfaceReferenceKey(reference),
                  label,
                })),
                ...(!choices.some(({ reference }) => surfaceReferenceKey(reference) === selected)
                  ? [
                      {
                        value: selected,
                        label: reference.node + (reference.export ? ' · ' + reference.export : ''),
                      },
                    ]
                  : []),
              ]}
              onValueChange={(key) => {
                const choice = choices.find(
                  ({ reference }) => surfaceReferenceKey(reference) === key,
                );
                if (choice) onChange({ ...surfaces, [name]: choice.reference });
              }}
            >
              <SelectTrigger aria-label={t('simulationSurface.exportTarget', { name })}>
                <SelectValue />
              </SelectTrigger>
              <SelectContent>
                {!choices.some(({ reference }) => surfaceReferenceKey(reference) === selected) && (
                  <SelectItem value={selected} disabled>
                    {reference.node}
                    {reference.export && ' · ' + reference.export}
                  </SelectItem>
                )}
                {choices.map(({ reference, label }) => (
                  <SelectItem
                    key={surfaceReferenceKey(reference)}
                    value={surfaceReferenceKey(reference)}
                  >
                    {label}
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
            <Button
              size="xs"
              variant="ghost"
              onClick={() => {
                const next = { ...surfaces };
                delete next[name];
                onChange(next);
              }}
            >
              {t('simulationSurface.removeExport', { name })}
            </Button>
          </div>
        );
      })}
    </section>
  );
}
