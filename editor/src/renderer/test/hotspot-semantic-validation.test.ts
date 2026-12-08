import { describe, expect, it } from 'vite-plus/test';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { validateHotspotAuthoringSemantics } from '../../shared/project-schema/authoring-hotspot-validation';
import { compileAuthoringProjectValue } from '../../shared/authoring-compiler-lowering';
import { interactableRecordSchema } from '../../shared/project-schema/authoring-records';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';

function imageAsset(overrides: Partial<{ hasAlpha: boolean; orientation: 1 | 6 }> = {}) {
  return {
    kind: 'image' as const,
    source: { type: 'project-file' as const, path: 'assets/image.png' },
    aliases: [],
    imageMetadata: {
      width: 640,
      height: 480,
      hasAlpha: overrides.hasAlpha ?? true,
      orientation: overrides.orientation ?? 1,
    },
  };
}

function codes(project: ReturnType<typeof createAuthoringProject>) {
  return validateHotspotAuthoringSemantics(project)
    .map((item) => item.code)
    .filter(Boolean);
}

function primaryHotspot(item: ReturnType<typeof defaultInteractableData>) {
  if (item.presentation.hotspots.kind !== 'visual-alpha')
    item.presentation.hotspots = {
      kind: 'visual-alpha',
      hotspot: defaultHotspotBehavior(item.displayName),
    };
  return item.presentation.hotspots.hotspot;
}

