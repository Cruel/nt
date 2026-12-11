import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import { AuthoredMemberNumber } from '@/commands/authored-record-fields';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { buildJsonPointer } from '@/project/json-pointer';
import { selectPendingInput, usePendingInputStore } from '@/workbench/pending-input-store';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  testAudioFilterSchema,
  testDesiredAudioSchema,
  testSeenTargetSchema,
  type TestStepData,
  type TestExpectationData,
} from '../../../shared/project-schema/authoring-tests';
import { layoutPersistableValueSchema } from '../../../shared/project-schema/authoring-layouts';
import { parseSceneData } from '../../../shared/project-schema/authoring-scenes';
import { parseDialogueData } from '../../../shared/project-schema/authoring-dialogues';
import type { TFunction } from 'i18next';
import type { z } from 'zod';

type SeenTarget = z.infer<typeof testSeenTargetSchema>;
type Seed = NonNullable<TestStepData['setProfileState']>;

export function clearPlayerLoopDrafts(owner: string, path: string) {
  usePendingInputStore.getState().clearPendingInputsByPrefix(owner, path);
}

export function expectationDraftPath(testId: string, family: string, expectationId: string) {
  return buildJsonPointer(['tests', testId, 'data', family, '@' + expectationId]);
}

export function seenTargetOptions(
  project: AuthoringProject,
  t?: TFunction<'workspace'>,
): { label: string; target: SeenTarget }[] {
  const tr = (key: string, values: Record<string, string>, fallback: string) =>
    t ? t(key, values) : fallback;
  const result: { label: string; target: SeenTarget }[] = [];
  for (const [recordId, record] of Object.entries(project.dialogues)) {
    const data = parseDialogueData(record.data);
    if (!data) continue;
    for (const block of data.blocks) {
      if (block.type !== 'sequence') continue;
      for (const segment of block.segments) {
        if (segment.type !== 'line' || segment.seenTracking === 'never') continue;
        result.push({
          label: tr(
            'tests.playerLoop.targetDialogueLine',
            { recordId, itemId: segment.id },
            `Dialogue ${recordId} / ${segment.id}`,
          ),
          target: { kind: 'dialogue-line', recordId, itemId: segment.id },
        });
        if (segment.seenKey)
          result.push({
            label: tr(
              'tests.playerLoop.targetDialogueLineKey',
              { recordId, seenKey: segment.seenKey },
              `Dialogue ${recordId} / key: ${segment.seenKey}`,
            ),
            target: { kind: 'dialogue-line', recordId, seenKey: segment.seenKey },
          });
      }
    }
    for (const edge of data.edges) {
      if (edge.kind !== 'choice' || edge.seenTracking === 'never') continue;
      result.push({
        label: tr(
          'tests.playerLoop.targetDialogueChoice',
          { recordId, itemId: edge.id },
          `Dialogue choice ${recordId} / ${edge.id}`,
        ),
        target: { kind: 'dialogue-choice', recordId, itemId: edge.id },
      });
      if (edge.seenKey)
        result.push({
          label: tr(
            'tests.playerLoop.targetDialogueChoiceKey',
            { recordId, seenKey: edge.seenKey },
            `Dialogue choice ${recordId} / key: ${edge.seenKey}`,
          ),
          target: { kind: 'dialogue-choice', recordId, seenKey: edge.seenKey },
        });
    }
  }
  for (const [recordId, record] of Object.entries(project.scenes)) {
    const data = parseSceneData(record.data);
    if (!data) continue;
    for (const event of data.events) {
      if (event.type === 'comment' || !event.enabled) continue;
      if (event.type === 'show-text' && event.seenTracking !== 'never') {
        result.push({
          label: tr(
            'tests.playerLoop.targetSceneText',
            { recordId, itemId: event.id },
            `Scene Text ${recordId} / ${event.id}`,
          ),
          target: { kind: 'scene-text', recordId, itemId: event.id },
        });
        if (event.seenKey)
          result.push({
            label: tr(
              'tests.playerLoop.targetSceneTextKey',
              { recordId, seenKey: event.seenKey },
              `Scene Text ${recordId} / key: ${event.seenKey}`,
            ),
            target: { kind: 'scene-text', recordId, seenKey: event.seenKey },
          });
      }
      if (event.type === 'choice') {
        for (const option of event.options) {
          if (option.seenTracking === 'never') continue;
          result.push({
            label: tr(
              'tests.playerLoop.targetSceneChoice',
              { recordId, stepId: event.id, optionId: option.id },
              `Scene choice ${recordId} / ${event.id} / ${option.id}`,
            ),
            target: { kind: 'scene-choice', recordId, stepId: event.id, optionId: option.id },
          });
          if (option.seenKey)
            result.push({
              label: tr(
                'tests.playerLoop.targetSceneChoiceKey',
                { recordId, seenKey: option.seenKey },
                `Scene choice ${recordId} / key: ${option.seenKey}`,
              ),
              target: { kind: 'scene-choice', recordId, seenKey: option.seenKey },
            });
        }
      }
    }
  }
  return [...new Map(result.map((item) => [JSON.stringify(item.target), item])).values()];
}

