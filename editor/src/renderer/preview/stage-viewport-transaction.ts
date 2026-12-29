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
import {
  isViewportTransform,
  isViewportAttachmentGeometry,
  isViewportStageParameters,
  viewportGroupTransformTool,
  type ViewportBounds,
  type ViewportAttachmentGeometry,
  type ViewportGestureIntent,
  type ViewportStageParameters,
} from '../../shared/preview-protocol';
import { resolveMountedInputHandle, type InputHandleField } from './composition-viewport-handles';
import { useProjectStore } from '@/project/project-store';
import { spatialEditOwner, spatialEditSaveUnit } from '@/project/spatial-edit-owner';
import {
  spatialTransformSchema,
  type StageNodeData,
} from '../../shared/project-schema/authoring-spatial';
import type { z } from 'zod';
import { captureRecording } from '@/editors/stages/motion-record';
import { resolveModelOccurrenceEditor } from '@/editors/stages/model-occurrence-editing';

type Transform = z.infer<typeof spatialTransformSchema>;
type Gesture = Transform | ViewportGestureIntent;
type GestureKind =
  | 'transform'
  | 'group'
  | 'bounds'
  | 'attachment'
  | 'model-node'
  | 'stage-parameter';
type NodeEdit =
  | { nodePath: readonly string[]; transform: Transform }
  | { nodePath: readonly string[]; modelKey: string; modelTransform: Transform }
  | { nodePath: readonly string[]; bounds: ViewportBounds }
  | { nodePath: readonly string[]; attachment: ViewportAttachmentGeometry }
  | { nodePath: readonly string[]; stageParameters: ViewportStageParameters };

/** Apply speculative Stage Parameter edits to a StageNodeData copy for live Inspector sync
 * and atomic CommandBus commit validation. Returns null if any parameter is incompatible. */