describe('hotspot semantic validation', () => {
  it('round-trips and lowers additive Interactable regions without replacing V1', () => {
    const project = createAuthoringProject();
    project.rooms.room = { id: 'room', label: 'Room', data: defaultRoomData('Room') };
    project.entrypoint = { kind: 'room', id: 'room' };
    project.assets.image = {
      id: 'image',
      label: 'Image',
      data: { ...imageAsset(), sampling: 'nearest' },
    };
    const item = defaultInteractableData('Item');
    item.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'image' } },
    };
    item.presentation.hotspots = { kind: 'none' };
    item.features.push({
      id: 'handle',
      label: 'Handle',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    item.presentation.inputRegions = [
      {
        id: 'handle-region',
        label: 'Handle',
        condition: { kind: 'always' },
        inputOrder: 5,
        target: { kind: 'owner-feature', featureId: 'handle' },
        highlight: { kind: 'default' },
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        alphaMask: { $ref: { collection: 'assets', id: 'image' } },
        maskMode: 'indexed',
        maskIndex: 2,
        hitTolerance: 4,
      },
    ];
    const record = interactableRecordSchema.parse({ id: 'item', label: 'Item', data: item });
    project.interactables.item = record;
    expect(
      interactableRecordSchema.parse(
        decodeSparseRecordYaml('interactables', encodeSparseRecordYaml('interactables', record)),
      ),
    ).toEqual(record);
    expect(
      validateHotspotAuthoringSemantics(project).filter((issue) => issue.severity === 'error'),
    ).toEqual([]);
    const result = compileAuthoringProjectValue(project);
    expect(result.ok).toBe(true);
    if (!result.ok) throw new Error(JSON.stringify(result.diagnostics));
    expect(
      result.project.definitions.interactables[0]?.presentation.inputRegions?.[0],
    ).toMatchObject({
      id: 'handle-region',
      maskMode: 'indexed',
      maskIndex: 2,
      hitTolerance: 4,
      alphaMask: { kind: 'asset', id: 'image' },
      target: { kind: 'owner-feature', featureId: 'handle' },
    });
    project.assets.image.data = { ...imageAsset(), sampling: 'linear' };
    expect(codes(project)).toContain('spatial.indexed_mask_requires_nearest');
  });
  it('round-trips additive World3D primitive meshes and local InputBoxes', () => {
    const project = createAuthoringProject();
    project.rooms.room = { id: 'room', label: 'Room', data: defaultRoomData('Room') };
    project.entrypoint = { kind: 'room', id: 'room' };
    const item = defaultInteractableData('Item');
    item.presentation.visual = null;
    item.presentation.hotspots = { kind: 'none' };
    item.presentation.mesh = { primitive: 'box', size: [2, 3, 4] };
    item.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('Item'),
        id: 'volume',
        highlight: { kind: 'none' },
        target: { kind: 'owner' },
        shape: { kind: 'box', minimum: [-1, -1.5, -2], maximum: [1, 1.5, 2] },
      },
    ];
    const record = interactableRecordSchema.parse({ id: 'item', label: 'Item', data: item });
    project.interactables.item = record;
    expect(
      interactableRecordSchema.parse(
        decodeSparseRecordYaml('interactables', encodeSparseRecordYaml('interactables', record)),
      ),
    ).toEqual(record);
    expect(
      validateHotspotAuthoringSemantics(project).filter((issue) => issue.severity === 'error'),
    ).toEqual([]);
    const result = compileAuthoringProjectValue(project);
    if (!result.ok) throw new Error(JSON.stringify(result.diagnostics));
    expect(result.project.definitions.interactables[0]?.presentation).toMatchObject({
      mesh: { primitive: 'box', size: [2, 3, 4] },
      inputRegions: [{ shape: { kind: 'box', minimum: [-1, -1.5, -2], maximum: [1, 1.5, 2] } }],
    });
    const region = record.data.presentation.inputRegions![0]!;
    region.hitTolerance = 1;
    expect(codes(project)).toContain('spatial.cross_space_interactable');
    region.hitTolerance = 0;
    delete record.data.presentation.mesh;
    expect(codes(project)).toContain('spatial.cross_space_interactable');
  });
  it('validates geometry independently from semantic Feature and Exit targets', () => {
    const project = createAuthoringProject();
    project.assets.image = { id: 'image', label: 'Image', data: imageAsset({ hasAlpha: false }) };
    const room = defaultRoomData('Room');
    room.background.asset = { $ref: { collection: 'assets', id: 'image' } };
    room.features.push({
      id: 'door',
      label: 'Door',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    room.hotspots.push({
      id: 'door-region',
      label: 'Door geometry',
      condition: { kind: 'always' },
      inputOrder: 0,
      highlight: { kind: 'default' },
      shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
      target: { kind: 'owner-feature', featureId: 'missing' },
    });
    room.hotspots.push({
      id: 'exit-region',
      label: 'Exit geometry',
      condition: { kind: 'always' },
      inputOrder: 1,
      highlight: { kind: 'none' },
      shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 0.5, height: 0.5 } },
      target: { kind: 'exit', exitId: 'foreign-exit' },
    });
    project.rooms.room = { id: 'room', label: 'Room', data: room };

    const item = defaultInteractableData('Item');
    item.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'image' } },
    };
    item.features.push({
      id: 'handle',
      label: 'Handle',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    primaryHotspot(item).target = { kind: 'owner-feature', featureId: 'missing' };
    project.interactables.item = { id: 'item', label: 'Item', data: item };

    expect(codes(project)).toEqual(
      expect.arrayContaining([
        'hotspot.authoring.target.feature-missing',
        'hotspot.authoring.exit.foreign',
        'hotspot.authoring.alpha.opaque-image',
      ]),
    );
  });

  it('allows multiple geometry regions to publish the same owner-qualified Feature target', () => {
    const project = createAuthoringProject();
    project.assets.image = { id: 'image', label: 'Image', data: imageAsset({ orientation: 6 }) };
    const item = defaultInteractableData('Coin');
    item.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'image' } },
    };
    item.features.push({
      id: 'face',
      label: 'Coin Face',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    const primary = primaryHotspot(item);
    item.presentation.hotspots = {
      kind: 'custom',
      hotspots: [
        {
          ...primary,
          id: 'front',
          target: { kind: 'owner-feature', featureId: 'face' },
          shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        },
        {
          ...primary,
          id: 'center',
          target: { kind: 'owner-feature', featureId: 'face' },
          shape: { kind: 'rect', bounds: { x: 0.25, y: 0.25, width: 0.5, height: 0.5 } },
        },
      ],
    };
    project.interactables.coin = { id: 'coin', label: 'Coin', data: item };

    expect(codes(project)).not.toContain('hotspot.authoring.target.feature-missing');
    expect(codes(project)).toContain('hotspot.authoring.image-orientation');
  });

  it('validates cross-owner Feature subject targets by owner and local Feature identity', () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Room');
    room.features.push({
      id: 'desk',
      label: 'Desk',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    room.hotspots.push({
      id: 'desk-region',
      label: 'Desk geometry',
      condition: { kind: 'always' },
      inputOrder: 0,
      highlight: { kind: 'none' },
      shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
      target: {
        kind: 'subject',
        subject: {
          kind: 'feature',
          feature: {
            ownerKind: 'interactable',
            interactable: { $ref: { registry: 'interactableInstances', id: 'box-instance' } },
            featureId: 'lid',
          },
        },
      },
    });
    project.rooms.room = { id: 'room', label: 'Room', data: room };
    expect(codes(project)).toContain('hotspot.authoring.target.feature-owner-missing');

    const box = defaultInteractableData('Box');
    box.features.push({
      id: 'lid',
      label: 'Lid',
      traits: [],
      localProperties: [],
      defaultProperties: [],
      inventories: [],
    });
    project.interactables.box = { id: 'box', label: 'Box', data: box };
    project.interactableInstances['box-instance'] = defaultInteractableInstanceData(
      'box-instance',
      'box',
    );
    expect(codes(project)).not.toContain('hotspot.authoring.target.feature-owner-missing');
    expect(codes(project)).not.toContain('hotspot.authoring.target.feature-missing');
  });

  it('permits dynamic visual-alpha Hotspots for video Animations without extra authored masks', () => {
    const project = createAuthoringProject();
    project.assets.video = {
      id: 'video',
      label: 'Video',
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/clip.mov' },
        aliases: [],
        imageMetadata: null,
      },
    };
    project.animations.clip = {
      id: 'clip',
      label: 'Clip',
      data: {
        kind: 'animation',
        canvas: { width: 128, height: 128 },
        defaultMotionId: 'motion',
        motions: [
          {
            id: 'motion',
            kind: 'video',
            video: { $ref: { collection: 'assets', id: 'video' } },
            markers: [],
            sourceRange: { startMs: 0, endMs: 2000 },
          },
        ],
      },
    };
    const item = defaultInteractableData('Clip');
    item.presentation.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'clip' } },
      motionId: null,
      playback: null,
    };
    primaryHotspot(item).target = { kind: 'none' };
    project.interactables.clip = { id: 'clip', label: 'Clip', data: item };

    const diagnostics = codes(project);
    expect(diagnostics).not.toContain('hotspot.authoring.video-alpha-unsupported');
    expect(diagnostics).not.toContain('hotspot.authoring.visual-invalid');
    expect(diagnostics).not.toContain('hotspot.authoring.source-image-required');

    // Validation must still reject an unresolved motion, not accept any video ref.
    item.presentation.visual.motionId = 'missing';
    expect(codes(project)).toContain('hotspot.authoring.visual-invalid');
  });

  it('validates hotspot highlight compatibility from the authoritative Material preset contract', () => {
    const project = createAuthoringProject();
    project.assets.image = { id: 'image', label: 'Image', data: imageAsset() };
    project.materials.hotspot = {
      id: 'hotspot',
      label: 'Hotspot',
      data: defaultMaterialData('Hotspot', 'hotspot-overlay-custom'),
    };
    const item = defaultInteractableData('Item');
    item.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'image' } },
    };
    primaryHotspot(item).highlight = {
      kind: 'material',
      materialApplication: emptyMaterialApplication('hotspot'),
    };
    project.interactables.item = { id: 'item', label: 'Item', data: item };

    expect(codes(project)).toContain('hotspot.authoring.highlight.sampler-interface');
    project.materials.hotspot.data = defaultMaterialData('Hotspot', 'hotspot-overlay-alpha');
    expect(codes(project)).not.toContain('hotspot.authoring.highlight.sampler-interface');
    expect(codes(project)).not.toContain('hotspot.authoring.highlight.uniform-interface');
    project.materials.hotspot.data = defaultMaterialData('Hotspot', 'engine-2d');
    expect(codes(project)).toContain('hotspot.authoring.highlight.material-role');
  });
});
