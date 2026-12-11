import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { optionalProjectFieldCommand } from '@/commands/optional-project-field';
import { ProjectFieldError, useProjectField } from '@/commands/use-project-field';
import { Button } from '@/components/ui/button';
import { Card, CardContent, CardHeader, CardTitle } from '@/components/ui/card';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import { PROJECT_SETTINGS_SAVE_UNIT_ID } from '@/project/save-unit-registry';
import { toJsonValue } from '@/project/json-value';
import {
  isValidEntityId,
  isValidLayoutContractId,
} from '../../../shared/project-schema/authoring-common';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { desktopKeys, gamepadKeys } from '../../../shared/project-schema/runtime-user-settings';
import { StateShapeFields, defaultStateShape, clearShapePending } from '../StateShapeFields';
import type { LayoutStateShapeData } from '../../../shared/project-schema/authoring-layouts';

type Unlock = NonNullable<AuthoringProject['unlocks']>[string];
type Bindings = NonNullable<AuthoringProject['inputActions']>[string];

function NewDeclaration({
  idLabel,
  addLabel,
  ids,
  validId = isValidEntityId,
  onAdd,
}: {
  idLabel: string;
  addLabel: string;
  ids: readonly string[];
  validId?: (id: string) => boolean;
  onAdd: (id: string) => void;
}) {
  const [id, setId] = useState('');
  const valid = validId(id) && !ids.includes(id);
  return (
    <div className="flex items-end gap-2">
      <Label className="flex-1">
        {idLabel}
        <Input value={id} onChange={(event) => setId(event.target.value)} />
      </Label>
      <Button
        type="button"
        disabled={!valid}
        onClick={() => {
          onAdd(id);
          setId('');
        }}
      >
        {addLabel}
      </Button>
    </div>
  );
}

function useSettingsMap<T extends object>(tabId: string, path: string, value: T, label: string) {
  const field = useProjectField({
    tabId,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path,
    value: toJsonValue(value),
    label,
    buildCommand: (value) =>
      optionalProjectFieldCommand(PROJECT_SETTINGS_SAVE_UNIT_ID, path, label, value),
  });
  return {
    field,
    value: field.value as T,
    change(next: T) {
      field.change(JSON.parse(JSON.stringify(next)));
      field.endSession();
    },
  };
}

function without<T>(record: Record<string, T>, id: string): Record<string, T> {
  return Object.fromEntries(Object.entries(record).filter(([key]) => key !== id));
}

