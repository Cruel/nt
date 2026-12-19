import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { CanvasDropRecord } from '../../../shared/preview-protocol';
import type { StageData, StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { uniqueSpatialId } from './spatial-record-editing';

export type StageSpace = StageData['space'];

export type StageNodePresetCategoryId =
  | 'basic'
  | 'visuals'
  | 'objects-3d'
  | 'lights'
  | 'cameras'
  | 'interaction';

export type StageNodePresetId =
  | 'node'
  | 'anchor'
  | 'composition'
  | 'image'
  | 'animation'
  | 'video'
  | 'color-rect'
  | 'text'
  | 'canvas-layout'
  | 'model'
  | 'box-mesh'
  | 'plane-mesh'
  | 'layout-panel-3d'
  | 'light-directional'
  | 'light-point'
  | 'light-spot'
  | 'light-hemisphere'
  | 'camera-2d'
  | 'camera-perspective'
  | 'camera-orthographic'
  | 'input-region'
  | 'drop-surface';

export type StageNodePickerKind =
  | 'image'
  | 'animation'
  | 'video'
  | 'model'
  | 'composition'
  | 'layout';

export interface StageNodePresetDefinition {
  id: StageNodePresetId;
  category: StageNodePresetCategoryId;
  labelKey: string;
  spaces: readonly StageSpace[];
  pickerKind?: StageNodePickerKind;
  defaultIdBase: string;
}

export interface StageNodePresetCategory {
  id: StageNodePresetCategoryId;
  labelKey: string;
  presets: readonly StageNodePresetDefinition[];
}

export interface StageNodePickerOption {
  id: string;
  label: string;
  detail?: string;
}

export type StageNodePrimaryType =
  | 'node'
  | 'anchor'
  | 'composition'
  | 'image'
  | 'animation'
  | 'video'
  | 'color-rect'
  | 'text'
  | 'canvas-layout'
  | 'layout-panel-3d'
  | 'mesh'
  | 'model'
  | 'light'
  | 'camera'
  | 'input-region'
  | 'drop-surface';

export interface StageNodeSecondaryBadges {
  activeOutputCamera: boolean;
  controller: boolean;
  inputRegionCount: number;
}

const ALL_PRESETS: readonly StageNodePresetDefinition[] = [
  // Basic
  {
    id: 'node',
    category: 'basic',
    labelKey: 'stageTree.preset.node',
    spaces: ['canvas-2d', 'world-3d'],
    defaultIdBase: 'node',
  },
  {
    id: 'anchor',
    category: 'basic',
    labelKey: 'stageTree.preset.anchor',
    spaces: ['canvas-2d', 'world-3d'],
    defaultIdBase: 'anchor',
  },
  {
    id: 'composition',
    category: 'basic',
    labelKey: 'stageTree.preset.composition',
    spaces: ['canvas-2d', 'world-3d'],
    pickerKind: 'composition',
    defaultIdBase: 'composition',
  },
  // Visuals
  {
    id: 'image',
    category: 'visuals',
    labelKey: 'stageTree.preset.image',
    spaces: ['canvas-2d', 'world-3d'],
    pickerKind: 'image',
    defaultIdBase: 'image',
  },
  {
    id: 'animation',
    category: 'visuals',
    labelKey: 'stageTree.preset.animation',
    spaces: ['canvas-2d', 'world-3d'],
    pickerKind: 'animation',
    defaultIdBase: 'animation',
  },
  {
    id: 'video',
    category: 'visuals',
    labelKey: 'stageTree.preset.video',
    spaces: ['canvas-2d', 'world-3d'],
    pickerKind: 'video',
    defaultIdBase: 'video',
  },
  {
    id: 'color-rect',
    category: 'visuals',
    labelKey: 'stageTree.preset.colorRect',
    spaces: ['canvas-2d', 'world-3d'],
    defaultIdBase: 'color-rect',
  },
  {
    id: 'text',
    category: 'visuals',
    labelKey: 'stageTree.preset.text',
    spaces: ['canvas-2d', 'world-3d'],
    defaultIdBase: 'text',
  },
  {
    id: 'canvas-layout',
    category: 'visuals',
    labelKey: 'stageTree.preset.canvasLayout',
    spaces: ['canvas-2d'],
    pickerKind: 'layout',
    defaultIdBase: 'canvas-layout',
  },
  // 3D Objects
  {
    id: 'model',
    category: 'objects-3d',
    labelKey: 'stageTree.preset.model',
    spaces: ['world-3d'],
    pickerKind: 'model',
    defaultIdBase: 'model',
  },
  {
    id: 'box-mesh',
    category: 'objects-3d',
    labelKey: 'stageTree.preset.boxMesh',
    spaces: ['world-3d'],
    defaultIdBase: 'box',
  },
  {
    id: 'plane-mesh',
    category: 'objects-3d',
    labelKey: 'stageTree.preset.planeMesh',
    spaces: ['world-3d'],
    defaultIdBase: 'plane',
  },
  {
    id: 'layout-panel-3d',
    category: 'objects-3d',
    labelKey: 'stageTree.preset.layoutPanel3d',
    spaces: ['world-3d'],
    pickerKind: 'layout',
    defaultIdBase: 'layout-panel',
  },
  // Lights
  {
    id: 'light-directional',
    category: 'lights',
    labelKey: 'stageTree.preset.lightDirectional',
    spaces: ['world-3d'],
    defaultIdBase: 'directional-light',
  },
  {
    id: 'light-point',
    category: 'lights',
    labelKey: 'stageTree.preset.lightPoint',
    spaces: ['world-3d'],
    defaultIdBase: 'point-light',
  },
  {
    id: 'light-spot',
    category: 'lights',
    labelKey: 'stageTree.preset.lightSpot',
    spaces: ['world-3d'],
    defaultIdBase: 'spot-light',
  },
  {
    id: 'light-hemisphere',
    category: 'lights',
    labelKey: 'stageTree.preset.lightHemisphere',
    spaces: ['world-3d'],
    defaultIdBase: 'hemisphere-light',
  },
  // Cameras
  {
    id: 'camera-2d',
    category: 'cameras',
    labelKey: 'stageTree.preset.camera2d',
    spaces: ['canvas-2d'],
    defaultIdBase: 'camera',
  },
  {
    id: 'camera-perspective',
    category: 'cameras',
    labelKey: 'stageTree.preset.cameraPerspective',
    spaces: ['world-3d'],
    defaultIdBase: 'camera',
  },
  {
    id: 'camera-orthographic',
    category: 'cameras',
    labelKey: 'stageTree.preset.cameraOrthographic',
    spaces: ['world-3d'],
    defaultIdBase: 'camera',
  },
  // Interaction
  {
    id: 'input-region',
    category: 'interaction',
    labelKey: 'stageTree.preset.inputRegion',
    spaces: ['canvas-2d', 'world-3d'],
    defaultIdBase: 'input-region',
  },
  {
    id: 'drop-surface',
    category: 'interaction',
    labelKey: 'stageTree.preset.dropSurface',
    spaces: ['canvas-2d', 'world-3d'],
    defaultIdBase: 'drop-surface',
  },
];

const CATEGORY_ORDER: readonly { id: StageNodePresetCategoryId; labelKey: string }[] = [
  { id: 'basic', labelKey: 'stageTree.category.basic' },
  { id: 'visuals', labelKey: 'stageTree.category.visuals' },
  { id: 'objects-3d', labelKey: 'stageTree.category.objects3d' },
  { id: 'lights', labelKey: 'stageTree.category.lights' },
  { id: 'cameras', labelKey: 'stageTree.category.cameras' },
  { id: 'interaction', labelKey: 'stageTree.category.interaction' },
];

export function stageNodePresetCategoriesForSpace(space: StageSpace): StageNodePresetCategory[] {
  return CATEGORY_ORDER.map((category) => ({
    id: category.id,
    labelKey: category.labelKey,
    presets: ALL_PRESETS.filter(
      (preset) => preset.category === category.id && preset.spaces.includes(space),
    ),
  })).filter((category) => category.presets.length > 0);
}

export function getStageNodePreset(id: StageNodePresetId): StageNodePresetDefinition {
  const found = ALL_PRESETS.find((preset) => preset.id === id);
  if (!found) throw new Error(`Unknown stage node preset: ${id}`);
  return found;
}

export function compositionDependsOnOwner(
  project: AuthoringProject | null | undefined,
  candidateId: string,
  ownerCompositionId: string,
  visited = new Set<string>(),
): boolean {
  if (candidateId === ownerCompositionId) return true;
  if (visited.has(candidateId)) return false;
  visited.add(candidateId);
  const visit = (children: readonly StageNodeData[]): boolean =>
    children.some(
      (node) =>
        (node.composition &&
          compositionDependsOnOwner(
            project,
            node.composition.$ref.id,
            ownerCompositionId,
            visited,
          )) ||
        visit(node.children ?? []),
    );
  return visit(project?.compositions[candidateId]?.data.nodes ?? []);
}

export function eligibleRecordsForPreset(
  project: AuthoringProject | null | undefined,
  pickerKind: StageNodePickerKind,
  owner?: { collection: 'stages' | 'compositions'; recordId: string },
): StageNodePickerOption[] {
  if (!project) return [];
  const sortOptions = (items: StageNodePickerOption[]) =>
    items.sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id));

  switch (pickerKind) {
    case 'image':
      return sortOptions(
        Object.values(project.assets)
          .filter((record) => record.data.kind === 'image')
          .map((record) => ({
            id: record.id,
            label: record.label || record.id,
            detail: record.data.imageMetadata
              ? `${record.data.imageMetadata.width}×${record.data.imageMetadata.height}`
              : undefined,
          })),
      );
    case 'model':
      return sortOptions(
        Object.values(project.assets)
          .filter((record) => record.data.kind === 'model')
          .map((record) => ({
            id: record.id,
            label: record.label || record.id,
            detail: record.data.extension || undefined,
          })),
      );
    case 'animation':
      return sortOptions(
        Object.values(project.animations).map((record) => ({
          id: record.id,
          label: record.label || record.id,
          detail: `${record.data.canvas.width}×${record.data.canvas.height}`,
        })),
      );
    case 'video':
      return sortOptions(
        Object.values(project.animations)
          .filter((record) => record.data.motions.some((motion) => motion.kind === 'video'))
          .map((record) => ({
            id: record.id,
            label: record.label || record.id,
            detail: `${record.data.canvas.width}×${record.data.canvas.height}`,
          })),
      );
    case 'composition':
      return sortOptions(
        Object.values(project.compositions)
          .filter(
            (record) =>
              owner?.collection !== 'compositions' ||
              !compositionDependsOnOwner(project, record.id, owner.recordId),
          )
          .map((record) => ({
            id: record.id,
            label: record.label || record.id,
          })),
      );
    case 'layout':
      return sortOptions(
        Object.values(project.layouts).map((record) => ({
          id: record.id,
          label: record.label || record.id,
        })),
      );
  }
}

