import { describe, expect, it } from 'vite-plus/test';
import { spawnSync } from 'node:child_process';
import path from 'node:path';
import { cpSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { PSEUDO_PREVIEW_LOCALE, pseudoLocalizeText } from '../../shared/pseudo-localization';
import { defaultArchetypeData } from '../../shared/project-schema/authoring-archetypes';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import {
  authoringProjectSchema,
  createAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { effectivePreviewLocale } from '../../shared/preview-locale';
import {
  focusedRoomIdentityAndVisitSchema,
  focusedRoomWorldDefinitionSchema,
  focusedRoomUiDefinitionSchema,
  focusedRoomLayoutDefinitionSchema,
  focusedLuaAdmissionSchema,
  focusedRoomQueryStateSchema,
  focusedRoomCompositionDefinitionSchema,
  roomPreviewDocumentSchema,
} from '../../shared/project-schema/room-preview';
import { defaultRoomData, type RoomData } from '../../shared/project-schema/authoring-rooms';
import type {
  RoomInlineStageMount,
  StageNodeData,
} from '../../shared/project-schema/authoring-spatial';

function inlineMount(room: RoomData): RoomInlineStageMount {
  const mount = room.stages?.[0];
  if (!mount || !('inline' in mount)) throw new Error('Expected inline Stage fixture');
  return mount;
}

function slotNode(room: RoomData, id = 'door'): StageNodeData {
  const node = inlineMount(room).inline.nodes.find((node) => node.id === id);
  if (!node) throw new Error('Missing Stage fixture node ' + id);
  return node;
}

function addBackground(room: RoomData, node: Omit<StageNodeData, 'id'>) {
  inlineMount(room).inline.background = {
    bounds: { x: 0, y: 0, width: 1920, height: 1080 },
    ...node,
  };
}
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultVariableData } from '../../shared/project-schema/authoring-variables';
import { defaultScriptModuleData } from '../../shared/project-schema/authoring-script-modules';
import {
  nativeFocusedWitness,
  prepareDetachedFocusedFixture,
} from '../test-support/native-focused-document-fixture';
import { testTranslation } from './fixtures/localization-workflow';

function fixture() {
  const project = createAuthoringProject({ id: 'focused-room', name: 'Focused Room' });
  const room = defaultRoomData('Bedroom');
  room.description = {
    markup: 'plain',
    source: { kind: 'localized', key: 'room.bedroom.description' },
  };
  room.stages = [
    {
      inline: {
        id: 'default',
        space: 'canvas-2d',
        nodes: [
          { id: 'door', bounds: { x: 192, y: 216, width: 576, height: 432 } },
          { id: 'actor-anchor', transform: { position: [480, 648, 0] }, painterOrder: 1 },
        ],
      },
      slotClaims: [
        {
          node: ['door'],
          placementId: 'door',
          label: { markup: 'plain', source: { kind: 'inline', text: 'Door' } },
          occupants: [
            {
              id: 'key',
              interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
              condition: { kind: 'always' },
              visible: true,
            },
          ],
        },
      ],
    },
  ];
  project.rooms.bedroom = { id: 'bedroom', label: 'Bedroom record', data: room };
  project.localization.messages['018f4f8c-9b5d-7ae2-9b36-4c8af613f040'] = {
    kind: 'named',
    key: 'room.bedroom.description',
    source: 'A quiet bedroom.',
  };

  const character = defaultCharacterData('Alice');
  character.initialWorldState.location = {
    kind: 'room',
    room: { $ref: { collection: 'rooms', id: 'bedroom' } },
  };
  project.characters.alice = { id: 'alice', label: 'Alice', data: character };

  const interactable = defaultInteractableData('Key');
  project.interactables.key = { id: 'key', label: 'Key', data: interactable };
  project.interactableInstances.key = defaultInteractableInstanceData('key', 'key', {
    kind: 'room',
    room: { $ref: { collection: 'rooms', id: 'bedroom' } },
  });
  return project;
}

async function build(project = fixture()) {
  const result = prepareDetachedFocusedFixture(project, 'room', 'bedroom');
  return { ...result, data: roomPreviewDocumentSchema.parse(result.data) };
}

const nativeRoomWitness = nativeFocusedWitness;
function nativeRoomProjection(project: ReturnType<typeof fixture>, layoutDocuments?: unknown[]) {
  const normalized = authoringProjectSchema.parse(project);
  const result = spawnSync(path.resolve(nativeRoomWitness!), ['--room-projection-witness'], {
    input: JSON.stringify({
      project: normalized,
      roomId: 'bedroom',
      locale: effectivePreviewLocale(normalized),
      layoutDocuments,
    }),
    encoding: 'utf8',
  });
  expect(result.status, result.stderr).toBe(0);
  const reply = JSON.parse(result.stdout);
  return {
    room: focusedRoomIdentityAndVisitSchema.parse(reply.room),
    world: focusedRoomWorldDefinitionSchema.parse(reply.world),
    ui: focusedRoomUiDefinitionSchema.parse(reply.ui),
    animationIds: reply.animationIds,
    conditionVariableIds: reply.conditionVariableIds,
    layouts:
      reply.layouts === undefined
        ? undefined
        : focusedRoomLayoutDefinitionSchema.array().parse(reply.layouts),
  };
}

describe.skipIf(!nativeRoomWitness)('native interactive Room semantic projection', () => {
  it.each(['fr', PSEUDO_PREVIEW_LOCALE])('lowers managed Room Lua Messages in %s', (locale) => {
    const project = fixture();
    const id = '11111111-1111-4111-8111-111111111111';
    project.localization.messages[id] = {
      kind: 'named',
      key: 'ui.preview-message',
      source: 'Preview message',
    };
    project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
    project.localization.translations.fr = { [id]: testTranslation('Message aperçu') };
    project.rooms.bedroom!.data.description = {
      markup: 'plain',
      source: { kind: 'lua-expression', source: 'return Text.msg("ui.preview-message")' },
    };
    const witness = spawnSync(path.resolve(nativeRoomWitness!), ['--room-projection-witness'], {
      input: JSON.stringify({
        project: authoringProjectSchema.parse(project),
        roomId: 'bedroom',
        locale,
        managedLua: true,
      }),
      encoding: 'utf8',
    });
    expect(witness.status, witness.stderr).toBe(0);
    const source = focusedRoomUiDefinitionSchema.parse(JSON.parse(witness.stdout).ui).description
      .source;
    expect(source.kind).toBe('lua-expression');
    if (source.kind !== 'lua-expression') throw new Error('Expected managed Lua.');
    expect(source.source).toContain('local Text=setmetatable');
    expect(source.source).toContain('Text.__message(');
    expect(source.source).toContain(
      locale === 'fr' ? 'Message aperçu' : pseudoLocalizeText('Preview message').text,
    );
    expect(source.source).not.toContain('ui.preview-message');
    expect(source.source).not.toContain('Preview message');
  });

  it.skipIf(!process.env.NOVELTEA_FFMPEG)(
    'prepares a complete inline Canvas Stage Room with composition and video resources',
    () => {
      const result = spawnSync(
        path.resolve(nativeRoomWitness!),
        [
          '--room-document-witness',
          path.resolve('../tests/projects/feature-lab'),
          'world-composition',
          'en',
        ],
        { encoding: 'utf8', timeout: 120_000 },
      );
      expect(result.status, result.stderr).toBe(0);
      const reply = JSON.parse(result.stdout);
      const document = roomPreviewDocumentSchema.parse(reply.data);
      expect(document.spatial.mounts).toHaveLength(1);
      expect(document.composition?.exportName).toBe('compose_world_lab');
      expect(document.composition?.source.kind).toBe('inline');
      if (document.composition?.source.kind === 'inline') {
        expect(document.composition.source.text).toContain('__nt_factories["notice-board"]');
        expect(document.composition.source.text).not.toContain(
          '__nt_factories["notice-board-hooks"]',
        );
      }
      expect(document.luaAdmission.variableIds).toContain('world-composition-enabled');
      expect(document.luaAdmission.compositionDraftCharacterIds).toEqual([]);
      expect(document.spatial.animations).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            id: 'opaque-color-loop',
            motions: expect.arrayContaining([
              expect.objectContaining({
                kind: 'video',
                video: { kind: 'asset', id: 'opaque-colors' },
              }),
            ]),
          }),
        ]),
      );
      expect(document.spatial.preparedVideos).toEqual(
        expect.arrayContaining([expect.objectContaining({ assetId: 'opaque-colors' })]),
      );
      expect(reply.resources).toContainEqual(
        expect.objectContaining({ sourceKind: 'prepared-media', kind: 'video' }),
      );
      expect(document.layouts.some((layout) => layout.mount.kind === 'room-placement')).toBe(true);
    },
    120_000,
  );
  it('admits only scoped literal queries and uses the selected compose source', () => {
    const project = fixture();
    for (const id of [
      'read-flag',
      'condition-flag',
      'unrelated-flag',
      'comment-flag',
      'explicit-flag',
    ]) {
      project.variables[id] = { id, label: id, data: defaultVariableData() };
    }
    const room = project.rooms.bedroom!.data;
    room.description = {
      markup: 'plain',
      source: {
        kind: 'lua-expression',
        source: 'local key = "explicit-" .. "flag"; return tostring(Game.prop(key))',
        additionalDependencies: {
          targets: [{ kind: 'record', collection: 'variables', id: 'explicit-flag' }],
        },
      },
    };
    inlineMount(room).slotClaims![0]!.occupants![0]!.condition = {
      kind: 'variable-comparison',
      variable: { $ref: { collection: 'variables', id: 'condition-flag' } },
      operator: 'truthy',
    };
    inlineMount(room).inline.cast = [
      {
        id: 'actor',
        character: { $ref: { collection: 'characters', id: 'alice' } },
        condition: { kind: 'always' },
        node: ['actor-anchor'],
        visible: true,
      },
    ];
    const sources: Record<string, string> = {};
    const script = (id: string, source: string) => {
      const data = defaultScriptModuleData(id);
      sources[data.source.path] = source;
      return {
        id,
        label: id,
        data,
      };
    };
    project.scripts.bootstrap = script(
      'bootstrap',
      "hooks.register('room', 'resolve', '*', 'fallback', 'compose')",
    );
    project.scripts.fallback = script(
      'fallback',
      "return {compose=function() Game.prop('unrelated-flag') end}",
    );
    project.scripts.compose = script(
      'compose',
      "-- Game.prop('comment-flag')\n" +
        "return {compose=function(_, presentation) local v=Game.prop('read-flag'); " +
        "presentation.set_character_visible('alice', v); " +
        "local s='unrelated-flag'; end}",
    );
    room.scriptHooks = [
      {
        hook: 'resolve',
        handler: { module: { $ref: { collection: 'scripts', id: 'compose' } }, export: 'compose' },
      },
    ];
    project.interactables.key!.defaultProperties = [
      {
        id: 'heat',
        label: 'Heat',
        type: 'number',
        nullable: false,
        defaultValue: 0.25,
      },
    ];
    project.interactableInstances.key!.localProperties = [
      {
        id: 'heat',
        label: 'Heat',
        type: 'number',
        nullable: false,
        value: 0.75,
      },
    ];
    project.interactableInstances.key!.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'specialized' } },
      parameters: { u_heat: { type: 'float', source: { kind: 'property', property: 'heat' } } },
      textures: {},
    };
    const result = spawnSync(path.resolve(nativeRoomWitness!), ['--room-projection-witness'], {
      input: JSON.stringify({
        project: authoringProjectSchema.parse(project),
        roomId: 'bedroom',
        locale: 'en',
        execution: true,
        sources,
      }),
      encoding: 'utf8',
    });
    expect(result.status, result.stderr).toBe(0);
    const reply = JSON.parse(result.stdout);
    const admission = focusedLuaAdmissionSchema.parse(reply.luaAdmission);
    const state = focusedRoomQueryStateSchema.parse(reply.queryState);
    expect(focusedRoomCompositionDefinitionSchema.parse(reply.composition).moduleId).toBe(
      'compose',
    );
    expect(admission.variableIds).toEqual(['explicit-flag', 'read-flag']);
    expect(state.variables.map((v) => v.id)).toEqual([
      'condition-flag',
      'explicit-flag',
      'read-flag',
    ]);
    expect(admission.compositionDraftCharacterIds).toEqual(['alice']);
    expect(admission.definitions).toEqual([
      { collection: 'characters', id: 'alice' },
      { collection: 'interactables', id: 'key' },
    ]);
    expect(state.properties).toEqual([
      {
        ownerKind: 'interactable',
        ownerId: 'key',
        propertyId: 'heat',
        result: { kind: 'value', value: 0.75 },
      },
    ]);
  });

  it('admits queries from reachable external RML templates and typed local identities only', () => {
    const project = fixture();
    for (const id of ['template-read', 'script-read', 'unused-template-read', 'undeclared-read']) {
      project.variables[id] = { id, label: id, data: defaultVariableData() };
    }
    project.characters.alice!.localProperties = [
      { id: 'trust', label: 'Trust', type: 'number', nullable: false, value: 7 },
      { id: 'secret', label: 'Secret', type: 'number', nullable: false, value: 11 },
    ];
    const asset = (id: string) => ({
      id,
      label: id,
      data: {
        kind: 'text' as const,
        source: { type: 'project-file' as const, path: `assets/ui/${id}.rml` },
        aliases: [],
        imageMetadata: null,
        attachments: [],
      },
    });
    for (const id of ['document', 'shell', 'nested', 'unused']) project.assets[id] = asset(id);
    const ref = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
    const overlay = defaultLayoutData('Overlay', 'document');
    overlay.target = 'room-overlay';
    overlay.rml = { sourceMode: 'asset', sourceText: '', sourceAsset: ref('document') };
    overlay.dependencies.templates = [ref('shell'), ref('nested'), ref('unused')];
    overlay.dependencies.scripts = ['scripts/overlay.lua'];
    project.layouts.overlay = { id: 'overlay', label: 'Overlay', data: overlay };
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'status',
      visible: true,
      canvasLayout: {
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        mode: 'screen',
        condition: { kind: 'always' },
        order: 3,
      },
    });
    const sources = {
      'assets/ui/document.rml':
        '<rml><head><link type="text/template" href="project:/assets/ui/shell.rml"/></head><body template="shell" /></rml>',
      'assets/ui/shell.rml':
        '<template name="shell"><head><link type="text/template" href="nested.rml"/></head><body/></template>',
      'assets/ui/nested.rml':
        '<template name="nested"><head><script src="project:/scripts/overlay.lua"/></head><body><button onclick="Game.prop(\'template-read\')" /></body></template>',
      'assets/ui/unused.rml':
        '<template name="unused"><body><button onclick="Game.prop(\'unused-template-read\')" /></body></template>',
      'scripts/overlay.lua':
        'local actor = assert(noveltea.project.character("alice")); local trust = actor:prop("trust"); local v = Game.prop("script-read"); local other = noveltea.project.character("alice"); other = nil; other:prop("secret"); local note = "undeclared-read"',
    };
    const witness = spawnSync(path.resolve(nativeRoomWitness!), ['--room-projection-witness'], {
      input: JSON.stringify({
        project: authoringProjectSchema.parse(project),
        roomId: 'bedroom',
        locale: 'en',
        execution: true,
        sources,
      }),
      encoding: 'utf8',
    });
    expect(witness.status, witness.stderr).toBe(0);
    const reply = JSON.parse(witness.stdout);
    expect(reply.executableRmlLayouts).toEqual(['overlay']);
    const admission = focusedLuaAdmissionSchema.parse(reply.luaAdmission);
    expect(admission.variableIds).toEqual(['script-read', 'template-read']);
    expect(admission.properties).toEqual([
      { ownerKind: 'character', ownerId: 'alice', propertyId: 'trust' },
    ]);
    expect(focusedRoomQueryStateSchema.parse(reply.queryState).properties).toEqual([
      {
        ownerKind: 'character',
        ownerId: 'alice',
        propertyId: 'trust',
        result: { kind: 'value', value: 7 },
      },
    ]);
  });

  it.each(['spatial-reference-a', 'spatial-reference-b'])(
    'prepares a complete native interactive Room document for %s',
    (fixtureName) => {
      const result = spawnSync(
        path.resolve(nativeRoomWitness!),
        [
          '--room-document-witness',
          path.resolve('../tests/projects', fixtureName),
          'hall',
          PSEUDO_PREVIEW_LOCALE,
        ],
        { encoding: 'utf8', timeout: 60_000 },
      );
      expect(result.status, result.stderr).toBe(0);
      const reply = JSON.parse(result.stdout);
      const room = roomPreviewDocumentSchema.parse(reply.data);
      expect(reply.kind).toBe('room-preview');
      expect(room.room.displayName).toBe(pseudoLocalizeText('Room hall').text);
      expect(room.spatial?.mounts.length).toBeGreaterThan(0);
      expect(room.layouts[0]?.source.kind).toBe('builtin-game-hud');
      expect(reply.data).not.toHaveProperty('staticProject');
    },
    60_000,
  );
  it.each(['en', 'fr-CA', PSEUDO_PREVIEW_LOCALE])(
    'matches native Room semantic projection and full host document in %s',
    async (locale) => {
      const project = fixture();
      project.localization.locales.fr = { supported: false, parentLocale: null, fontStack: null };
      project.localization.locales['fr-CA'] = {
        supported: true,
        parentLocale: 'fr',
        fontStack: null,
      };
      project.localization.translations.fr = {
        '018f4f8c-9b5d-7ae2-9b36-4c8af613f040': testTranslation('Une chambre calme.'),
      };
      project.editor.previewLocale = locale;
      const prepared = await build(project);
      const native = nativeRoomProjection(project);
      expect(native.room).toEqual(prepared.data.room);
      expect(native.world).toEqual(prepared.data.world);
      expect(native.ui).toEqual(prepared.data.ui);
    },
  );

  it('resolves the effective Archetype and keeps condition Variables distinct from Lua admission', async () => {
    const project = fixture();
    const inherited = structuredClone(project.rooms.bedroom!.data);
    inherited.displayName = 'Inherited Bedroom';
    slotNode(inherited).bounds = { x: 768, y: 324, width: 384, height: 270 };
    project.archetypes['room-base'] = {
      id: 'room-base',
      label: 'Room Base',
      data: {
        ...defaultArchetypeData('room'),
        overrides: {
          '/data/displayName': inherited.displayName,
          '/data/stages': inherited.stages,
        },
      },
    };
    project.rooms.bedroom!.archetype = { $ref: { collection: 'archetypes', id: 'room-base' } };
    project.rooms.bedroom!.archetypeOverrides = {};
    project.rooms.bedroom!.data.displayName = 'Stale local Bedroom';
    const prepared = await build(project);
    const native = nativeRoomProjection(project);
    expect(native.room).toEqual(prepared.data.room);
    expect(native.world).toEqual(prepared.data.world);
    expect(native.ui).toEqual(prepared.data.ui);
    expect(native.conditionVariableIds).toEqual([]);
  });

  it('projects additive Interactable Input Region geometry, including decorative regions', () => {
    const project = fixture();
    project.assets['key-image'] = {
      id: 'key-image',
      label: 'Key image',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/key.png' },
        aliases: [],
        imageMetadata: { width: 64, height: 32, hasAlpha: true, orientation: 1 },
        sampling: 'nearest',
      },
    };
    const key = defaultInteractableData('Key');
    key.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'key-image' } },
    };
    key.presentation.inputRegions = [];
    const bounds = { x: 0, y: 0, width: 1, height: 1 };
    const polygon = [
      { x: 0, y: 0 },
      { x: 1, y: 0 },
      { x: 0, y: 1 },
    ];
    key.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('Key'),
        id: 'decorative',
        target: { kind: 'none' },
        highlight: { kind: 'none' },
        shape: { kind: 'rect', bounds },
        polygon,
        alphaMask: { $ref: { collection: 'assets', id: 'key-image' } },
        maskMode: 'indexed',
        maskIndex: 4,
        hitTolerance: 6,
      },
    ];
    project.interactables.key!.data = key;
    const native = nativeRoomProjection(project);
    expect(native.world.inputRegions).toEqual([
      expect.objectContaining({
        ownerKind: 'interactable',
        ownerId: 'key',
        occurrenceId: 'key',
        hotspotId: 'decorative',
        target: { kind: 'none' },
        inputRegion: {
          shape: { kind: 'rect', bounds, motionTracks: [] },
          polygon,
          alphaMask: 'key-image',
          maskMode: 'indexed',
          maskIndex: 4,
          hitTolerance: 6,
        },
      }),
    ]);
  });

  it('projects Room mounts from the prepared Layout catalog without leaking standalone sample state', async () => {
    const project = fixture();
    const overlay = defaultLayoutData('Overlay', 'document');
    overlay.target = 'room-overlay';
    overlay.rml.sourceText =
      '<rml><head></head><body><nt-tr>Open <em>door</em>.</nt-tr></body></rml>';
    overlay.lua.sourceText = 'return {}';
    overlay.script.enabled = true;
    project.layouts.overlay = { id: 'overlay', label: 'Overlay', data: overlay };
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'status',
      visible: true,
      canvasLayout: {
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        mode: 'screen',
        condition: { kind: 'always' },
        order: 3,
      },
    });
    project.editor.previewLocale = PSEUDO_PREVIEW_LOCALE;
    const prepared = await build(project);
    const layout = prepareDetachedFocusedFixture(project, 'layout', 'overlay');
    const native = nativeRoomProjection(project, [layout.data]);
    expect(native.layouts).toEqual(prepared.data.layouts);
    expect(native.layouts?.[1]).not.toHaveProperty('sampleState');
  });

  it.each([
    ['world-composition', 1, 3, 3],
    ['hotspots-and-cursors', 0, 2, 7],
  ] as const)(
    'projects the real Feature Lab %s Room from native source admission',
    (roomId, cast, occurrences, hotspots) => {
      const result = spawnSync(
        path.resolve(nativeRoomWitness!),
        ['--room-semantics-witness', path.resolve('../tests/projects/feature-lab'), roomId, 'en'],
        { encoding: 'utf8', timeout: 60_000 },
      );
      expect(result.status, result.stderr).toBe(0);
      const reply = JSON.parse(result.stdout);
      const world = focusedRoomWorldDefinitionSchema.parse(reply.world);
      expect(world.cast).toHaveLength(cast);
      expect(world.interactables).toHaveLength(occurrences);
      expect(world.inputRegions).toHaveLength(hotspots);
      expect(reply.animationIds).toEqual(
        roomId === 'hotspots-and-cursors' ? ['alpha-occupancy-loop', 'custom-board-loop'] : [],
      );
      expect(reply.layoutMounts[0].instanceId).toBe('game-hud');
      expect(focusedRoomIdentityAndVisitSchema.parse(reply.room).roomId).toBe(roomId);
      expect(focusedRoomUiDefinitionSchema.safeParse(reply.ui).success).toBe(true);
    },
    60_000,
  );
});