export function PlayerProfileSettingsEditor({
  project,
  tabId,
}: {
  project: AuthoringProject;
  tabId: string;
}) {
  const { t } = useTranslation('workspace');
  const profiles = useSettingsMap(
    tabId,
    '/profiles',
    project.profiles ?? { allowMultiple: true },
    t('projectSettings.profiles.updatePolicyCommand'),
  );
  const unlocks = useSettingsMap(
    tabId,
    '/unlocks',
    project.unlocks ?? {},
    t('projectSettings.profiles.editUnlocksCommand'),
  );
  const properties = useSettingsMap(
    tabId,
    '/profileProperties',
    project.profileProperties ?? {},
    t('projectSettings.profiles.editPropertiesCommand'),
  );
  const messageKeys = Object.values(project.localization.messages)
    .flatMap((message) => (message.kind === 'named' ? [message.key] : []))
    .sort();
  const categories: Unlock['kind'][] = ['cg', 'music', 'ending', 'achievement', 'custom'];
  const updateUnlock = (id: string, patch: Partial<Unlock>) =>
    unlocks.change({ ...unlocks.value, [id]: { ...unlocks.value[id]!, ...patch } });

  return (
    <div className="space-y-4" data-workbench-anchor="projectSettings.profiles">
      <Card>
        <CardHeader>
          <CardTitle>{t('projectSettings.profiles.title')}</CardTitle>
        </CardHeader>
        <CardContent>
          <label className="flex items-center gap-2">
            <Switch
              checked={profiles.value.allowMultiple}
              onCheckedChange={(allowMultiple) => profiles.change({ allowMultiple })}
            />
            {t('projectSettings.profiles.allowMultiple')}
          </label>
          <ProjectFieldError field={profiles.field} />
        </CardContent>
      </Card>
      <Card data-workbench-anchor="projectSettings.unlocks">
        <CardHeader>
          <CardTitle>{t('projectSettings.profiles.unlocksTitle')}</CardTitle>
        </CardHeader>
        <CardContent className="space-y-3">
          <NewDeclaration
            idLabel={t('projectSettings.profiles.unlockIdLabel')}
            addLabel={t('projectSettings.profiles.addUnlock')}
            ids={Object.keys(unlocks.value)}
            onAdd={(id) => unlocks.change({ ...unlocks.value, [id]: { kind: 'custom' } })}
          />
          {Object.entries(unlocks.value).map(([id, unlock]) => (
            <section key={id} className="space-y-2 rounded border p-2">
              <div className="flex items-center justify-between">
                <span className="font-medium">{id}</span>
                <Button
                  variant="outline"
                  size="sm"
                  onClick={() => unlocks.change(without(unlocks.value, id))}
                >
                  {t('projectSettings.profiles.removeEntry', { id })}
                </Button>
              </div>
              <Label>
                {t('projectSettings.profiles.category')}
                <select
                  className="w-full rounded border bg-background p-1"
                  value={unlock.kind}
                  onChange={(event) =>
                    updateUnlock(id, { kind: event.target.value as Unlock['kind'] })
                  }
                >
                  {categories.map((kind) => (
                    <option key={kind}>{kind}</option>
                  ))}
                </select>
              </Label>
              {(['title', 'description'] as const).map((key) => (
                <Label key={key}>
                  {key === 'title'
                    ? t('projectSettings.profiles.titleMessage')
                    : t('projectSettings.profiles.descriptionMessage')}
                  <select
                    className="w-full rounded border bg-background p-1"
                    value={unlock[key]?.$message ?? ''}
                    onChange={(event) =>
                      updateUnlock(id, {
                        [key]: event.target.value ? { $message: event.target.value } : undefined,
                      })
                    }
                  >
                    <option value="">{t('projectSettings.profiles.none')}</option>
                    {unlock[key] && !messageKeys.includes(unlock[key].$message) && (
                      <option value={unlock[key].$message}>
                        {t('projectSettings.profiles.missingOption', { id: unlock[key].$message })}
                      </option>
                    )}
                    {messageKeys.map((message) => (
                      <option key={message}>{message}</option>
                    ))}
                  </select>
                </Label>
              ))}
              <Label>
                {t('projectSettings.profiles.asset')}
                <select
                  className="w-full rounded border bg-background p-1"
                  value={unlock.asset?.$ref.id ?? ''}
                  onChange={(event) =>
                    updateUnlock(id, {
                      asset: event.target.value
                        ? { $ref: { collection: 'assets', id: event.target.value } }
                        : undefined,
                    })
                  }
                >
                  <option value="">{t('projectSettings.profiles.none')}</option>
                  {unlock.asset && !project.assets[unlock.asset.$ref.id] && (
                    <option value={unlock.asset.$ref.id}>
                      {t('projectSettings.profiles.missingOption', { id: unlock.asset.$ref.id })}
                    </option>
                  )}
                  {Object.entries(project.assets).map(([assetId, asset]) => (
                    <option key={assetId} value={assetId}>
                      {asset.label || assetId}
                    </option>
                  ))}
                </select>
              </Label>
            </section>
          ))}
          <ProjectFieldError field={unlocks.field} />
        </CardContent>
      </Card>
      <Card data-workbench-anchor="projectSettings.profileProperties">
        <CardHeader>
          <CardTitle>{t('projectSettings.profiles.propertiesTitle')}</CardTitle>
        </CardHeader>
        <CardContent className="space-y-3">
          <NewDeclaration
            idLabel={t('projectSettings.profiles.propertyIdLabel')}
            addLabel={t('projectSettings.profiles.addProperty')}
            ids={Object.keys(properties.value)}
            onAdd={(id) =>
              properties.change({ ...properties.value, [id]: defaultStateShape('boolean', true) })
            }
          />
          {Object.entries(properties.value).map(([id, shape]) => (
            <section key={id} className="space-y-2 rounded border p-2">
              <div className="flex items-center justify-between">
                <span className="font-medium">{id}</span>
                <Button
                  variant="outline"
                  size="sm"
                  onClick={() => {
                    clearShapePending(`/profileProperties/${id}`);
                    properties.change(without(properties.value, id));
                  }}
                >
                  {t('projectSettings.profiles.removeEntry', { id })}
                </Button>
              </div>
              <StateShapeFields
                path={`/profileProperties/${id}`}
                value={shape}
                requireDefault
                onChange={(next: LayoutStateShapeData) =>
                  properties.change({ ...properties.value, [id]: next })
                }
              />
            </section>
          ))}
          <ProjectFieldError field={properties.field} />
        </CardContent>
      </Card>
    </div>
  );
}

