import { useState } from 'react';
import { ArrowDown, ArrowUp, ExternalLink, Trash2 } from 'lucide-react';
import { Button } from '@/components/ui/button';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import { Input } from '@/components/ui/input';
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
import { structuralSaveUnitId } from '@/project/save-unit-registry';
import { jsonValuesEqual, toJsonValue } from '@/project/json-value';
import { buildDefaultRecordTab } from '@/workbench/editor-registry';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { uniqueSpatialId } from '../stages/spatial-record-editing';
import type { RoomData } from '../../../shared/project-schema/authoring-rooms';
import { resolveGameplayInstanceRecord } from '../../../shared/project-schema/authoring-archetypes';
import { parseRoomData } from '../../../shared/project-schema/authoring-rooms';
import { roomStageSlotId } from '../../../shared/project-schema/authoring-spatial';
import { RoomSlotClaims } from './RoomSlotClaims';

type Mount = NonNullable<RoomData['stages']>[number];

export function RoomStageMounts({
  roomId,
  data,
  selectedSlot,
  onSelectSlot,
  onEditInline,
}: {
  roomId: string;
  data: RoomData;
  selectedSlot: string | null;
  onSelectSlot: (slotId: string) => void;
  onEditInline?: (slotId: string) => void;
}) {
  const project = useProjectStore((state) => state.admittedProject);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const pending = useCommandStore((state) => state.nativeMutationPending);
  const [busy, setBusy] = useState(false);
  const [stageId, setStageId] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [extract, setExtract] = useState<{ slotId: string; stageId: string } | null>(null);
  const mounts = data.stages ?? [];
  const selectedMount = mounts.find((mount) => roomStageSlotId(mount) === selectedSlot);
  const stageItems = [
    { value: '__none__', label: 'Choose Stage' },
    ...Object.values(project?.stages ?? {}).map((stage) => ({
      value: stage.id,
      label: `${stage.label} (${stage.id})`,
    })),
  ];
  async function commit(next: Mount[], label: string) {
    if (busy || pending) return;
    const instance = useProjectStore.getState().projectInstanceId;
    const baseline = toJsonValue(data.stages);
    const after = { ...data, stages: next };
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
    const stage = useProjectStore.getState().admittedProject?.stages[stageId];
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
  async function extractStage() {
    if (!extract || busy || pending) return;
    const { slotId, stageId } = extract;
    const instance = useProjectStore.getState().projectInstanceId;
    setBusy(true);
    setError(null);
    try {
      const result = await projectEdits.execute(() => {
        if (useProjectStore.getState().projectInstanceId !== instance)
          throw new Error('Project changed before Stage extraction.');
        return {
          type: 'room.extractInlineStage',
          originSaveUnitId: structuralSaveUnitId('rooms'),
          persistencePolicy: 'auto-commit',
          payload: { roomId, slotId, stageId },
        };
      });
      if (!result.ok) setError(result.diagnostics[0]?.message ?? 'Stage extraction rejected.');
      else {
        setExtract(null);
        openStage(stageId);
      }
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      setBusy(false);
    }
  }
  return (
    <section data-workbench-anchor="room.stages" className="space-y-2">
      <EditorSectionHeading title="Stages" />
      <p className="text-xs text-muted-foreground">Ordered Stage stack, drawn bottom to top.</p>
      {data.stages !== undefined && (
        <p className="text-xs text-muted-foreground">
          The viewport previews the complete stack. Open a Stage to edit its nodes.
        </p>
      )}
      {mounts.map((mount, index) => {
        const slotId = roomStageSlotId(mount);
        const standaloneId = 'stage' in mount ? mount.stage.$ref.id : undefined;
        const stage = standaloneId ? project?.stages[standaloneId] : undefined;
        const space = 'inline' in mount ? mount.inline.space : stage?.data.space;
        return (
          <div
            key={slotId}
            className={`flex items-center gap-1 rounded-md border px-2 py-1 ${selectedSlot === slotId ? 'bg-accent' : ''}`}
          >
            <button
              type="button"
              className="min-w-0 flex-1 truncate text-left text-sm hover:underline"
              aria-label={`Select ${slotId} mount`}
              aria-pressed={selectedSlot === slotId}
              onClick={() => onSelectSlot(slotId)}
              onDoubleClick={() =>
                standaloneId ? openStage(standaloneId) : onEditInline?.(slotId)
              }
            >
              {stage?.label ?? standaloneId ?? 'Inline Stage'}{' '}
              <span className="text-xs text-muted-foreground">
                · {slotId} · {space ?? 'missing'}
              </span>
            </button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Open Stage for ${slotId} mount`}
              disabled={standaloneId ? !stage : !onEditInline}
              onClick={() => (standaloneId ? openStage(standaloneId) : onEditInline?.(slotId))}
            >
              <ExternalLink />
            </Button>
            {'inline' in mount && (
              <Button
                size="sm"
                variant="ghost"
                disabled={busy || pending}
                onClick={() =>
                  setExtract({
                    slotId,
                    stageId: uniqueSpatialId(
                      `${roomId}-${slotId}`,
                      Object.keys(project?.stages ?? {}),
                    ),
                  })
                }
              >
                Extract to Standalone Stage
              </Button>
            )}
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Move ${slotId} earlier`}
              disabled={busy || pending || index === 0}
              onClick={() => move(index, -1)}
            >
              <ArrowUp />
            </Button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Move ${slotId} later`}
              disabled={busy || pending || index === mounts.length - 1}
              onClick={() => move(index, 1)}
            >
              <ArrowDown />
            </Button>
            <Button
              size="icon-xs"
              variant="ghost"
              aria-label={`Remove ${slotId} mount`}
              disabled={busy || pending}
              onClick={() =>
                void commit(
                  mounts.filter((item) => roomStageSlotId(item) !== slotId),
                  'Remove Room Stage mount',
                )
              }
            >
              <Trash2 />
            </Button>
          </div>
        );
      })}
      {project && selectedMount && (
        <RoomSlotClaims
          key={selectedSlot}
          project={project}
          roomId={roomId}
          data={data}
          mount={selectedMount}
          disabled={busy || pending}
          commit={(mount, label) =>
            void commit(
              mounts.map((item) => (item === selectedMount ? mount : item)),
              label,
            )
          }
        />
      )}
      {data.stages !== undefined && !mounts.length && (
        <p className="text-xs text-muted-foreground">
          Empty explicit stack — no Room Stage is mounted.
        </p>
      )}
      <div className="flex flex-wrap items-center gap-2">
        <Button
          size="sm"
          variant="outline"
          disabled={busy || pending}
          onClick={() =>
            void commit(
              [
                ...mounts,
                {
                  inline: {
                    id: uniqueSpatialId('default', mounts.map(roomStageSlotId)),
                    space: 'canvas-2d',
                    nodes: [],
                  },
                },
              ],
              'Add Inline Stage',
            )
          }
        >
          Add Inline Stage
        </Button>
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
                  slotId: uniqueSpatialId(stageId, mounts.map(roomStageSlotId)),
                  stage: { $ref: { collection: 'stages', id: stageId } },
                },
              ],
              'Mount Room Stage',
            )
          }
        >
          Add Stage
        </Button>
      </div>
      {error && (
        <p role="alert" className="text-sm text-destructive">
          {error}
        </p>
      )}
      <Dialog
        open={extract !== null}
        onOpenChange={(open) => {
          if (!open && !busy) setExtract(null);
        }}
      >
        <DialogContent>
          <DialogHeader>
            <DialogTitle>Extract to Standalone Stage</DialogTitle>
            <DialogDescription>
              Create a standalone Stage and replace the inline definition with a mount in one saved
              transaction. Save any pending Room edits first.
            </DialogDescription>
          </DialogHeader>
          <Input
            aria-label="Standalone Stage ID"
            value={extract?.stageId ?? ''}
            disabled={busy || pending}
            onChange={(event) =>
              setExtract((current) =>
                current ? { ...current, stageId: event.target.value } : current,
              )
            }
          />
          {error && (
            <p role="alert" className="text-sm text-destructive">
              {error}
            </p>
          )}
          <DialogFooter>
            <Button variant="outline" disabled={busy} onClick={() => setExtract(null)}>
              Cancel
            </Button>
            <Button
              disabled={busy || pending || !extract?.stageId}
              onClick={() => void extractStage()}
            >
              Extract
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </section>
  );
}
