import { describe, expect, it } from 'vite-plus/test';
import {
  compositionRecordSchema,
  roomRecordSchema,
  stageRecordSchema,
} from '../../shared/project-schema/authoring-records';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { compileAuthoringProjectValue } from '../../shared/authoring-compiler-lowering';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';

const stageSource = `id: classroom-3d
label: Classroom
data:
  space: world-3d
  nodes:
    - id: main-cam
      transform: { position: [0, 1.5, 4], rotationDeg: [0, 0, 0] }
      camera: { projection: perspective-3d, fovDeg: 50, near: 0.1, far: 100 }
    - id: desk-box
      mesh: { primitive: box, size: [1, 1, 1], texture: desk-tex }
      inputRegion: { shape: bounds, target: { kind: feature, room: classroom, feature: desk } }
    - id: lantern-a
      composition: hanging-lantern
      children:
        - id: light
          visual: { kind: image, image: lantern-sprite }
`;

describe('spatial authoring source', () => {
  it('round-trips Stage nodes, typed references, and recursive children', () => {
    const stage = stageRecordSchema.parse(decodeSparseRecordYaml('stages', stageSource));
    expect(stage.data.nodes[1]?.mesh?.texture).toEqual({
      $ref: { collection: 'assets', id: 'desk-tex' },
    });
    expect(stage.data.nodes[2]?.composition).toEqual({
      $ref: { collection: 'compositions', id: 'hanging-lantern' },
    });
    expect(stage.data.nodes[2]?.children?.[0]?.visual).toEqual({
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'lantern-sprite' } },
    });
    const encoded = encodeSparseRecordYaml('stages', stage);
    expect(encoded).not.toContain('$ref');
    expect(stageRecordSchema.parse(decodeSparseRecordYaml('stages', encoded))).toEqual(stage);
  });

  it('admits Composition records without treating them as Stages', () => {
    const source =
      'id: lantern\nlabel: Lantern\ndata:\n  nodes:\n    - id: body\n      visual: { kind: image, image: lantern-sprite }\n';
    const composition = compositionRecordSchema.parse(
      decodeSparseRecordYaml('compositions', source),
    );
    expect(composition.data.kind).toBe('composition');
    expect(
      compositionRecordSchema.parse(
        decodeSparseRecordYaml('compositions', encodeSparseRecordYaml('compositions', composition)),
      ),
    ).toEqual(composition);
    expect(stageRecordSchema.safeParse(composition).success).toBe(false);
  });

  it('preserves the distinction between absent mounts and ordered explicit mounts', () => {
    const legacy = { id: 'classroom', label: 'Classroom', data: defaultRoomData('Classroom') };
    const source = encodeSparseRecordYaml('rooms', legacy);
    expect(
      roomRecordSchema.parse(decodeSparseRecordYaml('rooms', source)).data.stages,
    ).toBeUndefined();
    const mounted = roomRecordSchema.parse(
      decodeSparseRecordYaml(
        'rooms',
        source +
          '  stages:\n    - { slotId: world, stage: classroom-3d }\n    - { slotId: foreground, stage: classroom-fg }\n',
      ),
    );
    expect(mounted.data.stages?.map((mount) => mount.slotId)).toEqual(['world', 'foreground']);
    expect(
      roomRecordSchema.parse(
        decodeSparseRecordYaml('rooms', encodeSparseRecordYaml('rooms', mounted)),
      ),
    ).toEqual(mounted);
  });

  it('rejects unknown fields rather than silently stripping them', () => {
    expect(
      stageRecordSchema.safeParse(
        decodeSparseRecordYaml(
          'stages',
          stageSource.replace('primitive: box', 'primitive: sphere'),
        ),
      ).success,
    ).toBe(false);
    expect(
      stageRecordSchema.safeParse(
        decodeSparseRecordYaml(
          'stages',
          stageSource.replace('id: desk-box', 'id: desk-box\n      unknown: true'),
        ),
      ).success,
    ).toBe(false);
  });

  it('fails closed rather than publishing a legacy wire that discards a Stage', () => {
    const project = createAuthoringProject();
    project.stages['classroom-3d'] = stageRecordSchema.parse(
      decodeSparseRecordYaml('stages', stageSource),
    );
    const result = compileAuthoringProjectValue(project);
    expect(result.ok).toBe(false);
    expect(result.diagnostics).toEqual(
      expect.arrayContaining([expect.objectContaining({ code: 'COMPILER_SPATIAL_UNAVAILABLE' })]),
    );
  });
});
