import { useTranslation } from 'react-i18next';
import { useState } from 'react';
import { nativeFieldJsonPatches } from '@/commands/native-field-json-patches';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import { Button } from '@/components/ui/button';
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { PROJECT_SETTINGS_SAVE_UNIT_ID } from '@/project/save-unit-registry';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  StageMountFields,
  StageReferenceSelect,
  StageSlotField,
  type StageMount,
} from '../stages/StageMountFields';
import { uniqueSpatialId } from '../stages/spatial-record-editing';

export function SessionStagesEditor({ project }: { project: AuthoringProject }) {
  const { t } = useTranslation('workspace');
  const [disabled, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const mounts = project.sessionStages ?? [];
  const change = async (next: StageMount[]) => {
    if (disabled) return false;
    const baseline = toJsonValue(mounts);
    const projectId = useProjectStore.getState().projectInstanceId;
    const value = toJsonValue(JSON.parse(JSON.stringify(next)));
    setBusy(true);
    setError(null);
    try {
      const result = await projectEdits.execute(() => {
        const latest = useProjectStore.getState();
        if (
          latest.projectInstanceId !== projectId ||
          !latest.admittedProject ||
          !jsonValuesEqual(toJsonValue(latest.admittedProject.sessionStages ?? []), baseline)
        )
          throw new Error(t('stageMount.changed'));
        if (latest.admittedProject.sessionStages !== undefined)
          return {
            type: 'project.applyPatch',
            label: t('stageMount.editSessionStages'),
            payload: nativeFieldJsonPatches(baseline, value, '/sessionStages'),
            originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
            persistencePolicy: 'manual-save' as const,
          };
        return defaultProjectFieldCommand(
          {
            path: '/sessionStages',
            saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
            label: t('stageMount.editSessionStages'),
          },
          value,
        );
      });
      if (!result.ok) setError(result.diagnostics[0]?.message ?? t('stageMount.changed'));
      return result.ok;
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
      return false;
    } finally {
      setBusy(false);
    }
  };
  const update = (slot: string, patch: Partial<StageMount>) =>
    change(mounts.map((mount) => (mount.slotId === slot ? { ...mount, ...patch } : mount)));
  const move = (index: number, offset: number) => {
    const target = index + offset;
    if (target < 0 || target >= mounts.length) return;
    const next = [...mounts];
    [next[index], next[target]] = [next[target]!, next[index]!];
    void change(next);
  };
  return (
    <Card data-workbench-anchor="projectSettings.sessionStages">
      <CardHeader>
        <CardTitle>{t('stageMount.sessionStages')}</CardTitle>
        <CardDescription>{t('stageMount.sessionDescription')}</CardDescription>
      </CardHeader>
      <CardContent className="space-y-3">
        {error && (
          <p role="alert" className="text-xs text-destructive">
            {error}
          </p>
        )}
        {mounts.map((mount, index) => (
          <section key={mount.slotId} className="space-y-2 rounded border p-2">
            <div className="flex items-center gap-1">
              <span className="flex-1 font-medium">{mount.slotId}</span>
              <Button
                size="xs"
                variant="outline"
                disabled={disabled || index === 0}
                aria-label={t('stageMount.moveUp', { slot: mount.slotId })}
                onClick={() => move(index, -1)}
              >
                ↑
              </Button>
              <Button
                size="xs"
                variant="outline"
                disabled={disabled || index === mounts.length - 1}
                aria-label={t('stageMount.moveDown', { slot: mount.slotId })}
                onClick={() => move(index, 1)}
              >
                ↓
              </Button>
              <Button
                size="xs"
                variant="ghost"
                disabled={disabled}
                aria-label={t('stageMount.remove', { slot: mount.slotId })}
                onClick={() => void change(mounts.filter((item) => item.slotId !== mount.slotId))}
              >
                ×
              </Button>
            </div>
            <StageSlotField
              scope={{
                saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
                pathParts: ['sessionStages', '@' + mount.slotId],
              }}
              value={mount.slotId}
              disabled={disabled}
              usedSlots={mounts.filter((item) => item !== mount).map((item) => item.slotId)}
              onValue={(slotId) => update(mount.slotId, { slotId })}
            />
            <StageReferenceSelect
              value={mount.stage}
              stages={project.stages}
              disabled={disabled}
              onValue={(stage) => update(mount.slotId, { stage })}
            />
            <StageMountFields
              scope={{
                saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
                pathParts: ['sessionStages', '@' + mount.slotId],
              }}
              value={mount}
              disabled={disabled}
              onValue={(patch) => update(mount.slotId, patch)}
            />
          </section>
        ))}
        <Button
          size="sm"
          variant="outline"
          disabled={disabled || !Object.keys(project.stages).length}
          onClick={() => {
            const id = Object.keys(project.stages)[0];
            if (!id) return;
            void change([
              ...mounts,
              {
                slotId: uniqueSpatialId(
                  'overlay',
                  mounts.map((mount) => mount.slotId),
                ),
                stage: { $ref: { collection: 'stages', id } },
              },
            ]);
          }}
        >
          {t('stageMount.add')}
        </Button>
      </CardContent>
    </Card>
  );
}