function SeenTargetPicker({
  project,
  value,
  label,
  onChange,
}: {
  project: AuthoringProject;
  value?: SeenTarget;
  label: string;
  onChange: (value: SeenTarget) => void;
}) {
  const { t } = useTranslation('workspace');
  const options = seenTargetOptions(project, t);
  const current = value ? JSON.stringify(value) : '';
  return (
    <Label>
      {label}
      <select
        className="w-full rounded border bg-background p-1"
        value={current}
        onChange={(event) => {
          const selected = options.find(
            (option) => JSON.stringify(option.target) === event.target.value,
          );
          if (selected) onChange(selected.target);
        }}
      >
        <option value="" disabled>
          {t('tests.playerLoop.chooseTrackedContent')}
        </option>
        {current && !options.some((option) => JSON.stringify(option.target) === current) && (
          <option value={current}>
            {t('tests.playerLoop.missingTargetOption', { target: current })}
          </option>
        )}
        {options.map((option) => (
          <option key={JSON.stringify(option.target)} value={JSON.stringify(option.target)}>
            {option.label}
          </option>
        ))}
      </select>
    </Label>
  );
}

function JsonValueField<T>({
  owner,
  path,
  label,
  value,
  parse,
  onChange,
}: {
  owner: string;
  path: string;
  label: string;
  value: T;
  parse: (raw: unknown) => T;
  onChange: (value: T) => void;
}) {
  const { t } = useTranslation('workspace');
  const pending = usePendingInputStore((state) => selectPendingInput(state, owner, path));
  const [editing, setEditing] = useState<string | null>(null);
  return (
    <Label>
      {label}
      <Input
        value={editing ?? pending?.value ?? JSON.stringify(value)}
        aria-invalid={Boolean(pending)}
        onChange={(event) => {
          const raw = event.target.value;
          setEditing(raw);
          try {
            const next = parse(JSON.parse(raw));
            usePendingInputStore.getState().clearPendingInput(owner, path);
            onChange(next);
          } catch {
            usePendingInputStore.getState().setPendingInput(owner, path, { value: raw });
          }
        }}
        onBlur={() => setEditing(null)}
      />
      {pending && (
        <span className="text-xs text-destructive">{t('tests.playerLoop.invalidJson')}</span>
      )}
    </Label>
  );
}

