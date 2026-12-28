import { defaultProjectFieldCommand, projectEdits } from '@/commands/project-editing';
import type { CommandExecutionResult } from '@/commands/command-types';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { MUTATION_SURFACE_ATTRIBUTIONS } from '@/project/save-unit-registry';
import { spatialEditOwner } from '@/project/spatial-edit-owner';
import type { AnimationData } from '../../../shared/project-schema/authoring-animations';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { locateSpatialNodePointer, uniqueSpatialId } from './spatial-record-editing';
import { videoDisplaySize } from './stage-visual-placement';

function clampCanvasDimension(value: number, fallback: number): number {
  if (!Number.isFinite(value) || value <= 0) return fallback;
  return Math.max(1, Math.min(8192, Math.round(value)));
}

export function buildAnimationFromVideo(
  project: AuthoringProject,
  assetId: string,
  options?: {
    startMs?: number;
    endMs?: number | null;
    displaySize?: { width: number; height: number } | null;
    durationMs?: number | null;
  },
): { animationId: string; label: string; data: AnimationData } {
  const asset = project.assets[assetId];
  if (!asset || asset.data.kind !== 'video') {
    throw new Error(`Video Asset '${assetId}' does not exist.`);
  }
  const animationId = uniqueSpatialId(assetId, Object.keys(project.animations));
  const refRes = project.settings.display.referenceResolution;
  const canvas = {
    width: clampCanvasDimension(options?.displaySize?.width ?? refRes.width, 1920),
    height: clampCanvasDimension(options?.displaySize?.height ?? refRes.height, 1080),
  };
  const startMs = Math.max(0, Math.round(options?.startMs ?? 0));
  const previewDurationMs =
    typeof asset.data.preview?.durationSeconds === 'number' &&
    Number.isFinite(asset.data.preview.durationSeconds) &&
    asset.data.preview.durationSeconds > 0
      ? Math.round(asset.data.preview.durationSeconds * 1000)
      : null;
  const resolvedDurationMs =
    options?.durationMs && options.durationMs > 0
      ? Math.round(options.durationMs)
      : previewDurationMs;
  const endMs =
    options?.endMs !== undefined && options?.endMs !== null
      ? Math.round(options.endMs)
      : startMs > 0 && resolvedDurationMs !== null && resolvedDurationMs > startMs
        ? resolvedDurationMs
        : null;

  const motion = {
    id: 'default',
    kind: 'video' as const,
    video: { $ref: { collection: 'assets' as const, id: assetId } },
    ...(endMs !== null && endMs > startMs ? { sourceRange: { startMs, endMs } } : {}),
    markers: [],
  };

  return {
    animationId,
    label: asset.label,
    data: {
      kind: 'animation',
      canvas,
      defaultMotionId: 'default',
      motions: [motion],
    },
  };
}

async function readVideoMetadataWithoutEncoding(
  sessionId: string | null | undefined,
  assetId: string,
): Promise<{ displaySize?: { width: number; height: number }; durationMs?: number }> {
  if (!sessionId) return {};
  try {
    const status = await window.noveltea?.videoPreparationStatus?.(sessionId, assetId, false);
    const displaySize = status?.displaySize ?? (await videoDisplaySize(sessionId, assetId));
    return {
      displaySize,
      durationMs: status?.endpointMs,
    };
  } catch {
    const displaySize = await videoDisplaySize(sessionId, assetId);
    return { displaySize };
  }
}