export function applyStageParameterOverlay(
  node: StageNodeData,
  parameters: ViewportStageParameters,
): {
  field: 'compositing' | 'deformation';
  compositing?: StageNodeData['compositing'];
  deformation?: StageNodeData['deformation'];
} | null {
  const entries = Object.entries(parameters);
  if (!entries.length) return null;
  let field: 'compositing' | 'deformation' | null = null;
  const compositing = node.compositing
    ? {
        ...node.compositing,
        mask: node.compositing.mask ? { ...node.compositing.mask } : undefined,
      }
    : undefined;
  let deformation = node.deformation
    ? ({ ...node.deformation } as StageNodeData['deformation'])
    : undefined;
  for (const [path, value] of entries) {
    if (Object.hasOwn(node.bindings ?? {}, path)) return null;
    if (path.startsWith('compositing.mask.')) {
      if (field && field !== 'compositing') return null;
      field = 'compositing';
      if (!compositing?.mask) return null;
      const key = path.slice('compositing.mask.'.length);
      if (key === 'offset' && Array.isArray(value)) {
        compositing.mask.offset = [value[0], value[1]];
      } else if (key === 'scale' && Array.isArray(value) && value[0] > 0 && value[1] > 0) {
        compositing.mask.scale = [value[0], value[1]];
      } else if (key === 'rotation' && typeof value === 'number') {
        compositing.mask.rotation = value;
      } else {
        return null;
      }
      continue;
    }
    if (path.startsWith('deformation.')) {
      if (field && field !== 'deformation') return null;
      field = 'deformation';
      if (!deformation) return null;
      const parts = path.slice('deformation.'.length).split('.');
      if (parts[0] !== deformation.kind) return null;
      if (deformation.kind === 'weightedTransform') {
        if (parts.length !== 3) return null;
        const slot = parts[1] as 'r' | 'g' | 'b' | 'a';
        const prop = parts[2]!;
        if (!['r', 'g', 'b', 'a'].includes(slot)) return null;
        const existing = deformation[slot];
        if (!existing) return null;
        const nextSlot = { ...existing };
        if (prop === 'pivot' && Array.isArray(value)) nextSlot.pivot = [value[0], value[1]];
        else if (prop === 'translation' && Array.isArray(value))
          nextSlot.translation = [value[0], value[1]];
        else if (prop === 'scale' && Array.isArray(value)) nextSlot.scale = [value[0], value[1]];
        else if (prop === 'rotation' && typeof value === 'number') nextSlot.rotation = value;
        else return null;
        deformation = { ...deformation, [slot]: nextSlot };
        continue;
      }
      if (parts.length !== 2) return null;
      const prop = parts[1]!;
      if (
        deformation.kind === 'interactiveRipple' &&
        prop === 'center' &&
        deformation.centerMode === 'pointer'
      )
        return null;
      const expectedVec2 =
        (deformation.kind === 'sway' && (prop === 'anchor' || prop === 'direction')) ||
        (deformation.kind === 'bend' && (prop === 'pivot' || prop === 'axis')) ||
        (deformation.kind === 'wave' && prop === 'direction') ||
        (deformation.kind === 'expand' && (prop === 'pivot' || prop === 'scale')) ||
        (deformation.kind === 'displacementMap' && prop === 'amplitude') ||
        (deformation.kind === 'interactiveRipple' && prop === 'center');
      const expectedNumber =
        (deformation.kind === 'sway' && prop === 'amplitude') ||
        (deformation.kind === 'bend' && prop === 'angle') ||
        (deformation.kind === 'wave' && prop === 'amplitude') ||
        (deformation.kind === 'interactiveRipple' && (prop === 'radius' || prop === 'amplitude'));
      if (expectedVec2 && Array.isArray(value)) {
        deformation = {
          ...deformation,
          [prop]: [value[0], value[1]],
        } as StageNodeData['deformation'];
      } else if (expectedNumber && typeof value === 'number') {
        deformation = { ...deformation, [prop]: value } as StageNodeData['deformation'];
      } else {
        return null;
      }
      continue;
    }
    return null;
  }
  return field ? { field, compositing, deformation } : null;
}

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
  space: 'canvas-2d' | 'world-3d',
): NodeEdit[] | null {
  if (kind === 'stage-parameter') {
    if (
      !('kind' in gesture) ||
      gesture.kind !== 'stage-parameter' ||
      !isViewportStageParameters(gesture.parameters)
    )
      return null;
    return [{ nodePath: paths[0]!, stageParameters: { ...gesture.parameters } }];
  }
  if (kind === 'model-node') {
    if (
      space !== 'world-3d' ||
      !('kind' in gesture) ||
      gesture.kind !== 'model-node' ||
      !gesture.key ||
      !isViewportTransform(gesture.transform) ||
      gesture.transform.pivot ||
      gesture.transform.scale?.some((axis) => axis === 0)
    )
      return null;
    const parsed = spatialTransformSchema.safeParse(gesture.transform);
    return parsed.success
      ? [{ nodePath: paths[0]!, modelKey: gesture.key, modelTransform: parsed.data }]
      : null;
  }
  if (kind === 'attachment') {
    if (
      space !== 'world-3d' ||
      !('kind' in gesture) ||
      gesture.kind !== 'attachment' ||
      !isViewportAttachmentGeometry(gesture.geometry)
    )
      return null;
    return [{ nodePath: paths[0]!, attachment: gesture.geometry }];
  }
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
    const tool = viewportGroupTransformTool(gesture.transforms[0]?.transform);
    if (!tool || (space !== 'world-3d' && tool !== 'move')) return null;
    const edits: NodeEdit[] = [];
    for (const entry of gesture.transforms) {
      if (!roots.delete(JSON.stringify(entry.nodePath))) return null;
      const parsed = spatialTransformSchema.safeParse(entry.transform);
      if (!parsed.success || viewportGroupTransformTool(entry.transform) !== tool) return null;
      edits.push({ nodePath: [...entry.nodePath], transform: parsed.data });
    }
    return edits;
  }
  if ('kind' in gesture || !isViewportTransform(gesture)) return null;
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
  inputField?: InputHandleField;
  phase: 'queued' | 'submitted' | 'acknowledged';
  acknowledgedRevision?: number;
  /** The playhead and track that Record used at the release. */
  record: ReturnType<typeof captureRecording>;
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
    private readonly collection: 'stages' | 'compositions' = 'stages',
    private readonly previewSpace: 'canvas-2d' | 'world-3d' = 'canvas-2d',
  ) {
    this.unsubscribe = [
      useProjectStore.subscribe(() => this.checkContinuity()),
      useCommandStore.subscribe(() => this.checkContinuity()),
      registerSpeculativeQueue({
        saveUnitId: spatialEditSaveUnit(collection, stageId),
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
    inputField?: InputHandleField,
  ): StageViewportDrag | null {
    if (this.disposed || this.active || this.released.some((entry) => entry.id === id)) return null;
    this.baseline ??= this.captureBaseline();
    if (!this.baseline || !this.continuous()) return null;
    const initial = this.baseline;
    const ids = [...nodePath];
    const paths = selectedPaths.map((path) => [...path]);
    const project = useProjectStore.getState().admittedProject;
    const stage = spatialEditOwner(project, this.collection, this.stageId)?.record;
    const handle =
      this.collection === 'stages' && kind === 'transform' && paths.length === 1
        ? resolveMountedInputHandle(project, this.stageId, ids, inputField)
        : undefined;
    if (
      !stage ||
      !paths.length ||
      (kind === 'group' ? paths.length < 2 : paths.length !== 1) ||
      new Set(paths.map((path) => JSON.stringify(path))).size !== paths.length ||
      !paths.some((path) => JSON.stringify(path) === JSON.stringify(ids)) ||
      (!handle && paths.some((path) => !directNodePath(stage.data.nodes, path))) ||
      (kind === 'model-node' &&
        ((stage.data.kind === 'stage' ? stage.data.space : this.previewSpace) !== 'world-3d' ||
          !directNodePath(stage.data.nodes, ids)?.node.model)) ||
      (kind === 'attachment' &&
        !(() => {
          const node = directNodePath(stage.data.nodes, ids)?.node;
          return (
            (stage.data.kind === 'stage' ? stage.data.space : this.previewSpace) === 'world-3d' &&
            (node?.inputRegions?.some((region) => region.shape === 'box') ||
              node?.dropSurface?.kind === 'world-plane')
          );
        })()) ||
      (kind === 'bounds' &&
        !(() => {
          const node = directNodePath(stage.data.nodes, ids)?.node;
          return (
            node?.text?.bounds ??
            ((stage.data.kind === 'stage' ? stage.data.space : this.previewSpace) === 'canvas-2d'
              ? node?.bounds
              : undefined)
          );
        })())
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
        const edits = parseEdits(
          gesture,
          kind,
          paths,
          stage.data.kind === 'stage' ? stage.data.space : this.previewSpace,
        );
        if (
          !edits ||
          (handle &&
            (!('transform' in edits[0]!) ||
              Object.keys(edits[0]!.transform).length !== 1 ||
              !edits[0]!.transform[handle.field]))
        ) {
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
            inputField: handle?.field,
            phase: 'queued',
            record: captureRecording(this.collection, this.stageId),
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
        // Resolve the native public key against the same pinned working
        // revision, including aliases already present in the authored map.
        let modelKey: string | undefined;
        const modelEdit = entry.edits.find((edit) => 'modelKey' in edit);
        if (modelEdit && 'modelKey' in modelEdit) {
          const project = useProjectStore.getState().admittedProject;
          const owner = spatialEditOwner(project, this.collection, this.stageId);
          const model =
            owner && directNodePath(owner.record.data.nodes, modelEdit.nodePath)?.node.model;
          const baseline = this.baseline;
          if (!project || !model || !baseline) throw new Error('Model occurrence disappeared.');
          const asset = model.asset.$ref.id;
          const inspected = await window.noveltea.nativeProjectInspectModelAsset(
            baseline.session,
            baseline.workingRevision,
            asset,
          );
          if (!inspected.ok || !inspected.model || !this.continuous())
            throw new Error('Model source or viewport revision changed.');
          const resolved = resolveModelOccurrenceEditor(
            inspected.model,
            project.assets[asset]?.data.modelBindings ?? [],
            model,
          );
          const selected = resolved.writable.find((item) => item.key === modelEdit.modelKey);
          if (!selected) throw new Error('Model Node is not writable.');
          modelKey =
            resolved.writable.find(
              (item) =>
                item.index === selected.index && Object.hasOwn(model.nodeOverrides ?? {}, item.key),
            )?.key ?? selected.key;
        }
        result = await useCommandStore.getState().executeCommandAsync(
          entry.record((project) => {
            if (!this.released.includes(entry) || !this.continuous())
              throw new Error('Stage viewport drag was superseded.');
            const owner = spatialEditOwner(project, this.collection, this.stageId);
            const record = owner?.record;
            const handle =
              this.collection === 'stages' && entry.inputField
                ? resolveMountedInputHandle(
                    project,
                    this.stageId,
                    entry.nodePaths[0]!,
                    entry.inputField,
                  )
                : undefined;
            if (
              !owner ||
              !record ||
              (entry.inputField
                ? !handle
                : entry.nodePaths.some((path) => !directNodePath(record.data.nodes, path)))
            )
              throw new Error('Stage node is no longer writable.');
            const document = useProjectStore.getState().document;
            if (!document) throw new Error('No Project is open.');
            const saveUnitId = owner.saveUnitId;
            const patches: JsonPatchOperation[] = entry.edits.map((edit) => {
              if (handle) {
                const mount = directNodePath(record.data.nodes, handle.mountPath);
                const vector = 'transform' in edit ? edit.transform[handle.field] : undefined;
                if (!mount || !vector || !vector.every(Number.isFinite))
                  throw new Error('Composition input handle is no longer writable.');
                const value = handle.dimensions === 2 ? [vector[0], vector[1]] : vector;
                const path = buildJsonPointer([
                  ...owner.dataPath,
                  'nodes',
                  ...mount.path,
                  'inputs',
                ]);
                return {
                  op: hasJsonAtPointer(document, path) ? 'replace' : 'add',
                  path,
                  value: toJsonValue({ ...mount.node.inputs, [handle.name]: value }),
                };
              }
              const target = directNodePath(record.data.nodes, edit.nodePath)!;
              if ('stageParameters' in edit) {
                const applied = applyStageParameterOverlay(target.node, edit.stageParameters);
                if (!applied) throw new Error('Stage effect parameter is no longer writable.');
                const path = buildJsonPointer([
                  ...owner.dataPath,
                  'nodes',
                  ...target.path,
                  applied.field,
                ]);
                const nextValue =
                  applied.field === 'compositing' ? applied.compositing : applied.deformation;
                return {
                  op: hasJsonAtPointer(document, path) ? 'replace' : 'add',
                  path,
                  value: toJsonValue(nextValue),
                };
              }
              if ('modelKey' in edit) {
                const model = target.node.model;
                if (!model || !modelKey) throw new Error('Model Node is no longer writable.');
                const path = buildJsonPointer([
                  ...owner.dataPath,
                  'nodes',
                  ...target.path,
                  'model',
                  'nodeOverrides',
                ]);
                return {
                  op: hasJsonAtPointer(document, path) ? 'replace' : 'add',
                  path,
                  value: toJsonValue({
                    ...model.nodeOverrides,
                    [modelKey]: {
                      ...model.nodeOverrides?.[modelKey],
                      ...edit.modelTransform,
                      mode: model.nodeOverrides?.[modelKey]?.mode ?? 'replace',
                    },
                  }),
                };
              }
              if ('attachment' in edit) {
                const geometry = edit.attachment;
                let fields: string[];
                let value: unknown;
                if (geometry.kind === 'input-box') {
                  const index =
                    target.node.inputRegions?.findIndex(
                      (region) => region.id === geometry.regionId && region.shape === 'box',
                    ) ?? -1;
                  if (index < 0) throw new Error('Input Region is no longer writable.');
                  fields = ['inputRegions', String(index)];
                  value = {
                    ...target.node.inputRegions![index],
                    minimum: geometry.minimum,
                    maximum: geometry.maximum,
                  };
                } else {
                  if (target.node.dropSurface?.kind !== 'world-plane')
                    throw new Error('Drop Surface plane is no longer writable.');
                  fields = ['dropSurface', 'bounds'];
                  value = geometry.bounds;
                }
                return {
                  op: 'replace',
                  path: buildJsonPointer([...owner.dataPath, 'nodes', ...target.path, ...fields]),
                  value: toJsonValue(value),
                };
              }
              const bounds = 'bounds' in edit;
              if ('transform' in edit && edit.transform.pivot) {
                const canvas =
                  (record.data.kind === 'stage' ? record.data.space : this.previewSpace) ===
                  'canvas-2d';
                if (canvas !== Boolean(edit.transform.position))
                  throw new Error(
                    canvas
                      ? 'Direct Canvas2D Pivot Edit requires both position and pivot.'
                      : 'Compensated Pivot Edit requires a Canvas2D node.',
                  );
              }
              if (
                bounds &&
                !target.node.text?.bounds &&
                ((record.data.kind === 'stage' ? record.data.space : this.previewSpace) !==
                  'canvas-2d' ||
                  !target.node.bounds)
              )
                throw new Error('Stage node bounds are no longer writable.');
              if (
                'transform' in edit &&
                this.collection === 'compositions' &&
                Object.keys(edit.transform).some((field) =>
                  Object.hasOwn(target.node.bindings ?? {}, 'transform.' + field),
                )
              )
                throw new Error(
                  'This transform field is controlled by a Composition input. Edit its default or test value instead.',
                );
              const path = buildJsonPointer([
                ...owner.dataPath,
                'nodes',
                ...target.path,
                ...(bounds && target.node.text
                  ? ['text', 'bounds']
                  : [bounds ? 'bounds' : 'transform']),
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
                label:
                  this.collection === 'compositions'
                    ? 'Transform Composition nodes'
                    : 'Transform Stage nodes',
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
                label: handle
                  ? 'Set Composition input ' + handle.name
                  : 'stageParameters' in entry.edits[0]!
                    ? Object.keys(entry.edits[0]!.stageParameters).some((k) =>
                        k.startsWith('compositing.'),
                      )
                      ? 'Edit Stage mask'
                      : 'Edit Stage deformation'
                    : 'modelKey' in entry.edits[0]!
                      ? 'Transform Model Node'
                      : 'attachment' in entry.edits[0]!
                        ? 'Resize Stage attachment'
                        : ('bounds' in entry.edits[0]! ? 'Resize ' : 'Transform ') +
                          (this.collection === 'compositions' ? 'Composition node' : 'Stage node'),
              },
              patch.value,
            );
          }),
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

  stageParameterReadout(nodePath: readonly string[]): ViewportStageParameters | null {
    const key = JSON.stringify(nodePath);
    let result: ViewportStageParameters = {};
    let found = false;
    for (const entry of this.released)
      for (const edit of entry.edits)
        if ('stageParameters' in edit && JSON.stringify(edit.nodePath) === key) {
          result = { ...result, ...edit.stageParameters };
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