export function ProfileSeedFields({
  project,
  value,
  onChange,
  recovery,
}: {
  project: AuthoringProject;
  value: Seed;
  onChange: (value: Seed) => void;
  recovery: { owner: string; path: string };
}) {
  const { t } = useTranslation('workspace');
  return (
    <div className="space-y-2">
      <Label>
        {t('tests.playerLoop.seedUnlock')}
        <select
          className="w-full rounded border bg-background p-1"
          value=""
          onChange={(event) => {
            if (event.target.value)
              onChange({ ...value, unlocks: [...(value.unlocks ?? []), event.target.value] });
          }}
        >
          <option value="">{t('tests.playerLoop.addUnlock')}</option>
          {Object.keys(project.unlocks ?? {})
            .filter((id) => !value.unlocks?.includes(id))
            .map((id) => (
              <option key={id}>{id}</option>
            ))}
        </select>
      </Label>
      {(value.unlocks ?? []).map((id, index) => (
        <Button
          key={index}
          size="sm"
          variant="outline"
          onClick={() =>
            onChange({ ...value, unlocks: value.unlocks?.filter((_, i) => i !== index) })
          }
        >
          {t('tests.playerLoop.removeUnlock', { id })}
        </Button>
      ))}
      <Label>
        {t('tests.playerLoop.seedProperty')}
        <select
          className="w-full rounded border bg-background p-1"
          value=""
          onChange={(event) => {
            const id = event.target.value;
            const shape = project.profileProperties?.[id];
            if (shape)
              onChange({
                ...value,
                properties: { ...value.properties, [id]: shape.defaultValue ?? null },
              });
          }}
        >
          <option value="">{t('tests.playerLoop.addProperty')}</option>
          {Object.keys(project.profileProperties ?? {})
            .filter((id) => !Object.hasOwn(value.properties ?? {}, id))
            .map((id) => (
              <option key={id}>{id}</option>
            ))}
        </select>
      </Label>
      {Object.entries(value.properties ?? {}).map(([id, property]) => {
        const path = recovery.path + '/properties/' + id;
        return (
          <div key={id} className="space-y-1">
            <JsonValueField
              owner={recovery.owner}
              path={path}
              label={t('tests.playerLoop.seedPropertyJson', { id })}
              value={property}
              parse={(raw) => layoutPersistableValueSchema.parse(raw)}
              onChange={(next) =>
                onChange({ ...value, properties: { ...value.properties, [id]: next } })
              }
            />
            <Button
              size="sm"
              variant="outline"
              onClick={() => {
                usePendingInputStore.getState().clearPendingInput(recovery.owner, path);
                onChange({
                  ...value,
                  properties: Object.fromEntries(
                    Object.entries(value.properties ?? {}).filter(([key]) => key !== id),
                  ),
                });
              }}
            >
              {t('tests.playerLoop.removeProperty', { id })}
            </Button>
          </div>
        );
      })}
      <SeenTargetPicker
        project={project}
        label={t('tests.playerLoop.seedSeenTarget')}
        onChange={(target) => {
          if (!(value.seen ?? []).some((item) => JSON.stringify(item) === JSON.stringify(target)))
            onChange({ ...value, seen: [...(value.seen ?? []), target] });
        }}
      />
      {(value.seen ?? []).map((target, index) => (
        <div className="flex gap-2 items-center" key={index}>
          <span className="text-xs break-all">{JSON.stringify(target)}</span>
          <Button
            size="sm"
            variant="outline"
            onClick={() => onChange({ ...value, seen: value.seen?.filter((_, i) => i !== index) })}
          >
            {t('tests.playerLoop.removeSeenTarget', { index: index + 1 })}
          </Button>
        </div>
      ))}
    </div>
  );
}

