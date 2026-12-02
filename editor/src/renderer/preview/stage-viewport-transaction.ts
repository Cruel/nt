import { useCommandStore } from '@/commands/command-store';
import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import type { CommandExecutionResult } from '@/commands/command-types';
import { registerSpeculativeGesture } from '@/commands/speculative-gesture';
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

/** Capture the acknowledged Project at drag start; never rebase a gesture on
 * a newer revision. Resolve the path and recheck the revision inside the
 * serialized native command queue as well as at release. */
export function beginStageViewportDrag(
  stageId: string,
  nodePath: readonly string[],
  onCancel?: () => void,
): StageViewportDrag | null {
  const initial = useProjectStore.getState();
  const command = useCommandStore.getState();
  const workingRevision = command.nativeWorkingRevision;
  if (
    !initial.projectInstanceId ||
    !initial.projectSessionId ||
    !initial.admittedProject ||
    workingRevision === null ||
    command.nativeProjectSessionId !== initial.projectSessionId ||
    command.nativeProjectionRevision !== initial.projectRevision ||
    command.nativeMutationPending ||
    command.nativeMutationFailure
  )
    return null;
  const ids = [...nodePath];
  const stage = initial.admittedProject.stages[stageId];
  if (!stage || !directNodePath(stage.data.nodes, ids)) return null;
  let phase: 'dragging' | 'queued' | 'submitted' | 'finished' = 'dragging';
  const cancel = () => {
    if (phase !== 'dragging' && phase !== 'queued') return;
    phase = 'finished';
    unregister?.();
    onCancel?.();
  };
  const unregister = registerSpeculativeGesture(cancel);
  if (!unregister) return null;
  const current = () => {
    const project = useProjectStore.getState();
    const state = useCommandStore.getState();
    return (
      project.projectInstanceId === initial.projectInstanceId &&
      project.projectSessionId === initial.projectSessionId &&
      project.projectRevision === initial.projectRevision &&
      state.nativeProjectionRevision === initial.projectRevision &&
      state.nativeWorkingRevision === workingRevision &&
      !state.nativeMutationPending &&
      !state.nativeMutationFailure
    );
  };
  return {
    stageId,
    nodePath: ids,
    projectRevision: initial.projectRevision,
    workingRevision,
    cancel,
    async commit(transform) {
      if (phase !== 'dragging' || !current()) {
        cancel();
        return rejected('Stage viewport drag was canceled or superseded.');
      }
      const parsed = spatialTransformSchema.safeParse(transform);
      if (!parsed.success) {
        cancel();
        return rejected('Invalid Stage node transform.');
      }
      phase = 'queued';
      try {
        return await projectEdits.execute(() => {
          if (phase !== 'queued' || !current())
            throw new Error('Stage viewport drag was superseded.');
          const record = useProjectStore.getState().admittedProject?.stages[stageId];
          const target = record && directNodePath(record.data.nodes, ids);
          if (!target) throw new Error('Stage node is no longer writable.');
          phase = 'submitted';
          return defaultProjectFieldCommand(
            {
              path: buildJsonPointer([
                'stages',
                stageId,
                'data',
                'nodes',
                ...target.path,
                'transform',
              ]),
              saveUnitId: recordSaveUnitId('stages', stageId),
              label: 'Transform Stage node',
            },
            toJsonValue({ ...target.node.transform, ...parsed.data }),
          );
        });
      } finally {
        phase = 'finished';
        unregister();
      }
    },
  };
}