const keyboardKeys = desktopKeys.filter((key) => key !== 'f10' && !key.startsWith('wheel_'));

export function InputActionSettingsEditor({
  project,
  tabId,
}: {
  project: AuthoringProject;
  tabId: string;
}) {
  const { t } = useTranslation('workspace');
  const actions = useSettingsMap(
    tabId,
    '/inputActions',
    project.inputActions ?? {},
    t('projectSettings.inputActions.editCommand'),
  );
  const update = (id: string, device: keyof Bindings, slot: number, key: string) => {
    const bindings = actions.value[id]!;
    const keys = [...(bindings[device] ?? [])];
    if (key) keys[slot] = key;
    else keys.splice(slot, 1);
    actions.change({ ...actions.value, [id]: { ...bindings, [device]: keys } });
  };
  return (
    <Card data-workbench-anchor="projectSettings.inputActions">
      <CardHeader>
        <CardTitle>{t('projectSettings.inputActions.title')}</CardTitle>
      </CardHeader>
      <CardContent className="space-y-3">
        <NewDeclaration
          idLabel={t('projectSettings.inputActions.actionIdLabel')}
          addLabel={t('projectSettings.inputActions.addAction')}
          ids={Object.keys(actions.value)}
          validId={isValidLayoutContractId}
          onAdd={(id) => actions.change({ ...actions.value, [id]: {} })}
        />
        {Object.entries(actions.value).map(([id, bindings]) => (
          <section key={id} className="space-y-2 rounded border p-2">
            <div className="flex items-center justify-between">
              <span className="font-medium">{id}</span>
              <Button
                variant="outline"
                size="sm"
                onClick={() => actions.change(without(actions.value, id))}
              >
                {t('projectSettings.inputActions.removeEntry', { id })}
              </Button>
            </div>
            {(['keyboard', 'gamepad'] as const).map((device) => (
              <div key={device} className="grid grid-cols-2 gap-2">
                {[0, 1].map((slot) => (
                  <Label key={slot}>
                    {device === 'keyboard'
                      ? t('projectSettings.inputActions.keyboardBinding', { slot: slot + 1 })
                      : t('projectSettings.inputActions.gamepadBinding', { slot: slot + 1 })}
                    <select
                      className="w-full rounded border bg-background p-1"
                      value={bindings[device]?.[slot] ?? ''}
                      disabled={slot === 1 && !bindings[device]?.[0]}
                      onChange={(event) => update(id, device, slot, event.target.value)}
                    >
                      <option value="">{t('projectSettings.inputActions.none')}</option>
                      {(device === 'keyboard' ? keyboardKeys : gamepadKeys).map((key) => (
                        <option
                          key={key}
                          disabled={bindings[device]?.[1 - slot] === key}
                          value={key}
                        >
                          {key}
                        </option>
                      ))}
                    </select>
                  </Label>
                ))}
              </div>
            ))}
          </section>
        ))}
        <ProjectFieldError field={actions.field} />
      </CardContent>
    </Card>
  );
}

export function DialogueMetadataSettingsEditor({
  project,
  tabId,
}: {
  project: AuthoringProject;
  tabId: string;
}) {
  const { t } = useTranslation('workspace');
  const path = '/settings/dialogueLineMetaShape';
  const label = t('projectSettings.dialogueMetadata.editCommand');
  const field = useProjectField({
    tabId,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path,
    label,
    value: toJsonValue(project.settings.dialogueLineMetaShape ?? null),
    buildCommand: (value) =>
      optionalProjectFieldCommand(PROJECT_SETTINGS_SAVE_UNIT_ID, path, label, value),
  });
  const shape = field.value as LayoutStateShapeData | null;
  const change = (next: LayoutStateShapeData | null) => {
    field.change(toJsonValue(next));
    field.endSession();
  };
  return (
    <Card data-workbench-anchor="projectSettings.dialogueLineMetaShape">
      <CardHeader>
        <CardTitle>{t('projectSettings.dialogueMetadata.title')}</CardTitle>
      </CardHeader>
      <CardContent className="space-y-2">
        <label className="flex items-center gap-2">
          <Switch
            checked={shape !== null}
            onCheckedChange={(enabled) => {
              if (!enabled) clearShapePending(path);
              change(enabled ? defaultStateShape('object') : null);
            }}
          />
          {t('projectSettings.dialogueMetadata.declareSwitch')}
        </label>
        {shape && <StateShapeFields path={path} value={shape} fixedObject onChange={change} />}
        <ProjectFieldError field={field} />
      </CardContent>
    </Card>
  );
}
