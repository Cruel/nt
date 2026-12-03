import { useCommandStore } from '@/commands/command-store';
import { defaultProjectFieldCommand } from '@/commands/project-editing';
import type { CommandExecutionResult } from '@/commands/command-types';
import {
  registerSpeculativeGesture,
  registerSpeculativeQueue,
} from '@/commands/speculative-gesture';
import { toJsonValue } from '@/project/json-value';
import { buildJsonPointer } from '@/project/json-pointer';
import { useProjectStore } from '@/project/project-store';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import {
  spatialTransformSchema,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';
import type { z } from 'zod';

type Transform = z.infer<typeof spatialTransformSchema>;

function rejected(message: string): CommandExecutionResult {
  return { ok: false, projectChanged: false, diagnostics: [{ severity: 'error', message }] };
}

// Only a path through the Stage's own authored children is writable.
// Composition occurrence paths are intentionally not accepted here.
function directNodePath(
  nodes: StageNodeData[],
  ids: readonly string[],
): { path: string[]; node: StageNodeData } | null {
  if (!ids.length) return null;
  const index = nodes.findIndex((node) => node.id === ids[0]);
  if (index < 0) return null;
  if (ids.length === 1) return { path: [String(index)], node: nodes[index]! };
  const tail = directNodePath(nodes[index]!.children ?? [], ids.slice(1));
  return tail ? { path: [String(index), 'children', ...tail.path], node: tail.node } : null;
}

export interface StageViewportDrag {
  readonly stageId: string;
  readonly nodePath: readonly string[];
  readonly projectRevision: number;
  readonly workingRevision: number;
  cancel(): void;
  commit(transform: Transform): Promise<CommandExecutionResult>;
}

interface Baseline {
  instance: string;
  session: string;
  projectRevision: number;
  workingRevision: number;
}

interface ReleasedGesture {
  id: string;
  nodePath: readonly string[];
  transform: Transform;
  phase: 'queued' | 'submitted' | 'acknowledged';
  acknowledgedRevision?: number;
  resolve(result: CommandExecutionResult): void;
}

/** One lease's FIFO of effective releases. A native publication advances the
 * chain only through that command's own explicit publication callback. */
export class StageViewportTransactionQueue {
  private baseline: Baseline | null = null;
  private active: { cancel(): void; id: string } | null = null;
  private released: ReleasedGesture[] = [];
  private draining: Promise<void> | null = null;
  private publishing: ReleasedGesture | null = null;
  private submitted: ReleasedGesture | null = null;
  private disposed = false;
  private readonly unsubscribe: (() => void)[];

  constructor(
    readonly stageId: string,
    private readonly onChange: () => void = () => undefined,
    private readonly onClear: (reason?: string) => void = () => undefined,
  ) {
    this.unsubscribe = [
      useProjectStore.subscribe(() => this.checkContinuity()),
      useCommandStore.subscribe(() => this.checkContinuity()),
      registerSpeculativeQueue({
        saveUnitId: recordSaveUnitId('stages', stageId),
        pending: () =>
          this.draining !== null || this.released.some((entry) => entry.phase !== 'acknowledged'),
        flush: () => this.flush(),
        clear: (reason) => this.clear(reason),
      }),
    ];
  }

  private captureBaseline(): Baseline | null {
    const project = useProjectStore.getState();
    const state = useCommandStore.getState();
    if (
      !project.projectInstanceId ||
      !project.projectSessionId ||
      !project.admittedProject ||
      state.nativeWorkingRevision === null ||
      state.nativeProjectSessionId !== project.projectSessionId ||
      state.nativeProjectionRevision !== project.projectRevision ||
      (state.nativeMutationPending && !state.nativeWorkingSourceProbePending) ||
      state.nativeMutationFailure
    )
      return null;
    return {
      instance: project.projectInstanceId,
      session: project.projectSessionId,
      projectRevision: project.projectRevision,
      workingRevision: state.nativeWorkingRevision,
    };
  }

  private continuous(): boolean {
    const expected = this.baseline;
    if (!expected) return false;
    const project = useProjectStore.getState();
    const state = useCommandStore.getState();
    if (
      project.projectInstanceId !== expected.instance ||
      project.projectSessionId !== expected.session ||
      state.nativeProjectSessionId !== expected.session ||
      state.nativeMutationFailure
    )
      return false;
    // Publication is synchronous but spans the Project and Command stores.
    // Only this queue's own explicitly identified publication can do so.
    if (this.publishing && state.nativeMutationPending) return true;
    return (
      project.projectRevision === expected.projectRevision &&
      state.nativeProjectionRevision === expected.projectRevision &&
      state.nativeWorkingRevision === expected.workingRevision &&
      (!state.nativeMutationPending ||
        state.nativeWorkingSourceProbePending ||
        this.submitted !== null)
    );
  }

  private checkContinuity(): void {
    if (this.baseline && !this.continuous()) {
      this.clear('Stage viewport gestures were superseded by a Project change.');
      return;
    }
    if (this.publishing && !useCommandStore.getState().nativeMutationPending) {
      this.publishing = null;
      this.submitted = null;
    }
  }

  canBeginFromPreview(projectRevision: number | undefined): boolean {
    return this.baseline
      ? this.continuous()
      : projectRevision === useProjectStore.getState().projectRevision;
  }

  begin(nodePath: readonly string[], id: string, onCancel?: () => void): StageViewportDrag | null {
    if (this.disposed || this.active || this.released.some((entry) => entry.id === id)) return null;
    this.baseline ??= this.captureBaseline();
    if (!this.baseline || !this.continuous()) return null;
    const initial = this.baseline;
    const ids = [...nodePath];
    const stage = useProjectStore.getState().admittedProject?.stages[this.stageId];
    if (!stage || !directNodePath(stage.data.nodes, ids)) {
      this.resetIdleBaseline();
      return null;
    }
    const cancel = () => {
      if (this.active !== active) return;
      this.active = null;
      unregister?.();
      this.resetIdleBaseline();
      onCancel?.();
      this.onChange();
    };
    const unregister = registerSpeculativeGesture(cancel);
    if (!unregister) {
      this.resetIdleBaseline();
      return null;
    }
    const active = { cancel, id };
    this.active = active;
    return {
      stageId: this.stageId,
      nodePath: ids,
      projectRevision: initial.projectRevision,
      workingRevision: initial.workingRevision,
      cancel,
      commit: (transform) => {
        if (this.active !== active || !this.continuous()) {
          cancel();
          return Promise.resolve(rejected('Stage viewport drag was canceled or superseded.'));
        }
        const parsed = spatialTransformSchema.safeParse(transform);
        if (!parsed.success) {
          this.clear('Invalid Stage node transform.');
          return Promise.resolve(rejected('Invalid Stage node transform.'));
        }
        this.active = null;
        unregister();
        const result = new Promise<CommandExecutionResult>((resolve) => {
          this.released.push({
            id,
            nodePath: ids,
            transform: parsed.data,
            phase: 'queued',
            resolve,
          });
        });
        this.onChange();
        this.startDrain();
        return result;
      },
    };
  }

  private startDrain(): void {
    if (this.draining) return;
    this.draining = this.drain().finally(() => {
      this.draining = null;
      this.resetIdleBaseline();
      if (this.released.some((entry) => entry.phase === 'queued')) this.startDrain();
    });
  }

  private async drain(): Promise<void> {
    while (!this.disposed) {
      const entry = this.released.find((candidate) => candidate.phase === 'queued');
      if (!entry) return;
      let result: CommandExecutionResult;
      try {
        result = await useCommandStore.getState().executeCommandAsync(
          () => {
            if (!this.released.includes(entry) || !this.continuous())
              throw new Error('Stage viewport drag was superseded.');
            const record = useProjectStore.getState().admittedProject?.stages[this.stageId];
            const target = record && directNodePath(record.data.nodes, entry.nodePath);
            if (!target) throw new Error('Stage node is no longer writable.');
            entry.phase = 'submitted';
            this.submitted = entry;
            return defaultProjectFieldCommand(
              {
                path: buildJsonPointer([
                  'stages',
                  this.stageId,
                  'data',
                  'nodes',
                  ...target.path,
                  'transform',
                ]),
                saveUnitId: recordSaveUnitId('stages', this.stageId),
                label: 'Transform Stage node',
              },
              toJsonValue({ ...target.node.transform, ...entry.transform }),
            );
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
        result = rejected(error instanceof Error ? error.message : 'Stage transform rejected.');
      }
      this.publishing = null;
      this.submitted = null;
      entry.resolve(result);
      if (!this.released.includes(entry)) continue;
      if (!result.ok || !result.projectChanged || !this.continuous()) {
        this.clear(result.diagnostics[0]?.message ?? 'Stage viewport transform was not accepted.');
        return;
      }
      entry.phase = 'acknowledged';
      this.onChange();
    }
  }

  readout(nodePath: readonly string[]): Transform | null {
    const key = JSON.stringify(nodePath);
    let result: Transform = {};
    let found = false;
    for (const entry of this.released)
      if (JSON.stringify(entry.nodePath) === key) {
        result = { ...result, ...entry.transform };
        found = true;
      }
    return found ? result : null;
  }

  retiredOverlayIds(workingRevision: number): string[] {
    return this.released
      .filter(
        (entry) =>
          entry.acknowledgedRevision !== undefined && entry.acknowledgedRevision <= workingRevision,
      )
      .map((entry) => entry.id);
  }

  retireIds(ids: readonly string[]): void {
    if (this.disposed || !ids.length) return;
    const retired = new Set(ids);
    const previousLength = this.released.length;
    this.released = this.released.filter((entry) => !retired.has(entry.id));
    if (previousLength === this.released.length) return;
    this.resetIdleBaseline();
    this.onChange();
  }

  private resetIdleBaseline(): void {
    if (!this.active && !this.released.length && !this.draining) this.baseline = null;
  }

  async flush(): Promise<void> {
    while (this.draining) await this.draining;
  }

  clear(reason?: string): void {
    const hadGestures = this.active !== null || this.released.length > 0;
    this.active?.cancel();
    const dropped = this.released;
    this.released = [];
    this.baseline = null;
    for (const entry of dropped)
      if (entry.phase === 'queued')
        entry.resolve(rejected(reason ?? 'Stage viewport gesture canceled.'));
    if (hadGestures) {
      this.onClear(reason);
      this.onChange();
    }
  }

  dispose(): void {
    this.clear('Stage viewport lease ended.');
    this.disposed = true;
    for (const unsubscribe of this.unsubscribe) unsubscribe();
  }
}

/** Standalone command seam for a single non-viewport caller. */
export function beginStageViewportDrag(
  stageId: string,
  nodePath: readonly string[],
  onCancel?: () => void,
): StageViewportDrag | null {
  const queue = new StageViewportTransactionQueue(stageId);
  const drag = queue.begin(nodePath, crypto.randomUUID(), () => {
    onCancel?.();
    queue.dispose();
  });
  if (!drag) {
    queue.dispose();
    return null;
  }
  return {
    ...drag,
    async commit(transform) {
      try {
        return await drag.commit(transform);
      } finally {
        queue.dispose();
      }
    },
  };
}
