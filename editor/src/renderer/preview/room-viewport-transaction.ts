import { useCommandStore } from '@/commands/command-store';
import type { CommandExecutionResult } from '@/commands/command-types';
import {
  registerSpeculativeGesture,
  registerSpeculativeQueue,
} from '@/commands/speculative-gesture';
import { useProjectStore } from '@/project/project-store';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import { resolveGameplayInstanceRecord } from '../../shared/project-schema/authoring-archetypes';
import { parseRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  isRoomViewportGeometryIntent,
  isRoomViewportSelection,
  type RoomViewportGeometryIntent,
  type RoomViewportTarget,
} from '../../shared/preview-protocol';

const movable = new Set(['placement', 'anchor', 'prop', 'cast', 'interactable', 'environment']);
const rejected = (message: string): CommandExecutionResult => ({
  ok: false,
  projectChanged: false,
  diagnostics: [{ severity: 'error', message }],
});

interface Baseline {
  instance: string;
  session: string;
  projectRevision: number;
  workingRevision: number;
}

interface RoomGesture {
  id: string;
  selection: RoomViewportTarget[];
  unregister(): void;
  cancel(): void;
}

interface ReleasedRoomGesture {
  id: string;
  selection: RoomViewportTarget[];
  intent: RoomViewportGeometryIntent;
  phase: 'queued' | 'submitted' | 'acknowledged';
  acknowledgedRevision?: number;
  resolve(result: CommandExecutionResult): void;
}

/** Lease-scoped FIFO. Like Stage Edit, only the native publication callback
 * for this queue's own command can advance its revision baseline. */
export class RoomViewportTransaction {
  private active: RoomGesture | null = null;
  private baseline: Baseline | null = null;
  private released: ReleasedRoomGesture[] = [];
  private draining: Promise<void> | null = null;
  private submitted: ReleasedRoomGesture | null = null;
  private publishing: ReleasedRoomGesture | null = null;
  private disposed = false;
  private readonly unregister: (() => void)[];

  constructor(
    readonly roomId: string,
    private readonly onCancel: (id?: string) => void,
  ) {
    this.unregister = [
      useProjectStore.subscribe(() => this.check()),
      useCommandStore.subscribe(() => this.check()),
      registerSpeculativeQueue({
        saveUnitId: recordSaveUnitId('rooms', roomId),
        pending: () =>
          this.draining !== null || this.released.some((entry) => entry.phase !== 'acknowledged'),
        flush: async () => {
          while (this.draining) await this.draining;
        },
        clear: () => this.clear(),
      }),
    ];
  }

  private room() {
    const project = useProjectStore.getState().admittedProject;
    const record = project?.rooms[this.roomId];
    return project && record
      ? parseRoomData(resolveGameplayInstanceRecord(project, 'room', record)?.data)
      : null;
  }

  private continuous() {
    const baseline = this.baseline;
    if (!baseline) return false;
    const project = useProjectStore.getState();
    const commands = useCommandStore.getState();
    if (
      project.projectInstanceId !== baseline.instance ||
      project.projectSessionId !== baseline.session ||
      commands.nativeProjectSessionId !== baseline.session ||
      commands.nativeMutationFailure
    )
      return false;
    if (this.publishing && commands.nativeMutationPending) return true;
    return (
      project.projectRevision === baseline.projectRevision &&
      commands.nativeProjectionRevision === baseline.projectRevision &&
      commands.nativeWorkingRevision === baseline.workingRevision &&
      (!commands.nativeMutationPending ||
        commands.nativeWorkingSourceProbePending ||
        this.submitted !== null)
    );
  }

  private check() {
    if (this.baseline && !this.continuous()) {
      this.clear();
      return;
    }
    if (this.publishing && !useCommandStore.getState().nativeMutationPending) {
      this.publishing = null;
      this.submitted = null;
    }
  }

  begin(id: string, selection: RoomViewportTarget[], projectRevision: number | undefined): boolean {
    const project = useProjectStore.getState();
    const commands = useCommandStore.getState();
    const room = this.room();
    if (
      this.active ||
      this.released.some((entry) => entry.id === id) ||
      this.disposed ||
      !id ||
      !project.projectInstanceId ||
      !project.projectSessionId ||
      !room ||
      room.stages !== undefined ||
      (this.baseline ? !this.continuous() : project.projectRevision !== projectRevision) ||
      commands.nativeWorkingRevision === null ||
      commands.nativeProjectSessionId !== project.projectSessionId ||
      commands.nativeProjectionRevision !== project.projectRevision ||
      commands.nativeMutationFailure ||
      (commands.nativeMutationPending &&
        !commands.nativeWorkingSourceProbePending &&
        !this.submitted) ||
      !isRoomViewportSelection(selection) ||
      !selection.length ||
      selection.some((item) => !movable.has(item.kind))
    )
      return false;
    const ids = {
      placement: room.placements,
      anchor: room.anchors,
      prop: room.props,
      cast: room.cast,
      interactable: room.interactables,
      environment: room.environments,
    };
    if (
      selection.some(
        (item) => !ids[item.kind as keyof typeof ids].some((record) => record.id === item.id),
      )
    )
      return false;
    const cancel = () => {
      if (this.active !== gesture) return;
      this.active = null;
      gesture.unregister();
      this.resetIdle();
      this.onCancel(id);
    };
    const unregister = registerSpeculativeGesture(cancel);
    if (!unregister) return false;
    const gesture: RoomGesture = {
      id,
      selection: selection.map((item) => ({ ...item })),
      unregister,
      cancel,
    };
    this.baseline ??= {
      instance: project.projectInstanceId,
      session: project.projectSessionId,
      projectRevision: project.projectRevision,
      workingRevision: commands.nativeWorkingRevision,
    };
    this.active = gesture;
    return true;
  }