it.skipIf(!nativeRoomWitness)(
  'builds explicit Room stacks without losing mount slots or Room metadata',
  async () => {
    const project = fixture();
    const room = defaultRoomData('Bedroom');
    project.assets.shared = {
      id: 'shared',
      label: 'Shared image',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/shared.png' },
        aliases: [],
        imageMetadata: { width: 64, height: 64, hasAlpha: true, orientation: 1 },
      },
    };
    room.stages = [
      { slotId: 'back', stage: { $ref: { collection: 'stages', id: 'canvas' } } },
      { slotId: 'middle', stage: { $ref: { collection: 'stages', id: 'world' } } },
      { slotId: 'front', stage: { $ref: { collection: 'stages', id: 'canvas' } } },
    ];
    project.stages.canvas = {
      id: 'canvas',
      label: 'Canvas',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'camera', camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] } },
          {
            id: 'sprite',
            bounds: { x: 0, y: 0, width: 64, height: 64 },
            visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'shared' } } },
            inputRegion: { shape: 'bounds', sampleVisualAlpha: true },
          },
        ],
      },
    };
    project.stages.world = {
      id: 'world',
      label: 'World',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ id: 'camera', camera: { projection: 'perspective-3d' } }],
      },
    };
    project.rooms.bedroom = { ...project.rooms.bedroom!, data: room };
    const buildDocument = () => build(project);
    const stacked = await buildDocument();
    expect(stacked.kind).toBe('room-preview');
    expect(stacked.resources.filter((entry) => entry.resourceId === 'asset:shared')).toEqual([
      expect.objectContaining({
        retainAlphaCoverage: true,
      }),
    ]);
    expect(stacked.data).toMatchObject({
      room: { roomId: 'bedroom', displayName: 'Bedroom' },
      spatial: {
        stages: [{ id: 'canvas' }, { id: 'world' }],
        mounts: [
          { slotId: 'back', stageId: 'canvas' },
          { slotId: 'middle', stageId: 'world' },
          { slotId: 'front', stageId: 'canvas' },
        ],
      },
    });
    room.stages = [];
    project.stages = {};
    expect((await buildDocument()).data.spatial).toMatchObject({ stages: [], mounts: [] });
    delete (room as Partial<typeof room>).stages;
    await expect(buildDocument()).rejects.toThrow();
  },
);

