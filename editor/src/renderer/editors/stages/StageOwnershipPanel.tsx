import { useTranslation } from 'react-i18next';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import { buildJsonPointer } from '@/project/json-pointer';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { useProjectStore } from '@/project/project-store';
import { buildRoomDetailTabForRecord } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import type { StageData } from '../../../shared/project-schema/authoring-spatial';

export function StageOwnershipPanel({
  stageId,
  disabled,
  onError,
}: {
  stageId: string;
  disabled: boolean;
  onError: (message: string | null) => void;
}) {
  const { t } = useTranslation('workspace');
  const project = useProjectStore((state) => state.admittedProject);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const stage = project?.stages[stageId];
  if (!stage) return null;
  const rooms = Object.values(project?.rooms ?? {})
    .filter((room) =>
      room.data.stages?.some((mount) => 'stage' in mount && mount.stage.$ref.id === stageId),
    )
    .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));
  const continuity = stage.data.continuity ?? 'room-local';
  function setContinuity(value: NonNullable<StageData['continuity']>) {
    const initial = useProjectStore.getState();
    void projectEdits
      .execute(() => {
        const latest = useProjectStore.getState();
        const record = latest.admittedProject?.stages[stageId];
        if (
          initial.projectInstanceId !== latest.projectInstanceId ||
          !record ||
          (record.data.continuity ?? 'room-local') !== continuity
        )
          throw new Error(t('stageOwnership.changed'));
        return defaultProjectFieldCommand(
          {
            path: buildJsonPointer(['stages', stageId, 'data', 'continuity']),
            saveUnitId: recordSaveUnitId('stages', stageId),
            label: t('stageOwnership.editContinuity'),
          },
          value,
        );
      })
      .then((result) =>
        onError(
          result.ok ? null : (result.diagnostics[0]?.message ?? t('stageOwnership.rejected')),
        ),
      )
      .catch((reason: unknown) =>
        onError(reason instanceof Error ? reason.message : String(reason)),
      );
  }
  return (
    <section className="mb-3 space-y-2 border-b pb-3">
      <label className="flex items-center justify-between gap-2">
        {t('stageOwnership.continuity')}
        <select
          className="min-w-0 rounded bg-background px-1 py-1"
          value={continuity}
          disabled={disabled}
          onChange={(event) =>
            setContinuity(event.currentTarget.value as NonNullable<StageData['continuity']>)
          }
        >
          <option value="room-local">{t('stageOwnership.roomLocal')}</option>
          <option value="continuous">{t('stageOwnership.continuous')}</option>
        </select>
      </label>
      <h3 className="font-medium">{t('stageOwnership.rooms')}</h3>
      {rooms.length === 0 && <p className="text-muted-foreground">{t('stageOwnership.noRooms')}</p>}
      {rooms.map((room) => (
        <button
          key={room.id}
          type="button"
          className="block w-full truncate text-left text-primary hover:underline"
          onClick={() => openTab(buildRoomDetailTabForRecord(room.id, room.label))}
        >
          {room.label}
        </button>
      ))}
    </section>
  );
}