  cancel(id: string) {
    if (this.active?.id === id) this.active.cancel();
  }

  isActive(id: string) {
    return this.active?.id === id;
  }

  release(id: string, intent: RoomViewportGeometryIntent): Promise<CommandExecutionResult> {
    const gesture = this.active;
    if (
      !gesture ||
      gesture.id !== id ||
      this.disposed ||
      !this.continuous() ||
      !isRoomViewportGeometryIntent(intent) ||
      (intent.kind === 'resize' &&
        (gesture.selection.length !== 1 || gesture.selection[0]?.kind === 'cast'))
    ) {
      if (gesture?.id === id) gesture.cancel();
      return Promise.resolve(rejected('Room viewport gesture is invalid or superseded.'));
    }
    this.active = null;
    gesture.unregister();
    const result = new Promise<CommandExecutionResult>((resolve) => {
      this.released.push({ id, selection: gesture.selection, intent, phase: 'queued', resolve });
    });
    this.startDrain();
    return result;
  }

  private startDrain() {
    if (this.draining) return;
    this.draining = this.drain().finally(() => {
      this.draining = null;
      this.resetIdle();
      if (this.released.some((entry) => entry.phase === 'queued')) this.startDrain();
    });
  }

  private async drain() {
    while (!this.disposed) {
      const entry = this.released.find((candidate) => candidate.phase === 'queued');
      if (!entry) return;
      let result: CommandExecutionResult;
      try {
        result = await useCommandStore.getState().executeCommandAsync(
          () => {
            if (!this.released.includes(entry) || !this.continuous())
              throw new Error('Room viewport gesture was superseded before dispatch.');
            const room = this.room();
            if (!room || room.stages !== undefined)
              throw new Error('Room geometry is no longer owned by the implicit Canvas.');
            const common = {
              originSaveUnitId: recordSaveUnitId('rooms', this.roomId),
              persistencePolicy: 'manual-save' as const,
            };
            entry.phase = 'submitted';
            this.submitted = entry;
            const { intent, selection } = entry;
            return intent.kind === 'translate'
              ? {
                  ...common,
                  type: 'room.translateSelection',
                  payload: { roomId: this.roomId, selection, delta: intent.delta },
                }
              : {
                  ...common,
                  type: 'room.resizeSelection',
                  payload: { roomId: this.roomId, selection: selection[0], bounds: intent.bounds },
                };
          },
          {
            onPublishing: (workingRevision, projectRevision) => {
              if (!this.baseline || !this.released.includes(entry)) return;
              this.publishing = entry;
              entry.acknowledgedRevision = workingRevision;
              this.baseline = { ...this.baseline, projectRevision, workingRevision };
            },
          },
        );
      } catch (error) {
        result = rejected(error instanceof Error ? error.message : String(error));
      }
      this.publishing = null;
      this.submitted = null;
      entry.resolve(result);
      if (!this.released.includes(entry)) continue;
      if (!result.ok || !result.projectChanged || !this.continuous()) {
        this.clear();
        return;
      }
      entry.phase = 'acknowledged';
    }
  }

  canBeginFromPreview(projectRevision: number | undefined) {
    return this.baseline
      ? this.continuous()
      : projectRevision === useProjectStore.getState().projectRevision;
  }

  retiredOverlayIds(workingRevision: number) {
    return this.released
      .filter(
        (entry) =>
          entry.acknowledgedRevision !== undefined && entry.acknowledgedRevision <= workingRevision,
      )
      .map((entry) => entry.id);
  }

  retireIds(ids: readonly string[]) {
    this.released = this.released.filter((entry) => !ids.includes(entry.id));
    this.resetIdle();
  }

  private resetIdle() {
    if (!this.active && !this.released.length && !this.draining) this.baseline = null;
  }

  clear() {
    const hadGestures = Boolean(this.active || this.released.length);
    this.active?.cancel();
    const dropped = this.released;
    this.released = [];
    this.baseline = null;
    for (const entry of dropped)
      if (entry.phase === 'queued') entry.resolve(rejected('Room viewport gesture canceled.'));
    if (hadGestures) this.onCancel();
  }

  dispose() {
    if (this.disposed) return;
    this.disposed = true;
    this.clear();
    this.unregister.forEach((unregister) => unregister());
  }
}