export function PlayerLoopStepFields({
  project,
  testId,
  step,
  onChange,
}: {
  project: AuthoringProject;
  testId: string;
  step: TestStepData;
  onChange: (patch: Partial<TestStepData>) => void;
}) {
  const { t } = useTranslation('workspace');
  const owner = recordSaveUnitId('tests', testId);
  const path = buildJsonPointer(['tests', testId, 'data', 'steps', '@' + step.id]);
  if (step.input === 'rollback' || step.input === 'rollforward') {
    const key = step.input;
    const value = step[key] ?? { steps: 1, clamp: false };
    return (
      <div className="space-y-2">
        <Label>
          {t('tests.playerLoop.traversalSteps')}
          <AuthoredMemberNumber
            collection="tests"
            recordId={testId}
            family="steps"
            memberId={step.id}
            field={key + '/steps'}
            label={t('tests.playerLoop.traversalSteps')}
            mode="integer"
            min={1}
            value={value.steps}
            onChange={(steps) => onChange({ [key]: { ...value, steps } })}
          />
        </Label>
        <label className="flex items-center gap-2">
          <Switch
            checked={value.clamp}
            onCheckedChange={(clamp) => onChange({ [key]: { ...value, clamp } })}
          />
          {t('tests.playerLoop.clampHistory')}
        </label>
      </div>
    );
  }
  if (step.input === 'set-profile-state')
    return (
      <ProfileSeedFields
        project={project}
        value={step.setProfileState ?? {}}
        onChange={(setProfileState) => onChange({ setProfileState })}
        recovery={{ owner, path: path + '/setProfileState' }}
      />
    );
  if (step.input === 'set-text-locale') {
    const value = step.setTextLocale?.locale ?? project.localization.defaultLocale;
    const locales = Object.entries(project.localization.locales)
      .filter(([, entry]) => entry.supported)
      .map(([locale]) => locale)
      .sort();
    return (
      <Label>
        {t('tests.playerLoop.textLocale')}
        <select
          className="w-full rounded border bg-background p-1"
          value={value}
          onChange={(event) => onChange({ setTextLocale: { locale: event.target.value } })}
        >
          {!locales.includes(value) && (
            <option value={value}>
              {t('tests.playerLoop.undeclaredLocale', { locale: value })}
            </option>
          )}
          {locales.map((locale) => (
            <option key={locale}>{locale}</option>
          ))}
        </select>
      </Label>
    );
  }
  if (step.input === 'set-voice-locale') {
    const value = step.setVoiceLocale?.locale ?? null;
    const locales = [
      ...new Set([
        ...Object.keys(project.localization.locales),
        ...(project.localization.audioLocales ?? []),
      ]),
    ].sort();
    return (
      <Label>
        {t('tests.playerLoop.voiceLocale')}
        <select
          className="w-full rounded border bg-background p-1"
          value={value ?? ''}
          onChange={(event) => onChange({ setVoiceLocale: { locale: event.target.value || null } })}
        >
          <option value="">{t('tests.playerLoop.followTextLocale')}</option>
          {value && !locales.includes(value) && (
            <option value={value}>
              {t('tests.playerLoop.undeclaredLocale', { locale: value })}
            </option>
          )}
          {locales.map((locale) => (
            <option key={locale}>{locale}</option>
          ))}
        </select>
      </Label>
    );
  }
  return null;
}