export async function createAnimationFromVideoAsset(assetId: string): Promise<{
  result: CommandExecutionResult;
  animationId: string;
  label: string;
}> {
  const initial = useProjectStore.getState();
  const metadata = await readVideoMetadataWithoutEncoding(initial.projectSessionId, assetId);
  let createdId = '';
  let createdLabel = '';
  const result = await projectEdits.execute(() => {
    const latest = useProjectStore.getState();
    const project = latest.admittedProject;
    if (!project || latest.projectInstanceId !== initial.projectInstanceId) {
      throw new Error('Project changed before Animation could be created.');
    }
    const built = buildAnimationFromVideo(project, assetId, metadata);
    createdId = built.animationId;
    createdLabel = built.label;
    return {
      type: 'entity.createRecord' as const,
      label: 'Create Animation from Video',
      payload: {
        collection: 'animations' as const,
        entityId: built.animationId,
        label: built.label,
        data: built.data,
      },
      ...MUTATION_SURFACE_ATTRIBUTIONS.newEntity,
    };
  });
  return { result, animationId: createdId, label: createdLabel };
}

export async function promoteStageVideoNodeToAnimation(
  collection: 'stages' | 'compositions',
  recordId: string,
  nodePath: readonly string[],
  allowDiscardAudio = false,
): Promise<{
  result: CommandExecutionResult;
  animationId: string;
  label: string;
}> {
  const initial = useProjectStore.getState();
  const initialOwner = spatialEditOwner(initial.admittedProject, collection, recordId);
  if (!initialOwner) throw new Error('Spatial record no longer exists.');
  const { node: initialNode } = locateSpatialNodePointer(initialOwner, nodePath);
  if (initialNode.visual?.kind !== 'video') {
    throw new Error('Selected node does not have a direct Video visual.');
  }
  const initialVideoAssetId = initialNode.visual.video.$ref.id;
  const metadata = await readVideoMetadataWithoutEncoding(
    initial.projectSessionId,
    initialVideoAssetId,
  );
  let createdId = '';
  let createdLabel = '';
  const result = await projectEdits.batch(
    {
      label: 'Create Animation from Video',
      originSaveUnitId: initialOwner.saveUnitId,
      persistencePolicy: 'manual-save',
    },
    () => {
      const latest = useProjectStore.getState();
      const project = latest.admittedProject;
      const owner = spatialEditOwner(project, collection, recordId);
      if (!project || !owner || latest.projectInstanceId !== initial.projectInstanceId) {
        throw new Error('Spatial record changed before promotion was applied.');
      }
      const { node, pathParts } = locateSpatialNodePointer(owner, nodePath);
      if (node.visual?.kind !== 'video') {
        throw new Error('Selected node no longer has a direct Video visual.');
      }
      const video = node.visual;
      if (video.video.$ref.id !== initialVideoAssetId) {
        throw new Error('Video Asset changed before promotion was applied.');
      }
      if (video.audio !== undefined && !allowDiscardAudio) {
        throw new Error('Confirm discarding the video soundtrack before creating an Animation.');
      }
      const built = buildAnimationFromVideo(project, video.video.$ref.id, {
        startMs: video.startMs,
        endMs: video.endMs,
        displaySize: metadata.displaySize,
        durationMs: metadata.durationMs,
      });
      createdId = built.animationId;
      createdLabel = built.label;
      const replacementVisual: NonNullable<StageNodeData['visual']> = {
        kind: 'animation',
        animation: { $ref: { collection: 'animations', id: built.animationId } },
        motionId: null,
        playback: {
          repeat: video.loop ? 'loop' : 'once',
          rate: video.speed,
          clock: node.visualClock ?? 'gameplay',
          initialMarker: null,
        },
      };
      return [
        {
          type: 'entity.createRecord' as const,
          label: 'Create Animation from Video',
          payload: {
            collection: 'animations' as const,
            entityId: built.animationId,
            label: built.label,
            data: built.data,
          },
          originSaveUnitId: owner.saveUnitId,
          persistencePolicy: 'manual-save' as const,
        },
        defaultProjectFieldCommand(
          {
            path: buildJsonPointer([...pathParts, 'visual']),
            saveUnitId: owner.saveUnitId,
            label: 'Replace node visual with Animation',
          },
          toJsonValue(replacementVisual),
        ),
      ];
    },
  );
  return { result, animationId: createdId, label: createdLabel };
}