export function aspectPreservingBounds(
  dimensions: { width: number; height: number } | null | undefined,
  space: StageSpace,
): { x: number; y: number; width: number; height: number } {
  const longest = space === 'world-3d' ? 1 : 256;
  if (!dimensions || dimensions.width <= 0 || dimensions.height <= 0) {
    return { x: -longest / 2, y: -longest / 2, width: longest, height: longest };
  }
  const scale = longest / Math.max(dimensions.width, dimensions.height);
  const width = Number((dimensions.width * scale).toFixed(4));
  const height = Number((dimensions.height * scale).toFixed(4));
  return { x: -width / 2, y: -height / 2, width, height };
}

function collectLayoutSurfaceIds(
  nodes: readonly StageNodeData[],
  out = new Set<string>(),
): Set<string> {
  for (const node of nodes) {
    if (node.layoutSurface?.surface) out.add(node.layoutSurface.surface);
    if (node.children?.length) collectLayoutSurfaceIds(node.children, out);
  }
  return out;
}

export function buildPresetStageNode(options: {
  presetId: StageNodePresetId;
  space: StageSpace;
  siblingIds: readonly string[];
  allNodes: readonly StageNodeData[];
  project: AuthoringProject | null | undefined;
  referenceId?: string;
}): StageNodeData {
  const { presetId, space, siblingIds, allNodes, project, referenceId } = options;
  const preset = getStageNodePreset(presetId);
  const baseId = referenceId || preset.defaultIdBase;
  const id = uniqueSpatialId(baseId, siblingIds);

  switch (presetId) {
    case 'node':
      return { id };
    case 'anchor':
      return { id, anchor: true };
    case 'composition': {
      if (!referenceId) throw new Error('Composition reference is required.');
      return {
        id,
        composition: { $ref: { collection: 'compositions', id: referenceId } },
      };
    }
    case 'image': {
      if (!referenceId) throw new Error('Image asset reference is required.');
      const asset = project?.assets[referenceId]?.data;
      const dimensions = asset?.kind === 'image' ? asset.imageMetadata : null;
      return {
        id,
        visual: { kind: 'image', image: { $ref: { collection: 'assets', id: referenceId } } },
        bounds: aspectPreservingBounds(dimensions, space),
      };
    }
    case 'animation': {
      if (!referenceId) throw new Error('Animation reference is required.');
      const animation = project?.animations[referenceId]?.data;
      return {
        id,
        visual: {
          kind: 'animation',
          animation: { $ref: { collection: 'animations', id: referenceId } },
          motionId: null,
          playback: null,
        },
        bounds: aspectPreservingBounds(animation?.canvas, space),
      };
    }
    case 'video': {
      if (!referenceId) throw new Error('Video animation reference is required.');
      const animation = project?.animations[referenceId]?.data;
      const videoMotion = animation?.motions.find((motion) => motion.kind === 'video');
      const motionId =
        videoMotion && videoMotion.id !== animation?.defaultMotionId ? videoMotion.id : null;
      return {
        id,
        visual: {
          kind: 'animation',
          animation: { $ref: { collection: 'animations', id: referenceId } },
          motionId,
          playback: null,
        },
        bounds: aspectPreservingBounds(animation?.canvas, space),
      };
    }
    case 'color-rect':
      return {
        id,
        visualColor: '#5b8def',
        bounds:
          space === 'world-3d'
            ? { x: -0.5, y: -0.5, width: 1, height: 1 }
            : { x: -128, y: -128, width: 256, height: 256 },
      };
    case 'text':
      return {
        id,
        text: {
          content: { markup: 'plain', source: { kind: 'inline', text: 'Text' } },
          bounds:
            space === 'world-3d'
              ? { x: -1, y: -0.375, width: 2, height: 0.75 }
              : { x: -128, y: -48, width: 256, height: 96 },
        },
      };
    case 'canvas-layout': {
      if (!referenceId) throw new Error('Layout reference is required.');
      return {
        id,
        bounds: { x: -240, y: -135, width: 480, height: 270 },
        canvasLayout: {
          layout: { $ref: { collection: 'layouts', id: referenceId } },
          mode: 'bounds',
        },
      };
    }
    case 'model': {
      if (!referenceId) throw new Error('3D Model asset reference is required.');
      return {
        id,
        model: { asset: { $ref: { collection: 'assets', id: referenceId } } },
      };
    }
    case 'box-mesh':
      return {
        id,
        mesh: { primitive: 'box', size: [1, 1, 1] },
      };
    case 'plane-mesh':
      return {
        id,
        mesh: { primitive: 'plane', size: [1, 1, 1] },
      };
    case 'layout-panel-3d': {
      if (!referenceId) throw new Error('Layout reference is required.');
      const existingSurfaces = [...collectLayoutSurfaceIds(allNodes)];
      const surface = uniqueSpatialId(id, existingSurfaces);
      return {
        id,
        mesh: { primitive: 'plane', size: [1, 1, 1] },
        layoutSurface: {
          layout: { $ref: { collection: 'layouts', id: referenceId } },
          surface,
        },
        inputRegion: {
          shape: 'rect',
          rect: { x: -0.5, y: -0.5, width: 1, height: 1 },
        },
      };
    }
    case 'light-directional':
      return {
        id,
        transform: { rotationDeg: [-35, -45, 0] },
        light: { kind: 'directional', color: '#fff6e8', intensity: 1.5, castShadows: false },
      };
    case 'light-point':
      return {
        id,
        light: { kind: 'point', color: '#ffffff', intensity: 2, range: 10 },
      };
    case 'light-spot':
      return {
        id,
        light: {
          kind: 'spot',
          color: '#ffffff',
          intensity: 2,
          range: 12,
          innerConeAngleDeg: 18,
          outerConeAngleDeg: 35,
          castShadows: false,
        },
      };
    case 'light-hemisphere':
      return {
        id,
        light: {
          kind: 'hemisphere',
          skyColor: '#b8d0ff',
          groundColor: '#38322e',
          intensity: 0.65,
        },
      };
    case 'camera-2d':
      return {
        id,
        camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] },
      };
    case 'camera-perspective':
      return {
        id,
        transform: { position: [0, 0, 4] },
        camera: { projection: 'perspective-3d', fovDeg: 50, near: 0.1, far: 100 },
      };
    case 'camera-orthographic':
      return {
        id,
        transform: { position: [0, 0, 4] },
        camera: { projection: 'orthographic-3d', verticalSize: 6, near: 0.1, far: 100 },
      };
    case 'input-region':
      return {
        id,
        inputRegions: [
          {
            id: 'region',
            ...(space === 'world-3d'
              ? { shape: 'box' as const, minimum: [-0.5, -0.5, -0.5], maximum: [0.5, 0.5, 0.5] }
              : { shape: 'rect' as const, rect: { x: -64, y: -64, width: 128, height: 128 } }),
          },
        ],
      };
    case 'drop-surface':
      return {
        id,
        dropSurface:
          space === 'world-3d'
            ? { kind: 'world-plane', bounds: { x: -1, y: -1, width: 2, height: 2 } }
            : { kind: 'canvas-region', bounds: { x: -128, y: -128, width: 256, height: 256 } },
      };
  }
}