export function PlayerLoopExpectationFields({
  project,
  testId,
  family,
  value,
  onChange,
}: {
  project: AuthoringProject;
  testId: string;
  family: string;
  value: TestExpectationData;
  onChange: (patch: Partial<TestExpectationData>) => void;
}) {
  const { t } = useTranslation('workspace');
  const owner = recordSaveUnitId('tests', testId);
  const path = expectationDraftPath(testId, family, value.id);
  if (value.type === 'expect-audio-filter')
    return (
      <JsonValueField
        owner={owner}
        path={path + '/audioFilter'}
        label={t('tests.playerLoop.audioFilterExpectation')}
        value={value.audioFilter}
        parse={(raw) => testAudioFilterSchema.parse(raw)}
        onChange={(audioFilter) => onChange({ audioFilter })}
      />
    );
  if (value.type === 'expect-desired-audio')
    return (
      <JsonValueField
        owner={owner}
        path={path + '/desiredAudio'}
        label={t('tests.playerLoop.desiredAudioExpectation')}
        value={value.desiredAudio}
        parse={(raw) => testDesiredAudioSchema.parse(raw)}
        onChange={(desiredAudio) => onChange({ desiredAudio })}
      />
    );
  if (value.type === 'expect-rollback-available')
    return (
      <div className="space-y-2">
        {(['canRollback', 'canRollforward'] as const).map((key) => (
          <label key={key} className="flex items-center gap-2">
            <Switch
              checked={value.rollbackAvailable[key]}
              onCheckedChange={(checked) =>
                onChange({ rollbackAvailable: { ...value.rollbackAvailable, [key]: checked } })
              }
            />
            {key === 'canRollback'
              ? t('tests.playerLoop.canRollback')
              : t('tests.playerLoop.canRollforward')}
          </label>
        ))}
        {(['rollbackDepth', 'rollforwardDepth'] as const).map((key) => (
          <div key={key}>
            <label className="flex items-center gap-2">
              <Switch
                checked={value.rollbackAvailable[key] !== undefined}
                onCheckedChange={(checked) => {
                  if (!checked) clearPlayerLoopDrafts(owner, path + '/' + key);
                  onChange({
                    rollbackAvailable: {
                      ...value.rollbackAvailable,
                      [key]: checked ? 0 : undefined,
                    },
                  });
                }}
              />
              {key === 'rollbackDepth'
                ? t('tests.playerLoop.checkRollbackDepth')
                : t('tests.playerLoop.checkRollforwardDepth')}
            </label>
            {value.rollbackAvailable[key] !== undefined && (
              <AuthoredMemberNumber
                collection="tests"
                recordId={testId}
                family={family}
                memberId={value.id}
                field={key}
                label={
                  key === 'rollbackDepth'
                    ? t('tests.playerLoop.expectedRollbackDepth')
                    : t('tests.playerLoop.expectedRollforwardDepth')
                }
                mode="integer"
                min={0}
                value={value.rollbackAvailable[key]!}
                onChange={(depth) =>
                  onChange({ rollbackAvailable: { ...value.rollbackAvailable, [key]: depth } })
                }
              />
            )}
          </div>
        ))}
      </div>
    );
  if (value.type === 'expect-profile-unlocked')
    return (
      <div className="space-y-2">
        <Label>
          {t('tests.playerLoop.expectedUnlockId')}
          <select
            className="w-full rounded border bg-background p-1"
            value={value.profileUnlocked.id}
            onChange={(event) =>
              onChange({ profileUnlocked: { ...value.profileUnlocked, id: event.target.value } })
            }
          >
            {!Object.hasOwn(project.unlocks ?? {}, value.profileUnlocked.id) && (
              <option>{value.profileUnlocked.id}</option>
            )}
            {Object.keys(project.unlocks ?? {}).map((id) => (
              <option key={id}>{id}</option>
            ))}
          </select>
        </Label>
        <label className="flex items-center gap-2">
          <Switch
            checked={value.profileUnlocked.unlocked}
            onCheckedChange={(unlocked) =>
              onChange({ profileUnlocked: { ...value.profileUnlocked, unlocked } })
            }
          />
          {t('tests.playerLoop.unlocked')}
        </label>
      </div>
    );
  if (value.type === 'expect-profile-property')
    return (
      <div className="space-y-2">
        <Label>
          {t('tests.playerLoop.expectedPropertyId')}
          <select
            className="w-full rounded border bg-background p-1"
            value={value.profileProperty.id}
            onChange={(event) => {
              clearPlayerLoopDrafts(owner, path + '/profileProperty/value');
              onChange({
                profileProperty: {
                  id: event.target.value,
                  value: project.profileProperties?.[event.target.value]?.defaultValue ?? null,
                },
              });
            }}
          >
            {!Object.hasOwn(project.profileProperties ?? {}, value.profileProperty.id) && (
              <option>{value.profileProperty.id}</option>
            )}
            {Object.keys(project.profileProperties ?? {}).map((id) => (
              <option key={id}>{id}</option>
            ))}
          </select>
        </Label>
        <JsonValueField
          owner={owner}
          path={path + '/profileProperty/value'}
          label={t('tests.playerLoop.expectedPropertyValue')}
          value={value.profileProperty.value}
          parse={(raw) => layoutPersistableValueSchema.parse(raw)}
          onChange={(next) =>
            onChange({ profileProperty: { ...value.profileProperty, value: next } })
          }
        />
      </div>
    );
  if (value.type === 'expect-seen')
    return (
      <div className="space-y-2">
        <SeenTargetPicker
          project={project}
          label={t('tests.playerLoop.expectedSeenTarget')}
          value={value.seenContent.target}
          onChange={(target) => onChange({ seenContent: { ...value.seenContent, target } })}
        />
        <label className="flex items-center gap-2">
          <Switch
            checked={value.seenContent.seen}
            onCheckedChange={(seen) => onChange({ seenContent: { ...value.seenContent, seen } })}
          />
          {t('tests.playerLoop.seen')}
        </label>
      </div>
    );
  return null;
}

export function playerLoopStepPayload(
  step: TestStepData,
  input: TestStepData['input'],
): Partial<TestStepData> {
  return {
    rollback: input === 'rollback' ? (step.rollback ?? { steps: 1, clamp: false }) : undefined,
    rollforward:
      input === 'rollforward' ? (step.rollforward ?? { steps: 1, clamp: false }) : undefined,
    setProfileState: input === 'set-profile-state' ? (step.setProfileState ?? {}) : undefined,
    setVoiceLocale:
      input === 'set-voice-locale' ? (step.setVoiceLocale ?? { locale: null }) : undefined,
    setTextLocale:
      input === 'set-text-locale' ? (step.setTextLocale ?? { locale: 'en' }) : undefined,
  };
}
