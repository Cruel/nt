import { useCommandStore } from '@/commands/command-store';
import { defaultProjectFieldCommand } from '@/commands/project-editing';
import type { CommandExecutionResult } from '@/commands/command-types';
import {
  registerSpeculativeGesture,
  registerSpeculativeQueue,
} from '@/commands/speculative-gesture';
import { toJsonValue } from '@/project/json-value';
import { buildJsonPointer, hasJsonAtPointer } from '@/project/json-pointer';
import type { JsonPatchOperation } from '@/project/json-patch';
import type { ViewportBounds, ViewportGestureIntent } from '../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import { recordSaveUnitId } from '@/project/save-unit-registry';
import {
  spatialTransformSchema,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';
import type { z } from 'zod';

type Transform = z.infer<typeof spatialTransformSchema>;
type Gesture = Transform | ViewportGestureIntent;
type GestureKind = 'transform' | 'group' | 'bounds';
type NodeEdit =
  | { nodePath: readonly string[]; transform: Transform }
  | { nodePath: readonly string[]; bounds: ViewportBounds };

function selectedRoots(paths: readonly (readonly string[])[]) {
  return paths.filter(
    (path) =>
      !paths.some(
        (other) => other.length < path.length && other.every((id, index) => path[index] === id),
      ),
  );
}

function parseEdits(
  gesture: Gesture,
  kind: GestureKind,
  paths: readonly (readonly string[])[],
): NodeEdit[] | null {
  if (kind === 'bounds') {
    if (!('kind' in gesture) || gesture.kind !== 'bounds') return null;
    const bounds = gesture.bounds;
    if (
      ![bounds.x, bounds.y, bounds.width, bounds.height].every(Number.isFinite) ||
      bounds.width <= 0 ||
      bounds.height <= 0
    )
      return null;
    return [{ nodePath: paths[0]!, bounds: { ...bounds } }];
  }
  if (kind === 'group') {
    if (!('kind' in gesture) || gesture.kind !== 'group') return null;
    const roots = new Set(selectedRoots(paths).map((path) => JSON.stringify(path)));
    if (gesture.transforms.length !== roots.size) return null;
    const edits: NodeEdit[] = [];
    for (const entry of gesture.transforms) {
      if (!roots.delete(JSON.stringify(entry.nodePath))) return null;
      const parsed = spatialTransformSchema.safeParse(entry.transform);
      if (!parsed.success || !parsed.data.position || Object.keys(parsed.data).length !== 1)
        return null;
      edits.push({ nodePath: [...entry.nodePath], transform: parsed.data });
    }
    return edits;
  }
  if ('kind' in gesture) return null;
  const parsed = spatialTransformSchema.safeParse(gesture);
  return parsed.success ? [{ nodePath: paths[0]!, transform: parsed.data }] : null;
}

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
  commit(gesture: Gesture): Promise<CommandExecutionResult>;
}

interface Baseline {
  instance: string;
  session: string;
  projectRevision: number;
  workingRevision: number;
}

interface ReleasedGesture {
  id: string;
  nodePaths: readonly (readonly string[])[];
  edits: NodeEdit[];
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

  begin(
    nodePath: readonly string[],
    id: string,
    onCancel?: () => void,
    kind: GestureKind = 'transform',
    selectedPaths: readonly (readonly string[])[] = [nodePath],
  ): StageViewportDrag | null {
    if (this.disposed || this.active || this.released.some((entry) => entry.id === id)) return null;
    this.baseline ??= this.captureBaseline();
    if (!this.baseline || !this.continuous()) return null;
    const initial = this.baseline;
    const ids = [...nodePath];
    const paths = selectedPaths.map((path) => [...path]);
    const stage = useProjectStore.getState().admittedProject?.stages[this.stageId];
    if (
      !stage ||
      !paths.length ||
      (kind === 'group' ? paths.length < 2 : paths.length !== 1) ||
      new Set(paths.map((path) => JSON.stringify(path))).size !== paths.length ||
      !paths.some((path) => JSON.stringify(path) === JSON.stringify(ids)) ||
      paths.some((path) => !directNodePath(stage.data.nodes, path)) ||
      (kind !== 'transform' && stage.data.space !== 'canvas-2d') ||
      (kind === 'bounds' && !directNodePath(stage.data.nodes, ids)?.node.bounds)
    ) {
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
      commit: (gesture) => {
        if (this.active !== active || !this.continuous()) {
          cancel();
          return Promise.resolve(rejected('Stage viewport drag was canceled or superseded.'));
        }
        const edits = parseEdits(gesture, kind, paths);
        if (!edits) {
          this.clear('Invalid Stage viewport gesture.');
          return Promise.resolve(rejected('Invalid Stage viewport gesture.'));
        }
        this.active = null;
        unregister();
        const result = new Promise<CommandExecutionResult>((resolve) => {
          this.released.push({
            id,
            nodePaths: paths,
            edits,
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
            if (!record || entry.nodePaths.some((path) => !directNodePath(record.data.nodes, path)))
              throw new Error('Stage node is no longer writable.');
            const document = useProjectStore.getState().document;
            if (!document) throw new Error('No Project is open.');
            const saveUnitId = recordSaveUnitId('stages', this.stageId);
            const patches: JsonPatchOperation[] = entry.edits.map((edit) => {
              const target = directNodePath(record.data.nodes, edit.nodePath)!;
              const bounds = 'bounds' in edit;
              if (bounds && (record.data.space !== 'canvas-2d' || !target.node.bounds))
                throw new Error('Stage node bounds are no longer writable.');
              const path = buildJsonPointer([
                'stages',
                this.stageId,
                'data',
                'nodes',
                ...target.path,
                bounds ? 'bounds' : 'transform',
              ]);
              return {
                op: hasJsonAtPointer(document, path) ? 'replace' : 'add',
                path,
                value: toJsonValue(
                  bounds ? edit.bounds : { ...target.node.transform, ...edit.transform },
                ),
              };
            });
            entry.phase = 'submitted';
            this.submitted = entry;
            if (entry.nodePaths.length > 1)
              return {
                type: 'project.applyPatch',
                label: 'Transform Stage nodes',
                payload: patches,
                originSaveUnitId: saveUnitId,
                persistencePolicy: 'manual-save',
              };
            const patch = patches[0]!;
            if (patch.op !== 'add' && patch.op !== 'replace')
              throw new Error('Invalid viewport patch.');
            return defaultProjectFieldCommand(
              {
                path: patch.path,
                saveUnitId,
                label: 'bounds' in entry.edits[0]! ? 'Resize Stage node' : 'Transform Stage node',
              },
              patch.value,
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
      for (const edit of entry.edits)
        if ('transform' in edit && JSON.stringify(edit.nodePath) === key) {
          result = { ...result, ...edit.transform };
          found = true;
        }
    return found ? result : null;
  }

  boundsReadout(nodePath: readonly string[]): ViewportBounds | null {
    const key = JSON.stringify(nodePath);
    for (const entry of [...this.released].reverse())
      for (const edit of entry.edits)
        if ('bounds' in edit && JSON.stringify(edit.nodePath) === key) return edit.bounds;
    return null;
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
