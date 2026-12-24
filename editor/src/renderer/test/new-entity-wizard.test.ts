import { describe, expect, it } from 'vite-plus/test';
import { authoringCollectionKeys } from '../../shared/project-schema/authoring-collections';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  stageDataSchema,
  compositionDataSchema,
} from '../../shared/project-schema/authoring-spatial';
import {
  assertNewEntityWizardCoverage,
  newEntityWizardCollectionKeys,
  newEntityWizardDefinition,
  newEntityWizardDefinitions,
  newEntityWizardExcludedCollections,
} from '@/wizard/new-entity/registry';
import type { NewEntityWizardDraft } from '@/wizard/new-entity/types/common';

function draft(
  collection: NewEntityWizardDraft['basics']['collection'],
  options: NewEntityWizardDraft['options'] = {},
): NewEntityWizardDraft {
  return {
    basics: {
      collection,
      entityId: `new-${collection}`,
      label: `New ${collection}`,
      description: '',
      tags: [],
      color: '',
    },
    options,
  };
}

describe('new entity wizard registry', () => {
  it('covers every wizard-enabled authoring collection', () => {
    expect(assertNewEntityWizardCoverage()).toEqual([]);
    expect(
      new Set(
        newEntityWizardCollectionKeys.map(
          (collection) => newEntityWizardDefinition(collection).collection,
        ),
      ),
    ).toEqual(new Set(newEntityWizardCollectionKeys));
  });

  it('excludes records that should use dedicated flows instead of the generic wizard', () => {
    expect(newEntityWizardExcludedCollections).toEqual(['assets', 'variables', 'tests']);
    expect(newEntityWizardDefinitions.map((definition) => definition.collection)).not.toContain(
      'assets',
    );
    expect(newEntityWizardDefinitions.map((definition) => definition.collection)).not.toContain(
      'variables',
    );
    expect(newEntityWizardDefinitions.map((definition) => definition.collection)).not.toContain(
      'tests',
    );
    expect(newEntityWizardCollectionKeys).toEqual(
      authoringCollectionKeys.filter(
        (collection) => !newEntityWizardExcludedCollections.includes(collection as never),
      ),
    );
  });

  it.each(['canvas-2d', 'world-3d'] as const)('creates a usable %s Stage, not a Room', (space) => {
    const definition = newEntityWizardDefinition('stages');
    const data = stageDataSchema.parse(
      definition.buildPayload({
        project: createAuthoringProject(),
        draft: draft('stages', { space }),
      }).data,
    );
    expect(data.space).toBe(space);
    expect(data.nodes[0]?.camera?.projection).toBe(
      space === 'canvas-2d' ? 'canvas-2d' : 'perspective-3d',
    );
    expect(data.outputs).toEqual([
      { camera: { compositionInstances: [], terminal: ['camera'] }, target: { kind: 'viewport' } },
    ]);
    expect(data.nodes.flatMap((node) => (node.light ? [node.light.kind] : []))).toEqual(
      space === 'world-3d' ? ['hemisphere', 'directional'] : [],
    );
  });

  it('allows a new World3D Stage to opt out of default lighting', () => {
    const project = createAuthoringProject();
    const definition = newEntityWizardDefinition('stages');
    expect(definition.defaultOptions?.(project)).toEqual({ space: 'canvas-2d', seedLights: true });
    const data = stageDataSchema.parse(
      definition.buildPayload({
        project,
        draft: draft('stages', { space: 'world-3d', seedLights: false }),
      }).data,
    );
    expect(data.nodes).toHaveLength(1);
    expect(data.nodes[0]?.camera?.projection).toBe('perspective-3d');
  });

  it('creates an empty typed Composition for basic node authoring', () => {
    const data = newEntityWizardDefinition('compositions').buildPayload({
      project: createAuthoringProject(),
      draft: draft('compositions'),
    }).data;
    expect(compositionDataSchema.parse(data)).toEqual({ kind: 'composition', nodes: [] });
  });

  it('defaults new Layouts to the stateful document starter', () => {
    const project = createAuthoringProject();
    const definition = newEntityWizardDefinition('layouts');
    expect(definition.defaultOptions?.(project)).toEqual({ layoutKind: 'document' });
    const payload = definition.buildPayload({
      project,
      draft: draft('layouts', { layoutKind: 'document' }),
    });
    expect(payload.data).toMatchObject({
      layoutKind: 'document',
      contract: {
        state: {
          type: 'object',
          defaultValue: { saved_count: 0 },
        },
      },
    });
  });

  it('builds preset-backed Material data without project shader records', () => {
    const project = createAuthoringProject();
    const payload = newEntityWizardDefinition('materials').buildPayload({
      project,
      draft: draft('materials', {
        preset: 'hotspot-overlay-alpha',
        previewGeometry: 'sprite',
        previewBackground: 'dark',
      }),
    });
    expect(payload.data).toMatchObject({
      kind: 'material',
      base: { kind: 'preset', preset: 'hotspot-overlay-alpha' },
      preview: { geometry: 'sprite', background: 'dark' },
    });
    expect(payload.data).not.toHaveProperty('shader.$ref');
  });

  it('builds room data with visual defaults', () => {
    const project = createAuthoringProject();
    const payload = newEntityWizardDefinition('rooms').buildPayload({
      project,
      draft: draft('rooms', {
        backgroundAssetId: 'foyer-image',
        materialId: 'painted',
        fit: 'contain',
        description: 'A quiet foyer.',
      }),
    });
    expect(payload.data).toMatchObject({
      kind: 'room',
      stages: [
        {
          inline: {
            background: {
              visual: {
                kind: 'image',
                image: { $ref: { collection: 'assets', id: 'foyer-image' } },
              },
              materialApplication: {
                material: { $ref: { collection: 'materials', id: 'painted' } },
                parameters: {},
                textures: {},
              },
            },
          },
        },
      ],
      description: { source: { kind: 'inline', text: 'A quiet foyer.' } },
    });
  });

  it('builds dialogue data with speaker and initial line', () => {
    const project = createAuthoringProject();
    const payload = newEntityWizardDefinition('dialogues').buildPayload({
      project,
      draft: draft('dialogues', { speakerId: 'ada', lineText: 'Hello.' }),
    });
    expect(payload.data).toMatchObject({
      defaultSpeaker: { $ref: { collection: 'characters', id: 'ada' } },
      blocks: [
        {
          defaultSpeaker: { $ref: { collection: 'characters', id: 'ada' } },
          segments: [
            {
              speaker: { $ref: { collection: 'characters', id: 'ada' } },
              text: { source: { kind: 'inline', text: 'Hello.' } },
            },
          ],
        },
      ],
    });
  });

  it('creates typed entity records without placeholder payloads', () => {
    const project = createAuthoringProject();
    const interactableDefinition = newEntityWizardDefinition('interactables');
    expect(interactableDefinition.supportLevel).toBe('typed');
    expect(interactableDefinition.basicFields).toBe('identity-only');
    expect(
      interactableDefinition.buildPayload({
        project,
        draft: draft('interactables'),
      }),
    ).toMatchObject({
      data: {
        kind: 'interactable',
        presentation: { visual: null, inputRegions: [] },
      },
    });
    project.assets.key = {
      id: 'key',
      label: 'Key Sprite',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/key.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1,
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 1, height: 1, hasAlpha: true, orientation: 1 },
      },
    };
    expect(
      interactableDefinition.buildPayload({
        project,
        draft: draft('interactables', { spriteId: 'key' }),
      }),
    ).toMatchObject({
      data: {
        presentation: {
          visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'key' } } },
          inputRegions: [expect.objectContaining({ sampleVisualAlpha: true })],
        },
      },
    });
    expect(newEntityWizardDefinition('verbs').supportLevel).toBe('typed');
    expect(newEntityWizardDefinition('interactions').supportLevel).toBe('typed');
    expect(newEntityWizardDefinition('maps').supportLevel).toBe('typed');
    expect(newEntityWizardDefinition('scripts').supportLevel).toBe('typed');
    expect(
      newEntityWizardDefinition('scripts').buildPayload({ project, draft: draft('scripts') }),
    ).toEqual({
      data: {
        kind: 'script-module',
        source: { kind: 'project-file', path: `scripts/${draft('scripts').basics.entityId}.lua` },
      },
    });
  });
});