export function resolveExplorerDropPreset(
  project: AuthoringProject | null | undefined,
  record: CanvasDropRecord,
  space: StageSpace,
  owner?: { collection: 'stages' | 'compositions'; recordId: string },
): { presetId: StageNodePresetId; referenceId: string } | { error: string } {
  if (!project) return { error: 'No active project.' };
  if (record.collection === 'assets') {
    const asset = project.assets[record.id]?.data;
    if (!asset) return { error: 'Asset no longer exists.' };
    if (asset.kind === 'image') return { presetId: 'image', referenceId: record.id };
    if (asset.kind === 'model') {
      if (space !== 'world-3d')
        return { error: '3D Models can only be dropped onto World 3D Stages.' };
      return { presetId: 'model', referenceId: record.id };
    }
    return {
      error: 'Only Image and (in World 3D) Model Assets can be dropped into the Scene Tree.',
    };
  }
  if (record.collection === 'animations') {
    if (!project.animations[record.id]) return { error: 'Animation no longer exists.' };
    return { presetId: 'animation', referenceId: record.id };
  }
  if (record.collection === 'compositions') {
    if (!project.compositions[record.id]) return { error: 'Composition no longer exists.' };
    if (
      owner?.collection === 'compositions' &&
      compositionDependsOnOwner(project, record.id, owner.recordId)
    ) {
      return { error: 'Cannot drop a Composition that would create a cycle.' };
    }
    return { presetId: 'composition', referenceId: record.id };
  }
  return {
    error:
      'Only Image, Animation, Composition, and (in World 3D) 3D Model records can be dropped here.',
  };
}

