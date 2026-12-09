import { describe, expect, it } from 'vite-plus/test';
import { applyJsonPatch } from '@/project/json-patch';
import { toJsonValue } from '@/project/json-value';
import {
  clearGameplayInstanceArchetypeOverridesPatches,
  setGameplayInstanceArchetypePatches,
} from '@/project/archetype-operations';
import { deleteInteractableHotspot } from '@/project/hotspot-operations';
import { replaceRoomDataPatches } from '@/project/room-operations';
import {
  lowerSharedAuthoringProject,
  lowerSpatialAuthoringProject,
} from '../../shared/authoring-compiler-shared-lowering';
import {
  buildCharacterPreviewDocumentData,
  characterPreviewRevision,
} from '../../shared/project-schema/character-project';
import {
  defaultArchetypeData,
  resolveArchetypeConfiguration,
  resolveGameplayInstanceRecord,
  type ArchetypeData,
  type GameplayInstanceKind,
} from '../../shared/project-schema/authoring-archetypes';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import { defaultInteractableData } from '../../shared/project-schema/authoring-interactables';
import {
  authoringProjectSchema,
  createAuthoringProject,
  type AuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultRoomData, parseRoomData } from '../../shared/project-schema/authoring-rooms';

function addArchetype(
  project: AuthoringProject,
  id: string,
  instanceKind: GameplayInstanceKind,
  options: { base?: string; overrides?: ArchetypeData['overrides'] } = {},
) {
  const data: ArchetypeData = {
    ...defaultArchetypeData(instanceKind),
    base: options.base ? { $ref: { collection: 'archetypes', id: options.base } } : null,
    overrides: options.overrides ?? {},
  };
  project.archetypes[id] = { id, label: id, data };
}

function parsedProject(value: unknown): AuthoringProject {
  return authoringProjectSchema.parse(value);
}

function applyResult(
  project: AuthoringProject,
  patches: ReturnType<typeof setGameplayInstanceArchetypePatches>['patches'],
) {
  return parsedProject(applyJsonPatch(toJsonValue(project), patches).document);
}

