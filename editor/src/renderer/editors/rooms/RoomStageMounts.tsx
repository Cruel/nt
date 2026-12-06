import { useState } from 'react';
import { ArrowDown, ArrowUp, ExternalLink, Trash2 } from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { EditorSectionHeading } from '@/components/editor-section-heading';
import { projectEdits } from '@/commands/project-editing';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { buildDefaultRecordTab } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { uniqueSpatialId } from '../stages/spatial-record-editing';
import type { RoomData } from '../../../shared/project-schema/authoring-rooms';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { parseRoomData } from '../../../shared/project-schema/authoring-rooms';

type Mount = NonNullable<RoomData['stages']>[number];

export function RoomStageMounts({
  roomId,
  data,
  selectedSlot,
  onSelectSlot,
}: {
  roomId: string;
  data: RoomData;
  selectedSlot: string | null;
  onSelectSlot: (slotId: string) => void;
}) {
  const project = useProjectStore((state) => state.admittedProject);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const pending = useCommandStore((state) => state.nativeMutationPending);
  const [busy, setBusy] = useState(false);
  const [stageId, setStageId] = useState('');
  const [error, setError] = useState<string | null>(null);
  const mounts = data.stages ?? [];
  const stageItems = [
    { value: '__none__', label: 'Choose Stage' },
    ...Object.values(project?.stages ?? {}).map((stage) => ({
      value: stage.id,
      label: `${stage.label} (${stage.id})`,
    })),
  ];
  async function commit(next: Mount[] | undefined, label: string) {
    if (busy || pending) return;
    const instance = useProjectStore.getState().projectInstanceId;
    const baseline = toJsonValue(data.stages);
    const after = { ...data };
    if (next === undefined) delete after.stages;
    else after.stages = next;
    const intent = projectEdits.recordData({
      record: { collection: 'rooms', id: roomId },
      before: data,
      after,
      label,
    });
    if (!intent) return;
    setBusy(true);
    setError(null);
    try {
      const result = await projectEdits.execute(() => {
        const state = useProjectStore.getState();
        const currentProject = state.admittedProject;
        const room = currentProject?.rooms[roomId];
        const effective =
          currentProject && room && resolveGameplayInstanceRecord(currentProject, 'room', room);
        const current = effective && parseRoomData(effective.data);
        if (
          state.projectInstanceId !== instance ||
          !current ||
          !jsonValuesEqual(toJsonValue(current.stages), baseline)
        )
          throw new Error('Room Stage stack changed before this edit was applied.');
        return intent();
      });
      if (!result.ok) setError(result.diagnostics[0]?.message ?? 'Stage stack edit rejected.');
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      setBusy(false);
    }
  }
  function move(index: number, delta: number) {
    const next = [...mounts];
    const target = index + delta;
    if (target < 0 || target >= next.length) return;
    [next[index], next[target]] = [next[target]!, next[index]!];
    void commit(next, 'Reorder Room Stages');
  }
  function openStage(stageId: string) {
    const stage = project?.stages[stageId];
    if (!stage) return;
    const tab = buildDefaultRecordTab({
      id: `stages:${stage.id}`,
      type: 'stage',
      collection: 'stages',
      entityId: stage.id,
      label: stage.label,
    });
    if (tab) openTab(tab);
  }
  return (
    <section data-workbench-anchor="room.stages" className="space-y-2">
      <EditorSectionHeading title="Stages" />
      <p className="text-xs text-muted-foreground">
        {data.stages === undefined
          ? 'Traditional Room presentation. Adding a Stage replaces the implicit Canvas presentation without deleting the existing Room fields.'
          : 'Explicit Stage stack, drawn bottom to top. Traditional Room presentation fields are retained but not rendered.'}
      </p>
      {data.stages !== undefined && (
        <p className="text-xs text-muted-foreground">
          The viewport previews the complete stack. Open a Stage to edit its nodes.
        </p>
      )}
      {mounts.map((mount, index) => {
        const stage = project?.stages[mount.stage.$ref.id];
        return (
          <div
            key={mount.slotId}
            className={`flex items-center gap-1 rounded-md border px-2 py-1 ${selectedSlot === mount.slotId ? 'bg-accent' : ''}`}
          >
            <button
              type="button"
              className="min-w-0 flex-1 truncate text-left text-sm hover:underline"
              aria-label={`Select ${mount.slotId} mount`}
              aria-pressed={selectedSlot === mount.slotId}
              onClick={() => onSelectSlot(mount.slotId)}
              onDoubleClick={() => openStage(mount.stage.$ref.id)}
            >
              {stage?.label ?? mount.stage.$ref.id}{' '}
              <span className="text-xs text-muted-foreground">
                · {mount.slotId} · {stage?.data.space ?? 'missing'}
              </span>
            </button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Open Stage for ${mount.slotId} mount`}
              disabled={!stage}
              onClick={() => openStage(mount.stage.$ref.id)}
            >
              <ExternalLink />
            </Button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Move ${mount.slotId} earlier`}
              disabled={busy || pending || index === 0}
              onClick={() => move(index, -1)}
            >
              <ArrowUp />
            </Button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Move ${mount.slotId} later`}
              disabled={busy || pending || index === mounts.length - 1}
              onClick={() => move(index, 1)}
            >
              <ArrowDown />
            </Button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Remove ${mount.slotId} mount`}
              disabled={busy || pending}
              onClick={() =>
                void commit(
                  mounts.filter((item) => item.slotId !== mount.slotId),
                  'Remove Room Stage mount',
                )
              }
            >
              <Trash2 />
            </Button>
          </div>
        );
      })}
      {data.stages !== undefined && !mounts.length && (
        <p className="text-xs text-muted-foreground">
          Empty explicit stack — no Room Stage is mounted.
        </p>
      )}
      <div className="flex flex-wrap items-center gap-2">
        <Select
          items={stageItems}
          value={stageId || '__none__'}
          onValueChange={(value) => setStageId(String(value))}
        >
          <SelectTrigger aria-label="Stage to mount">
            <SelectValue />
          </SelectTrigger>
          <SelectContent>
            {stageItems.map((item) => (
              <SelectItem key={item.value} value={item.value}>
                {item.label}
              </SelectItem>
            ))}
          </SelectContent>
        </Select>
        <Button
          size="sm"
          variant="outline"
          disabled={busy || pending || !project?.stages[stageId]}
          onClick={() =>
            void commit(
              [
                ...mounts,
                {
                  slotId: uniqueSpatialId(
                    stageId,
                    mounts.map((mount) => mount.slotId),
                  ),
                  stage: { $ref: { collection: 'stages', id: stageId } },
                },
              ],
              'Mount Room Stage',
            )
          }
        >
          Add Stage
        </Button>
        {data.stages !== undefined && (
          <Button
            size="sm"
            variant="ghost"
            disabled={busy || pending}
            onClick={() => void commit(undefined, 'Restore traditional Room presentation')}
          >
            Use traditional Room
          </Button>
        )}
      </div>
      {error && (
        <p role="alert" className="text-sm text-destructive">
          {error}
        </p>
      )}
    </section>
  );
}
