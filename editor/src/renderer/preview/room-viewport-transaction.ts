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

interface RoomGesture {
  id: string;
  instance: string;
  session: string;
  projectRevision: number;
  workingRevision: number;
  selection: RoomViewportTarget[];
  unregister(): void;
  cancel(): void;
}

/** The first native Room release path is intentionally single-flight.
 * A native sample cannot commit twice or be rebased onto an unrelated
 * Room revision. The same Save/Undo barriers as Stage gestures own its
 * active lock and released-command flush. */
export class RoomViewportTransaction {
  private active: RoomGesture | null = null;
  private released: Promise<CommandExecutionResult> | null = null;
  private epoch = 0;
  private disposed = false;
  private readonly unregister: (() => void)[];

  constructor(
    readonly roomId: string,
    private readonly onCancel: () => void,
  ) {
    this.unregister = [
      useProjectStore.subscribe(() => this.check()),
      useCommandStore.subscribe(() => this.check()),
      registerSpeculativeQueue({
        saveUnitId: recordSaveUnitId('rooms', roomId),
        pending: () => this.released !== null,
        flush: async () => {
          await this.released;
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

  private continuous(gesture: RoomGesture) {
    const project = useProjectStore.getState();
    const commands = useCommandStore.getState();
    return (
      project.projectInstanceId === gesture.instance &&
      project.projectSessionId === gesture.session &&
      project.projectRevision === gesture.projectRevision &&
      commands.nativeProjectSessionId === gesture.session &&
      commands.nativeProjectionRevision === gesture.projectRevision &&
      commands.nativeWorkingRevision === gesture.workingRevision &&
      !commands.nativeMutationFailure
    );
  }

  private check() {
    if (
      this.active &&
      (!this.continuous(this.active) ||
        (useCommandStore.getState().nativeMutationPending &&
          !useCommandStore.getState().nativeWorkingSourceProbePending))
    )
      this.active.cancel();
  }

  begin(id: string, selection: RoomViewportTarget[], projectRevision: number): boolean {
    const project = useProjectStore.getState();
    const commands = useCommandStore.getState();
    const room = this.room();
    if (
      this.active ||
      this.released ||
      this.disposed ||
      !id ||
      !project.projectInstanceId ||
      !project.projectSessionId ||
      !room ||
      room.stages !== undefined ||
      project.projectRevision !== projectRevision ||
      commands.nativeWorkingRevision === null ||
      commands.nativeProjectSessionId !== project.projectSessionId ||
      commands.nativeProjectionRevision !== projectRevision ||
      commands.nativeMutationFailure ||
      (commands.nativeMutationPending && !commands.nativeWorkingSourceProbePending) ||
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
      this.onCancel();
    };
    const unregister = registerSpeculativeGesture(cancel);
    if (!unregister) return false;
    const gesture: RoomGesture = {
      id,
      instance: project.projectInstanceId,
      session: project.projectSessionId,
      projectRevision,
      workingRevision: commands.nativeWorkingRevision,
      selection: selection.map((item) => ({ ...item })),
      unregister,
      cancel,
    };
    this.active = gesture;
    return true;
  }

  cancel(id: string) {
    if (this.active?.id === id) this.active.cancel();
  }

  release(id: string, intent: RoomViewportGeometryIntent): Promise<CommandExecutionResult> {
    const gesture = this.active;
    if (
      !gesture ||
      gesture.id !== id ||
      this.disposed ||
      !this.continuous(gesture) ||
      !isRoomViewportGeometryIntent(intent) ||
      (intent.kind === 'resize' &&
        (gesture.selection.length !== 1 || gesture.selection[0]?.kind === 'cast'))
    ) {
      if (gesture?.id === id) gesture.cancel();
      return Promise.resolve(rejected('Room viewport gesture is invalid or superseded.'));
    }
    this.active = null;
    gesture.unregister();
    const epoch = this.epoch;
    // Resolve inside the native command queue, after field flush and prior
    // acknowledgments. Never reapply a gesture against a changed baseline.
    const release = useCommandStore
      .getState()
      .executeCommandAsync(() => {
        if (this.disposed || this.epoch !== epoch || !this.continuous(gesture))
          throw new Error('Room viewport gesture was superseded before dispatch.');
        const room = this.room();
        if (!room || room.stages !== undefined)
          throw new Error('Room geometry is no longer owned by the implicit Canvas.');
        const common = {
          originSaveUnitId: recordSaveUnitId('rooms', this.roomId),
          persistencePolicy: 'manual-save' as const,
        };
        return intent.kind === 'translate'
          ? {
              ...common,
              type: 'room.translateSelection',
              payload: {
                roomId: this.roomId,
                selection: gesture.selection,
                delta: intent.delta,
              },
            }
          : {
              ...common,
              type: 'room.resizeSelection',
              payload: {
                roomId: this.roomId,
                selection: gesture.selection[0],
                bounds: intent.bounds,
              },
            };
      })
      .then((result) => {
        if (!result.ok || !result.projectChanged) this.onCancel();
        return result;
      })
      .catch((error: unknown) => {
        this.onCancel();
        return rejected(error instanceof Error ? error.message : String(error));
      })
      .finally(() => {
        this.released = null;
        if (this.disposed) this.unregister.forEach((unregister) => unregister());
      });
    this.released = release;
    return release;
  }

  clear() {
    if (this.active) this.active.cancel();
    // A queued release must not dispatch after invalidation. If already
    // submitted, the command's native acknowledgment is still authoritative.
    ++this.epoch;
    if (this.released) this.onCancel();
  }

  dispose() {
    if (this.disposed) return;
    this.disposed = true;
    this.clear();
    if (!this.released) this.unregister.forEach((unregister) => unregister());
  }
}