describe('Archetype authoring semantics', () => {
  it('rejects retired Room spatial overrides and whole-data replacement', () => {
    const project = createAuthoringProject();
    for (const path of [
      '/data',
      '/data/background/color',
      '/data/presentationSpace',
      '/data/anchors',
      '/data/overlays',
      '/data/cast',
      '/data/interactables',
      '/data/props',
      '/data/environments',
      '/data/placements',
      '/data/hotspots',
      '/data/fallbackInteractablePlacementId',
      '/data/fallbackInteractablePlacement',
    ]) {
      addArchetype(project, 'bad-room', 'room', { overrides: { [path]: null } });
      expect(resolveArchetypeConfiguration(project, 'bad-room')).toBeNull();
    }
  });
  it('resolves one same-kind Archetype chain and overlays only explicit instance overrides', () => {
    const project = createAuthoringProject();
    addArchetype(project, 'room-base', 'room', {
      overrides: {
        '/data/displayName': 'Inherited Room',
        '/data/stages': [
          {
            inline: {
              id: 'default',
              space: 'canvas-2d',
              nodes: [
                {
                  id: 'background',
                  visualColor: '#ffffff',
                  bounds: { x: 0, y: 0, width: 1920, height: 1080 },
                },
              ],
            },
          },
        ],
      },
    });
    addArchetype(project, 'room-child', 'room', {
      base: 'room-base',
      overrides: { '/data/stages/0/inline/nodes/0/visualColor': '#102030' },
    });
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: defaultRoomData('Stale local snapshot'),
      archetype: { $ref: { collection: 'archetypes', id: 'room-child' } },
      archetypeOverrides: { '/data/displayName': 'Authored Foyer' },
      traits: [],
    };

    const archetype = resolveArchetypeConfiguration(project, 'room-child');
    const effective = resolveGameplayInstanceRecord(project, 'room', project.rooms.foyer!);

    expect(archetype?.data).toMatchObject({
      displayName: 'Inherited Room',
      stages: [{ inline: { nodes: [{ visualColor: '#102030' }] } }],
    });
    expect(effective?.data).toMatchObject({
      displayName: 'Authored Foyer',
      stages: [{ inline: { nodes: [{ visualColor: '#102030' }] } }],
    });
  });

  it('keeps Character Location/state and Interactable initial state independent from Archetypes', () => {
    const project = createAuthoringProject();
    addArchetype(project, 'hero-base', 'character', {
      overrides: { '/data/displayName': 'Inherited Hero' },
    });
    addArchetype(project, 'prop-base', 'interactable', {
      overrides: { '/data/displayName': 'Inherited Prop' },
    });
    const character = defaultCharacterData('Local Hero');
    character.initialWorldState = {
      location: { kind: 'room', room: { $ref: { collection: 'rooms', id: 'foyer' } } },
      enabled: false,
      visible: false,
    };
    project.characters.hero = {
      id: 'hero',
      label: 'Hero',
      data: character,
      archetype: { $ref: { collection: 'archetypes', id: 'hero-base' } },
      archetypeOverrides: {},
      traits: [],
    };
    const interactable = defaultInteractableData('Local Prop');
    project.interactables.prop = {
      id: 'prop',
      label: 'Prop',
      data: interactable,
      archetype: { $ref: { collection: 'archetypes', id: 'prop-base' } },
      archetypeOverrides: {},
      traits: [],
    };

    const effectiveCharacter = resolveGameplayInstanceRecord(
      project,
      'character',
      project.characters.hero!,
    );
    const effectiveInteractable = resolveGameplayInstanceRecord(
      project,
      'interactable',
      project.interactables.prop!,
    );

    expect(effectiveCharacter?.data).toMatchObject({
      displayName: 'Inherited Hero',
      initialWorldState: character.initialWorldState,
    });
    expect(effectiveInteractable?.data).toMatchObject({
      displayName: 'Inherited Prop',
    });
  });

  it('clearing overrides reveals the Archetype and detaching materializes the effective configuration', () => {
    let project = createAuthoringProject();
    addArchetype(project, 'room-base', 'room', {
      overrides: { '/data/displayName': 'Inherited Room' },
    });
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: defaultRoomData('Stale local snapshot'),
      archetype: { $ref: { collection: 'archetypes', id: 'room-base' } },
      archetypeOverrides: { '/data/displayName': 'Local Room' },
      traits: [],
    };

    const cleared = clearGameplayInstanceArchetypeOverridesPatches(project, {
      collection: 'rooms',
      entityId: 'foyer',
    });
    expect(cleared.diagnostics).toBeUndefined();
    project = parsedProject(applyJsonPatch(toJsonValue(project), cleared.patches).document);
    expect(
      resolveGameplayInstanceRecord(project, 'room', project.rooms.foyer!)?.data,
    ).toMatchObject({
      displayName: 'Inherited Room',
    });

    project.rooms.foyer!.archetypeOverrides = { '/data/displayName': 'Local Room' };
    const detached = setGameplayInstanceArchetypePatches(project, {
      collection: 'rooms',
      entityId: 'foyer',
      archetypeId: null,
    });
    expect(detached.diagnostics).toBeUndefined();
    project = applyResult(project, detached.patches);
    expect(project.rooms.foyer).toMatchObject({
      archetype: null,
      archetypeOverrides: {},
      data: { displayName: 'Local Room' },
    });

    const base = project.archetypes['room-base']!.data as ArchetypeData;
    base.overrides['/data/displayName'] = 'Changed after detach';
    expect(
      resolveGameplayInstanceRecord(project, 'room', project.rooms.foyer!)?.data,
    ).toMatchObject({
      displayName: 'Local Room',
    });
  });

  it('uses effective Character configuration in preview data and revision tracking', () => {
    const project = createAuthoringProject();
    addArchetype(project, 'hero-base', 'character', {
      overrides: { '/data/displayName': 'Inherited Hero' },
    });
    project.characters.hero = {
      id: 'hero',
      label: 'Hero',
      data: defaultCharacterData('Stale local snapshot'),
      archetype: { $ref: { collection: 'archetypes', id: 'hero-base' } },
      archetypeOverrides: {},
      traits: [],
    };

    const before = characterPreviewRevision(project, 'hero');
    expect(buildCharacterPreviewDocumentData(project, 'hero')).toMatchObject({
      displayName: 'Inherited Hero',
    });

    const archetype = project.archetypes['hero-base']!.data as ArchetypeData;
    archetype.overrides['/data/displayName'] = 'Updated Archetype Hero';
    expect(characterPreviewRevision(project, 'hero')).not.toBe(before);
    expect(buildCharacterPreviewDocumentData(project, 'hero')).toMatchObject({
      displayName: 'Updated Archetype Hero',
    });
  });

  it('routes Stage and Interactable Input Region edits through effective Archetype configuration', () => {
    let project = createAuthoringProject();
    addArchetype(project, 'room-base', 'room', {
      overrides: {
        '/data/features': [
          {
            id: 'desk-surface',
            label: 'Desk surface',
            traits: [],
            localProperties: [],
            defaultProperties: [],
            inventories: [],
          },
        ],
        '/data/stages': [
          {
            inline: {
              id: 'default',
              space: 'canvas-2d',
              nodes: [{ id: 'desk', bounds: { x: 0, y: 0, width: 20, height: 20 } }],
            },
            slotClaims: [{ node: ['desk'], placementId: 'desk-slot' }],
          },
        ],
      },
    });
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: defaultRoomData('Stale room snapshot'),
      archetype: { $ref: { collection: 'archetypes', id: 'room-base' } },
      archetypeOverrides: {},
      traits: [],
    };

    const effective = parseRoomData(
      resolveGameplayInstanceRecord(project, 'room', project.rooms.foyer!)?.data,
    )!;
    const mount = effective.stages![0]!;
    if (!('inline' in mount)) throw new Error('Expected inline Stage');
    mount.inline.nodes[0]!.transform = { position: [40, 30, 0] };
    const moved = replaceRoomDataPatches(project, { roomId: 'foyer', data: effective });
    expect(moved.diagnostics).toBeUndefined();
    project = parsedProject(applyJsonPatch(toJsonValue(project), moved.patches).document);
    expect(
      resolveGameplayInstanceRecord(project, 'room', project.rooms.foyer!)?.data,
    ).toMatchObject({
      stages: [{ inline: { nodes: [{ id: 'desk', transform: { position: [40, 30, 0] } }] } }],
    });
    expect(resolveArchetypeConfiguration(project, 'room-base')?.data).toMatchObject({
      stages: [{ inline: { nodes: [{ id: 'desk' }] } }],
    });
    expect(
      parseRoomData(resolveArchetypeConfiguration(project, 'room-base')?.data)?.stages?.[0],
    ).not.toMatchObject({ inline: { nodes: [{ transform: { position: [40, 30, 0] } }] } });

    addArchetype(project, 'prop-base', 'interactable', {
      overrides: {
        '/traits': ['template-trait'],
        '/data/presentation/inputRegions': [
          {
            id: 'primary',
            label: 'Prop',
            condition: { kind: 'always' },
            inputOrder: 0,
            highlight: { kind: 'default' },
            target: { kind: 'owner' },
            shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
            sampleVisualAlpha: true,
          },
        ],
      },
    });
    project.interactables.prop = {
      id: 'prop',
      label: 'Prop',
      data: defaultInteractableData('Stale prop snapshot'),
      archetype: { $ref: { collection: 'archetypes', id: 'prop-base' } },
      archetypeOverrides: {},
      traits: [],
    };
    const mode = deleteInteractableHotspot(project, 'prop', 'primary');
    expect(mode.diagnostics).toBeUndefined();
    project = parsedProject(applyJsonPatch(toJsonValue(project), mode.patches).document);
    expect(
      resolveGameplayInstanceRecord(project, 'interactable', project.interactables.prop!),
    ).toMatchObject({
      traits: ['template-trait'],
      data: { presentation: { inputRegions: [] } },
    });
    expect(project.interactables.prop!.archetypeOverrides).not.toHaveProperty('/traits');
    expect(resolveArchetypeConfiguration(project, 'prop-base')?.data).toMatchObject({
      presentation: { inputRegions: [expect.objectContaining({ sampleVisualAlpha: true })] },
    });
  });

  it('fully flattens effective Archetype configuration into compiled definitions', () => {
    const project = createAuthoringProject({ id: 'archetype-compile', name: 'Archetype Compile' });
    addArchetype(project, 'room-base', 'room', {
      overrides: {
        '/data/displayName': 'Compiled inherited room',
        '/data/stages': [
          {
            inline: {
              id: 'default',
              space: 'canvas-2d',
              nodes: [
                {
                  id: 'background',
                  visualColor: '#ffffff',
                  bounds: { x: 0, y: 0, width: 1920, height: 1080 },
                },
              ],
            },
          },
        ],
      },
    });
    project.rooms.start = {
      id: 'start',
      label: 'Start',
      data: defaultRoomData('Stale local snapshot'),
      archetype: { $ref: { collection: 'archetypes', id: 'room-base' } },
      archetypeOverrides: { '/data/stages/0/inline/nodes/0/visualColor': '#123456' },
      traits: [],
    };
    project.entrypoint = { kind: 'room', id: 'start' };

    const lowered = lowerSharedAuthoringProject(project);
    expect(lowered.diagnostics).toEqual([]);
    const room = lowered.draft?.definitions.rooms.find((candidate) => candidate.id === 'start');
    expect(room).toMatchObject({
      id: 'start',
      displayName: expect.objectContaining({
        markup: 'plain',
        source: expect.objectContaining({ kind: 'message' }),
      }),
    });
    expect(room).not.toHaveProperty('background');
    const spatial = lowerSpatialAuthoringProject(project);
    expect(spatial.roomStageMounts?.start).toMatchObject([
      { slotId: 'default', stage: { id: 'room:start:default' } },
    ]);
    expect(spatial.stages?.find((stage) => stage.id === 'room:start:default')).toMatchObject({
      nodes: expect.arrayContaining([
        expect.objectContaining({ id: 'background', visualColor: '#123456' }),
      ]),
    });
    expect(lowered.draft?.archetypes).toEqual([
      expect.objectContaining({
        id: 'room-base',
        instanceKind: 'room',
        configuration: expect.objectContaining({
          displayName: expect.objectContaining({
            markup: 'plain',
            source: expect.objectContaining({ kind: 'message' }),
          }),
        }),
      }),
    ]);
    expect(lowered.draft?.definitions).not.toHaveProperty('archetypes');
    expect(spatial.roomArchetypeStageMounts?.['room-base']).toMatchObject([
      { slotId: 'default', stage: { id: 'archetype:room-base:default' } },
    ]);
    expect(
      spatial.stages?.find((stage) => stage.id === 'archetype:room-base:default'),
    ).toMatchObject({
      nodes: expect.arrayContaining([
        expect.objectContaining({ id: 'background', visualColor: '#ffffff' }),
      ]),
    });
  });

  it('resolves Trait, Archetype Default, and concrete Value Property precedence', () => {
    const project = createAuthoringProject({
      id: 'property-precedence',
      name: 'Property Precedence',
    });
    project.traits.atmosphere = {
      id: 'atmosphere',
      label: 'Atmosphere',
      ownerKinds: ['room'],
      properties: [{ id: 'mood', type: 'string', nullable: false, defaultValue: 'trait' }],
    };
    addArchetype(project, 'room-base', 'room', {
      overrides: {
        '/traits': ['atmosphere'],
        '/defaultProperties': [
          { id: 'mood', type: 'string', nullable: false, defaultValue: 'base' },
        ],
      },
    });
    addArchetype(project, 'room-child', 'room', {
      base: 'room-base',
      overrides: {
        '/defaultProperties': [
          { id: 'mood', type: 'string', nullable: false, defaultValue: 'child' },
        ],
      },
    });
    project.rooms.start = {
      id: 'start',
      label: 'Start',
      data: defaultRoomData('Start'),
      archetype: { $ref: { collection: 'archetypes', id: 'room-child' } },
      archetypeOverrides: {},
      traits: [],
      localProperties: [{ id: 'mood', type: 'string', nullable: false, value: 'concrete' }],
    };
    project.entrypoint = { kind: 'room', id: 'start' };

    expect(resolveArchetypeConfiguration(project, 'room-base')?.defaultProperties).toEqual([
      expect.objectContaining({ id: 'mood', defaultValue: 'base' }),
    ]);
    expect(resolveArchetypeConfiguration(project, 'room-child')?.defaultProperties).toEqual([
      expect.objectContaining({ id: 'mood', defaultValue: 'child' }),
    ]);

    const lowered = lowerSharedAuthoringProject(project);
    expect(lowered.diagnostics).toEqual([]);
    expect(
      lowered.draft?.archetypes.find((item) => item.id === 'room-child')?.configuration,
    ).toMatchObject({
      traits: ['atmosphere'],
      properties: [expect.objectContaining({ id: 'mood', defaultValue: 'child' })],
    });
    expect(lowered.draft?.definitions.rooms.find((item) => item.id === 'start')).toMatchObject({
      traits: ['atmosphere'],
      properties: [expect.objectContaining({ id: 'mood', defaultValue: 'child' })],
      propertyAssignments: [{ propertyId: 'mood', value: 'concrete' }],
    });
  });
});