export function inferStageNodePrimaryType(
  node: StageNodeData,
  project?: AuthoringProject | null,
): StageNodePrimaryType {
  if (node.composition) return 'composition';
  if (node.camera) return 'camera';
  if (node.light) return 'light';
  if (node.model) return 'model';
  if (node.layoutSurface) return 'layout-panel-3d';
  if (node.canvasLayout && !node.visual && !node.visualColor) return 'canvas-layout';
  if (node.mesh) return 'mesh';
  if (node.visual) {
    if (node.visual.kind === 'image') return 'image';
    const visual = node.visual;
    const anim = project?.animations[visual.animation.$ref.id]?.data;
    const isVideo = anim
      ? visual.motionId
        ? anim.motions.some((m) => m.id === visual.motionId && m.kind === 'video')
        : anim.motions.some((m) => m.id === anim.defaultMotionId && m.kind === 'video') ||
          (anim.motions.length > 0 && anim.motions.every((m) => m.kind === 'video'))
      : false;
    return isVideo ? 'video' : 'animation';
  }
  if (node.visualColor !== undefined || node.materialApplication !== undefined) return 'color-rect';
  if (node.text) return 'text';
  if (node.dropSurface) return 'drop-surface';
  if (node.inputRegion || (node.inputRegions?.length ?? 0) > 0) return 'input-region';
  if (node.anchor) return 'anchor';
  return 'node';
}

export function isActiveOutputCameraNode(
  stage: StageData | undefined,
  nodePath: readonly string[],
  node: StageNodeData,
): boolean {
  if (!stage || !node.camera) return false;
  if (stage.outputs === undefined) {
    return nodePath.length === 1;
  }
  return stage.outputs.some(({ camera }) => {
    if (camera.compositionInstances.length > 0) return false;
    return (
      camera.terminal.length === nodePath.length &&
      camera.terminal.every((part, index) => part === nodePath[index])
    );
  });
}

export function inferStageNodeBadges(
  node: StageNodeData,
  nodePath: readonly string[],
  stage?: StageData,
): StageNodeSecondaryBadges {
  const inputRegionCount = (node.inputRegion ? 1 : 0) + (node.inputRegions?.length ?? 0);
  return {
    activeOutputCamera: isActiveOutputCameraNode(stage, nodePath, node),
    controller: Boolean(node.controller),
    inputRegionCount,
  };
}