function fixtureWithRoomMaterial() {
  const project = fixture();
  project.materials.room = {
    id: 'room',
    label: 'Room Material',
    data: defaultMaterialData('Room Material', 'engine-2d'),
  };
  addBackground(project.rooms.bedroom!.data, {
    materialApplication: emptyMaterialApplication('room'),
  });
  return project;
}

describe.skipIf(!nativeRoomWitness)('native Room preparation', () => {
  function physicalRoomWitness(change: (root: string) => void) {
    const scratch = mkdtempSync(path.join(tmpdir(), 'nt-room-admission-witness-'));
    try {
      const root = path.join(scratch, 'project');
      cpSync(path.resolve('../tests/projects/spatial-reference-a'), root, {
        recursive: true,
        filter: (file) => !file.split(path.sep).includes('.noveltea'),
      });
      change(root);
      return spawnSync(
        path.resolve(nativeRoomWitness!),
        ['--room-document-witness', root, 'hall', 'en'],
        { encoding: 'utf8', timeout: 60_000 },
      );
    } finally {
      rmSync(scratch, { recursive: true, force: true });
    }
  }

  it('keeps a scoped Room and its resources when an unrelated Room has invalid text', () => {
    const reply = physicalRoomWitness((root) =>
      writeFileSync(
        path.join(root, 'records/rooms/unrelated-invalid.yaml'),
        'id: unrelated-invalid\nlabel: Invalid\ndata:\n  displayName: 5\n  description: {markup: invalid}',
      ),
    );
    expect(reply.status, reply.stderr).toBe(0);
    const result = JSON.parse(reply.stdout);
    expect(result.data.room.roomId).toBe('hall');
    expect(result.resources).toContainEqual(expect.objectContaining({ resourceId: 'asset:red' }));
  });
  it.each(['records/rooms/hall.yaml', 'records/assets/red.yaml'])(
    'blocks a focused Room with invalid dependency %s',
    (file) => {
      const reply = physicalRoomWitness((root) =>
        writeFileSync(path.join(root, file), 'data: [invalid'),
      );
      expect(reply.status).not.toBe(0);
    },
  );
  it('fails closed when the requested Room root is absent', () => {
    const reply = physicalRoomWitness((root) => rmSync(path.join(root, 'records/rooms/hall.yaml')));
    expect(reply.status).not.toBe(0);
  });

  it('stages Character Animation layers without an Environment or Interactable reference', async () => {
    const project = fixture();
    project.assets.frame = {
      id: 'frame',
      label: 'Frame',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'images/frame.png' },
        aliases: [],
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    project.animations.portrait = {
      id: 'portrait',
      label: 'Portrait',
      data: {
        kind: 'animation',
        canvas: { width: 64, height: 96 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: { $ref: { collection: 'assets', id: 'frame' } }, durationMs: 100 }],
          },
        ],
      },
    };
    const profile = project.characters.alice!.data.profiles[0]!;
    if (profile.kind === 'model-3d') throw new Error('Expected layered preview profile.');
    profile.poses[0]!.layers[0]!.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'portrait' } },
      motionId: null,
      playback: null,
    };
    inlineMount(project.rooms.bedroom!.data).inline.cast = [
      {
        id: 'alice',
        character: { $ref: { collection: 'characters', id: 'alice' } },
        condition: { kind: 'always' },
        node: ['actor-anchor'],
        visible: true,
      },
    ];
    const result = await build(project);
    expect(result.data.world.cast[0]?.visual.layers[0]?.visual).toEqual({
      kind: 'animation',
      animationId: 'portrait',
      motionId: null,
      playback: null,
    });
    expect(result.data.world.animations.map((item) => item.id)).toEqual(['portrait']);
    expect(result.resources).toContainEqual(
      expect.objectContaining({ resourceId: 'asset:frame', kind: 'image' }),
    );
  });
  it('carries raster Animation resources and frame Assets through focused Room preview', async () => {
    const project = fixture();
    for (const [id, path] of [
      ['rain-a', 'assets/images/rain-a.png'],
      ['rain-b', 'assets/images/rain-b.png'],
    ] as const) {
      project.assets[id] = {
        id,
        label: id,
        data: {
          kind: 'image',
          source: { type: 'project-file', path },
          aliases: [],
          sampling: 'nearest',
          imageMetadata: { width: 64, height: 32, hasAlpha: true, orientation: 1 },
        },
      };
    }
    project.animations.rain = {
      id: 'rain',
      label: 'Rain',
      data: {
        kind: 'animation',
        canvas: { width: 64, height: 32 },
        defaultMotionId: 'fall',
        motions: [
          {
            id: 'fall',
            kind: 'sprite-sequence',
            markers: [],
            frames: [
              { image: { $ref: { collection: 'assets', id: 'rain-a' } }, durationMs: 75 },
              { image: { $ref: { collection: 'assets', id: 'rain-b' } }, durationMs: 125 },
            ],
          },
        ],
      },
    };
    project.materials.rain = {
      id: 'rain',
      label: 'Rain',
      data: defaultMaterialData('Rain', 'engine-2d'),
    };
    const animatedKey = defaultInteractableData('Key');
    animatedKey.presentation.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'rain' } },
      motionId: null,
      playback: null,
    };
    animatedKey.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('Key'),
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        sampleVisualAlpha: true,
      },
    ];
    project.interactables.key!.data = animatedKey;
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'rain',
      visual: {
        kind: 'animation',
        animation: { $ref: { collection: 'animations', id: 'rain' } },
        motionId: null,
        playback: null,
      },
      materialApplication: emptyMaterialApplication('rain'),
      bounds: { x: 0, y: 0, width: 1920, height: 1080 },
      plane: 'world-overlay',
      painterOrder: 2,
    });

    const result = await build(project);

    expect(result.data.world.animations).toEqual([
      {
        id: 'rain',
        canvas: { width: 64, height: 32 },
        defaultMotionId: 'fall',
        motions: [
          {
            id: 'fall',
            kind: 'sprite-sequence',
            markers: [],
            frames: [
              { assetId: 'rain-a', durationMs: 75 },
              { assetId: 'rain-b', durationMs: 125 },
            ],
          },
        ],
      },
    ]);
    expect(result.data.world.interactables[0]?.visual).toEqual({
      kind: 'animation',
      animationId: 'rain',
      motionId: null,
      playback: null,
    });
    expect(result.data.world.inputRegions).toContainEqual(
      expect.objectContaining({
        ownerKind: 'interactable',
        occurrenceId: 'key',
        inputRegion: expect.objectContaining({ sampleVisualAlpha: true }),
        sourceAssetId: null,
        sourceWidth: 64,
        sourceHeight: 32,
      }),
    );
    expect(result.data.spatial.stages).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          nodes: expect.arrayContaining([
            expect.objectContaining({ visual: expect.objectContaining({ kind: 'animation' }) }),
          ]),
        }),
      ]),
    );
    expect(result.resources).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          resourceId: 'asset:rain-a',
          kind: 'image',
          retainAlphaCoverage: true,
        }),
        expect.objectContaining({
          resourceId: 'asset:rain-b',
          kind: 'image',
          retainAlphaCoverage: true,
        }),
      ]),
    );
  });

  // The real Feature Lab video preparation above replaces the retired
  // mocked prepareOpaqueVideo renderer adapter witness.

  it('pins the original-image resource bytes in the native manifest', async () => {
    const project = fixture();
    project.assets.background = {
      id: 'background',
      label: 'Background',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/background.png' },
        aliases: [],
        sampling: 'linear',
        imageMetadata: { width: 1920, height: 1080, hasAlpha: false, orientation: 1 },
      },
    };
    addBackground(project.rooms.bedroom!.data, {
      visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'background' } } },
    });

    const result = await build(project);
    const resource = result.resources.find((entry) => entry.resourceId === 'asset:background');
    expect(resource).toMatchObject({
      assetId: 'background',
      logicalPath: 'project:/assets/images/background.png',
      contentHash: expect.stringMatching(/^sha256:[a-f0-9]{64}$/),
      byteSize: expect.any(Number),
    });
    expect(resource).not.toHaveProperty('fetchProjectRelativePath');
  });

  it('resolves attached Archetypes before building focused Room preview data', async () => {
    const project = fixture();
    const inheritedRoom = structuredClone(project.rooms.bedroom!.data);
    inheritedRoom.displayName = 'Inherited Bedroom';
    slotNode(inheritedRoom).bounds = { x: 768, y: 324, width: 384, height: 270 };
    project.archetypes['room-base'] = {
      id: 'room-base',
      label: 'Room Base',
      data: {
        ...defaultArchetypeData('room'),
        overrides: {
          '/data/displayName': inheritedRoom.displayName,
          '/data/stages': inheritedRoom.stages,
        },
      },
    };
    project.rooms.bedroom!.archetype = {
      $ref: { collection: 'archetypes', id: 'room-base' },
    };
    project.rooms.bedroom!.archetypeOverrides = {};
    project.rooms.bedroom!.data.displayName = 'Stale local Bedroom';

    const result = await build(project);
    expect(result.data.room.displayName).toBe('Inherited Bedroom');
    expect(result.data.world.placements[0]?.bounds).toEqual({
      x: expect.closeTo(0.4, 6),
      y: expect.closeTo(0.3, 6),
      width: expect.closeTo(0.2, 6),
      height: expect.closeTo(0.25, 6),
    });
  });

  it('admits Interactable definitions separately from Room instance identities', async () => {
    const project = fixture();
    project.assets.masha = {
      id: 'masha',
      label: 'Masha sprite',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/masha.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 3,
        contentHash: `sha256:${'b'.repeat(64)}`,
        imageMetadata: { width: 128, height: 256, hasAlpha: true, orientation: 1 },
      },
    };
    const masha = defaultInteractableData('Masha');
    masha.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'masha' } },
    };
    masha.presentation.inputRegions = [
      {
        id: 'primary',
        label: 'Masha',
        condition: { kind: 'always' },
        inputOrder: 0,
        highlight: { kind: 'default' },
        target: { kind: 'owner' },
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        sampleVisualAlpha: true,
      },
    ];
    project.interactables.masha = { id: 'masha', label: 'Masha', data: masha };
    project.interactableInstances['masha-4'] = defaultInteractableInstanceData('masha-4', 'masha', {
      kind: 'room',
      room: { $ref: { collection: 'rooms', id: 'bedroom' } },
    });
    inlineMount(project.rooms.bedroom!.data).slotClaims![0]!.occupants![0]!.id = 'z-key';
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'masha-4-slot',
      bounds: { x: 192, y: 216, width: 576, height: 432 },
      painterOrder: 1,
    });
    inlineMount(project.rooms.bedroom!.data).slotClaims!.push({
      node: ['masha-4-slot'],
      placementId: 'masha-4-slot',
      occupants: [
        {
          id: 'masha-4',
          interactable: { $ref: { registry: 'interactableInstances', id: 'masha-4' } },
          condition: { kind: 'always' },
          visible: true,
        },
      ],
    });

    const result = await build(project);
    expect(result.data.world.interactables.map((item) => item.occurrenceId)).toEqual([
      'masha-4',
      'z-key',
    ]);
    expect(result.data.world.interactables.map((item) => item.order)).toEqual([1, 0]);
    expect(result.data.luaAdmission.definitions).toContainEqual({
      collection: 'interactables',
      id: 'masha',
    });
    expect(result.data.luaAdmission.definitions).not.toContainEqual({
      collection: 'interactables',
      id: 'masha-4',
    });
    expect(result.data.luaAdmission.interactableLocationIds).toContain('masha-4');
    expect(result.data.queryState.interactableLocations).toContainEqual({
      interactableId: 'masha-4',
      location: project.interactableInstances['masha-4']!.location,
    });
    expect(result.resources).toContainEqual(
      expect.objectContaining({ resourceId: 'asset:masha', retainAlphaCoverage: true }),
    );
  });

  it('publishes the effective Interactable Material Application for the exact Instance', async () => {
    const project = fixture();
    project.materials.base = {
      id: 'base',
      label: 'Base Material',
      data: defaultMaterialData('Base Material', 'engine-2d'),
    };
    project.materials.specialized = {
      id: 'specialized',
      label: 'Specialized Material',
      data: defaultMaterialData('Specialized Material', 'engine-2d'),
    };
    project.assets.noise = {
      id: 'noise',
      label: 'Noise',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/noise.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 4,
        contentHash: `sha256:${'d'.repeat(64)}`,
        imageMetadata: { width: 8, height: 8, hasAlpha: true, orientation: 1 },
      },
    };
    const definition = project.interactables.key!.data;
    definition.presentation.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'base' } },
      parameters: {
        u_amount: { type: 'float', source: { kind: 'literal', value: 0.25 } },
      },
      textures: {},
    };
    project.interactableInstances.key!.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'specialized' } },
      parameters: {
        u_amount: { type: 'float', source: { kind: 'literal', value: 0.75 } },
      },
      textures: {
        s_noise: { source: { $ref: { collection: 'assets', id: 'noise' } } },
      },
    };

    const result = await build(project);
    expect(result.data.world.interactables[0]).toMatchObject({
      materialId: 'specialized',
      materialParameters: [
        {
          name: 'u_amount',
          type: 'float',
          source: { kind: 'literal', value: { type: 'float', value: 0.75 } },
        },
      ],
      materialTextures: [{ name: 's_noise', source: { kind: 'asset', id: 'noise' } }],
    });
    expect(result.resources).toContainEqual(
      expect.objectContaining({ resourceId: 'asset:noise', assetId: 'noise' }),
    );
  });

  it('resolves Interactable property-backed Material parameters against the exact Instance', async () => {
    const project = fixture();
    project.materials.specialized = {
      id: 'specialized',
      label: 'Specialized Material',
      data: defaultMaterialData('Specialized Material', 'engine-2d'),
    };
    project.interactables.key!.defaultProperties = [
      {
        id: 'heat',
        label: 'Heat',
        type: 'number',
        nullable: false,
        defaultValue: 0.25,
      },
    ];
    project.interactableInstances.key!.localProperties = [
      {
        id: 'heat',
        label: 'Heat',
        type: 'number',
        nullable: false,
        value: 0.75,
      },
    ];
    project.interactableInstances.key!.materialApplication = {
      material: { $ref: { collection: 'materials', id: 'specialized' } },
      parameters: {
        u_heat: { type: 'float', source: { kind: 'property', property: 'heat' } },
      },
      textures: {},
    };

    const result = await build(project);
    expect(result.data.queryState.properties).toContainEqual({
      ownerKind: 'interactable',
      ownerId: 'key',
      propertyId: 'heat',
      result: { kind: 'value', value: 0.75 },
    });
  });

  it('projects effective Room and Interactable Hotspot cursors for focused preview', async () => {
    const project = fixture();
    project.assets.pointer = {
      id: 'pointer',
      label: 'Pointer',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/pointer.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 4,
        contentHash: `sha256:${'c'.repeat(64)}`,
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    project.settings.cursors.defaults.hotspot = { kind: 'named', id: 'tea' };
    project.settings.cursors.named = [
      {
        id: 'tea',
        image: { $ref: { collection: 'assets', id: 'pointer' } },
        hotspotX: 2,
        hotspotY: 3,
      },
    ];
    addBackground(project.rooms.bedroom!.data, {
      visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'pointer' } } },
    });
    inlineMount(project.rooms.bedroom!.data).inline.background!.inputRegions = [
      {
        id: 'room-hotspot',
        shape: 'rect',
        rect: { x: 0, y: 0, width: 480, height: 270 },
        inputOrder: 2,
        highlight: { kind: 'none' },
        cursor: { kind: 'named', id: 'tea' },
      },
    ];
    project.rooms.bedroom!.data.regionBindings = [
      {
        slotId: 'default',
        node: { compositionInstances: [], terminal: ['background'] },
        regionId: 'room-hotspot',
        target: {
          kind: 'subject',
          subject: {
            kind: 'interactable',
            interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
          },
        },
      },
    ];

    const key = project.interactables.key!.data;
    key.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'pointer' } },
    };
    key.presentation.cursor = { kind: 'system', cursor: 'crosshair' };
    key.presentation.inputRegions = [
      {
        id: 'key-alpha',
        label: 'Key',
        condition: { kind: 'always' },
        inputOrder: 0,
        highlight: { kind: 'default' },
        target: { kind: 'owner' },
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        sampleVisualAlpha: true,
      },
    ];

    const coin = defaultInteractableData('Coin');
    coin.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'pointer' } },
    };
    coin.presentation.cursor = { kind: 'system', cursor: 'pointer' };
    coin.presentation.inputRegions = [
      {
        id: 'coin-face',
        label: 'Coin face',
        condition: { kind: 'always' },
        inputOrder: 1,
        highlight: { kind: 'none' },
        cursor: { kind: 'none' },
        target: { kind: 'owner' },
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
      },
    ];
    project.interactables.coin = { id: 'coin', label: 'Coin', data: coin };
    project.interactableInstances.coin = defaultInteractableInstanceData('coin', 'coin', {
      kind: 'room',
      room: { $ref: { collection: 'rooms', id: 'bedroom' } },
    });
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'coin-slot',
      bounds: { x: 192, y: 216, width: 576, height: 432 },
      painterOrder: 1,
    });
    inlineMount(project.rooms.bedroom!.data).slotClaims!.push({
      node: ['coin-slot'],
      placementId: 'coin-slot',
      occupants: [
        {
          id: 'coin',
          interactable: { $ref: { registry: 'interactableInstances', id: 'coin' } },
          condition: { kind: 'always' },
          visible: true,
        },
      ],
    });

    const result = await build(project);

    expect(result.data.cursors.hotspotCursor).toBe('tea');
    expect(result.data.world.inputRegions).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          ownerKind: 'interactable',
          ownerId: 'key',
          hotspotId: 'key-alpha',
          inputRegion: expect.objectContaining({ sampleVisualAlpha: true }),
          cursor: 'crosshair',
        }),
        expect.objectContaining({
          ownerKind: 'interactable',
          ownerId: 'coin',
          hotspotId: 'coin-face',
          cursor: 'none',
        }),
      ]),
    );
    expect(result.resources).toContainEqual(
      expect.objectContaining({ resourceId: 'asset:pointer', retainAlphaCoverage: true }),
    );
  });

  it('uses locale inheritance when the default locale lacks a Message translation', async () => {
    const project = fixture();
    const messageId = '018f4f8c-9b5d-7ae2-9b36-4c8af613f040';
    project.localization.defaultLocale = 'fr-CA';
    project.localization.locales = {
      en: { supported: true, parentLocale: null, fontStack: null },
      fr: { supported: false, parentLocale: null, fontStack: null },
      'fr-CA': { supported: true, parentLocale: 'fr', fontStack: null },
    };
    project.localization.translations.fr = {
      [messageId]: testTranslation('Une chambre calme.'),
    };

    const result = await build(project);

    expect(result.data.ui.description).toEqual({
      markup: 'plain',
      source: { kind: 'resolved', text: 'Une chambre calme.' },
    });
  });

  it('uses the editor-local Preview Locale without changing the Project Default locale', async () => {
    const project = fixture();
    const messageId = '018f4f8c-9b5d-7ae2-9b36-4c8af613f040';
    project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
    project.localization.translations.fr = {
      [messageId]: testTranslation('Une chambre calme.'),
    };
    project.editor.previewLocale = 'fr';

    const result = await build(project);

    expect(project.localization.defaultLocale).toBe('en');
    expect(result.data.ui.description).toEqual({
      markup: 'plain',
      source: { kind: 'resolved', text: 'Une chambre calme.' },
    });
  });

  it('uses generated pseudo-localization in focused Room preview without changing Project locales', async () => {
    const project = fixture();
    project.editor.previewLocale = PSEUDO_PREVIEW_LOCALE;

    const result = await build(project);

    expect(project.localization.defaultLocale).toBe('en');
    expect(Object.keys(project.localization.locales)).toEqual(['en']);
    expect(result.data.ui.description).toEqual({
      markup: 'plain',
      source: { kind: 'resolved', text: pseudoLocalizeText('A quiet bedroom.').text },
    });
  });

  it('pseudo-localizes authored RML mounted inside focused Room preview', async () => {
    const project = fixture();
    const overlay = defaultLayoutData('Overlay', 'document');
    overlay.target = 'room-overlay';
    overlay.rml.sourceText =
      '<rml><head></head><body><nt-tr>Open <em>door</em>.</nt-tr></body></rml>';
    project.layouts.overlay = { id: 'overlay', label: 'Overlay', data: overlay };
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'status',
      visible: true,
      canvasLayout: {
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        mode: 'screen',
        condition: { kind: 'always' },
        order: 3,
      },
    });
    project.editor.previewLocale = PSEUDO_PREVIEW_LOCALE;

    const result = await build(project);
    const mounted = result.data.layouts.find((layout) => layout.layoutId === 'overlay');
    expect(mounted?.source.kind).toBe('authored');
    if (mounted?.source.kind !== 'authored' || mounted.source.rml.kind !== 'inline') return;
    expect(mounted.source.rml.text).toContain('<em>');
    expect(mounted.source.rml.text).toContain('</em>');
    expect(mounted.source.rml.text).toContain('⟦');
    expect(project.layouts.overlay.data.rml.sourceText).not.toContain('⟦');
  });

  it('prepares managed Lua Messages for focused preview without authored localization literals', async () => {
    const project = fixture();
    const messageId = '11111111-1111-4111-8111-111111111111';
    project.localization.messages[messageId] = {
      kind: 'named',
      key: 'ui.preview-message',
      source: 'Preview message',
    };
    project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
    project.localization.defaultLocale = 'fr';
    project.localization.translations.fr = {
      [messageId]: testTranslation('Message aperçu'),
    };
    project.rooms.bedroom!.data.description = {
      markup: 'plain',
      source: {
        kind: 'lua-expression',
        source: 'return Text.msg("ui.preview-message")',
      },
    };

    const result = await build(project);
    const source = result.data.ui.description.source;
    expect(source.kind).toBe('lua-expression');
    if (source.kind !== 'lua-expression') return;
    expect(source.source).toContain('local Text=setmetatable');
    expect(source.source).toContain('Text.__message(');
    expect(source.source).toContain('Message aperçu');
    expect(source.source).not.toContain('Preview message');
    expect(source.source).not.toContain('ui.preview-message');
  });

  it('separates semantic Room presence from Character placement and Interactable occurrences', async () => {
    const result = await build();
    expect(result.data.room).toMatchObject({
      roomId: 'bedroom',
      recordLabel: 'Bedroom record',
      displayName: 'Bedroom',
    });
    expect(result.data.world).not.toHaveProperty('persistentCharacters');
    expect(result.data.world.interactables.map((item) => item.interactableId)).toEqual(['key']);
    expect(result.data.ui.description).toEqual({
      markup: 'plain',
      source: { kind: 'resolved', text: 'A quiet bedroom.' },
    });
    expect(result.data.world.placements).toEqual([
      {
        id: 'door',
        bounds: {
          x: expect.closeTo(0.1, 6),
          y: expect.closeTo(0.2, 6),
          width: expect.closeTo(0.3, 6),
          height: expect.closeTo(0.4, 6),
        },
        layoutOrder: null,
        label: { markup: 'plain', source: { kind: 'resolved', text: 'Door' } },
        layoutId: null,
      },
    ]);
    expect(result.data.layouts).toEqual([
      {
        instanceId: 'game-hud',
        layoutId: null,
        mount: { kind: 'game-hud' },
        source: { kind: 'builtin-game-hud' },
        scriptEnabled: false,
        containsDedicatedLuaSource: false,
        containsExecutableRmlLua: false,
        contract: null,
        scalePolicy: { ui: 'inherit', text: 'inherit' },
      },
    ]);
  });

  it('carries mounted Layout contracts into Room preview without standalone sample state', async () => {
    const project = fixture();
    const overlay = defaultLayoutData('Overlay', 'document');
    overlay.target = 'room-overlay';
    project.layouts.overlay = { id: 'overlay', label: 'Overlay', data: overlay };
    inlineMount(project.rooms.bedroom!.data).inline.nodes.push({
      id: 'status',
      visible: true,
      canvasLayout: {
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        mode: 'screen',
        condition: { kind: 'always' },
        order: 3,
      },
    });

    const result = await build(project);
    const mounted = result.data.layouts.find((layout) => layout.layoutId === 'overlay');
    expect(mounted).toMatchObject({
      instanceId: 'room-overlay:status',
      mount: { kind: 'room-overlay', overlayId: 'status', order: 3, visible: true },
      contract: {
        inputs: [],
        signals: [],
        state: {
          type: 'object',
          nullable: false,
          hasDefault: true,
          defaultValue: { saved_count: 0 },
        },
      },
    });
    expect(mounted).not.toHaveProperty('sampleState');
  });

  it('mounts placement-attached Layouts with their explicit WorldOverlay order', async () => {
    const project = fixture();
    const layout = defaultLayoutData('Placement Layout', 'document');
    layout.target = 'room-overlay';
    project.layouts.placement = { id: 'placement', label: 'Placement Layout', data: layout };
    slotNode(project.rooms.bedroom!.data).canvasLayout = {
      mode: 'bounds',
      layout: { $ref: { collection: 'layouts', id: 'placement' } },
      order: 2048,
    };

    const result = await build(project);
    expect(result.data.world.placements[0]).toMatchObject({
      id: 'door',
      layoutId: 'placement',
      layoutOrder: 2048,
    });
    expect(
      result.data.layouts.find((item) => item.instanceId === 'room-placement:door'),
    ).toMatchObject({
      layoutId: 'placement',
      mount: { kind: 'room-placement', placementId: 'door', order: 2048 },
    });
  });

  it('is independent of unrelated collection insertion order', async () => {
    const left = fixture();
    const right = structuredClone(left);
    right.rooms = Object.fromEntries(Object.entries(right.rooms).reverse());
    right.characters = Object.fromEntries(Object.entries(right.characters).reverse());
    right.interactables = Object.fromEntries(Object.entries(right.interactables).reverse());
    expect(await build(right)).toEqual(await build(left));
  });

  it('does not pull target Room visual data through exits', async () => {
    const project = fixture();
    const hall = defaultRoomData('Hall');
    hall.description = { markup: 'plain', source: { kind: 'inline', text: 'Target-only text' } };
    project.rooms.hall = { id: 'hall', label: 'Hall', data: hall };
    const bedroom = defaultRoomData('Bedroom');
    bedroom.stages = structuredClone(project.rooms.bedroom!.data.stages);
    bedroom.exits = [
      {
        id: 'hall-exit',
        label: 'Hall',
        direction: 'east',
        target: { $ref: { collection: 'rooms', id: 'hall' } },
        condition: { kind: 'always' },
        onRejected: [],
      },
    ];
    project.rooms.bedroom!.data = bedroom;
    const result = await build(project);
    expect(result.data.ui.exits[0]).toMatchObject({ targetRoomId: 'hall', label: 'Hall' });
    expect(JSON.stringify(result.data)).not.toContain('Target-only text');
  });

  it('projects preset-backed Materials without project Shader-record resources', async () => {
    const project = fixtureWithRoomMaterial();
    const preview = await build(project);
    expect(
      preview.resources.filter((resource) => resource.sourceKind === 'shader-compiled-output'),
    ).toEqual([]);
    expect(preview.data.shaderMaterials.materials.room).toMatchObject({
      role: 'engine-2d',
      shader: 'preset-engine-2d',
    });
    expect(preview.data.shaderMaterials.shaders['preset-engine-2d']).toMatchObject({
      roles: ['engine-2d'],
      stages: {
        vertex: {
          compiled: { 'glsl-330': { runtimePath: 'system:/shaders/bgfx/glsl-330/quad.vs.bin' } },
        },
        fragment: {
          compiled: { 'glsl-330': { runtimePath: 'system:/shaders/bgfx/glsl-330/quad.fs.bin' } },
        },
      },
    });
  });
});
