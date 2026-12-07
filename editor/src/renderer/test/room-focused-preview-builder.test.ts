import { describe, expect, it, vi } from 'vite-plus/test';
import { spawnSync } from 'node:child_process';
import path from 'node:path';
import {
  recordNodeKey,
  serializeAuthoringDependencyNodeKey,
} from '../../shared/authoring-graph-queries';
import {
  nativeViewRecordGraphFixture,
  nativeViewRecordGraphSnapshotFixture,
} from '../test-support/native-renderer-graph-fixture';
import { projectNativeGraphForRenderer } from '../project/native-authoring-graph-projection';
import type { AuthoringDependencyGraphSnapshot } from '../../shared/authoring-dependency-contracts';
import { DEFAULT_PREVIEW_DISPLAY_PREFERENCE } from '../../shared/preview-display';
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
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultVariableData } from '../../shared/project-schema/authoring-variables';
import { defaultScriptModuleData } from '../../shared/project-schema/authoring-script-modules';
import { buildFocusedRoomPreview } from '../preview/room-focused-preview-builder';
import { focusedPreviewAdapterFor } from '../preview/focused-preview-adapters';
import { testTranslation } from './fixtures/localization-workflow';

function fixture() {
  const project = createAuthoringProject({ id: 'focused-room', name: 'Focused Room' });
  const room = defaultRoomData('Bedroom');
  room.description = {
    markup: 'plain',
    source: { kind: 'localized', key: 'room.bedroom.description' },
  };
  room.placements = [
    {
      id: 'door',
      bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 },
      presentation: {
        label: { markup: 'plain', source: { kind: 'inline', text: 'Door' } },
        layout: null,
      },
    },
  ];
  room.interactables = [
    {
      id: 'key',
      interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
      condition: { kind: 'always' },
      placementId: 'door',
      visible: true,
      order: 0,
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

async function build(project = fixture(), override?: AuthoringDependencyGraphSnapshot) {
  const graph = nativeViewRecordGraphFixture(project);
  return buildFocusedRoomPreview({
    project,
    projectSessionId: '11111111-1111-4111-8111-111111111111',
    roomId: 'bedroom',
    inputs: { displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE },
    graph: override ?? {
      projectInstanceId: 'project-instance',
      projectRevision: 1,
      graphRevision: 1,
      graph,
    },
    sourceAnalysis: [],
    activeShaderVariant: 'glsl-330',
  });
}

const nativeRoomWitness = process.env.NOVELTEA_FOCUSED_PREPARATION_CERTIFY;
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
    'prepares a complete implicit Canvas Room with composition and video resources',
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
      expect(document.spatial).toBeUndefined();
      expect(document.composition?.exportName).toBe('compose_world_lab');
      expect(document.composition?.source.kind).toBe('inline');
      if (document.composition?.source.kind === 'inline') {
        expect(document.composition.source.text).toContain('__nt_factories["notice-board"]');
        expect(document.composition.source.text).not.toContain(
          '__nt_factories["notice-board-hooks"]',
        );
      }
      expect(document.luaAdmission.variableIds).toContain('world-composition-enabled');
      expect(document.luaAdmission.compositionDraftCharacterIds).toContain('pilot-guide');
      expect(
        document.world.animations.find((a) => a.id === 'opaque-color-loop')?.motions[0]?.frames
          .length,
      ).toBeGreaterThan(0);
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
    room.interactables[0]!.condition = {
      kind: 'variable-comparison',
      variable: { $ref: { collection: 'variables', id: 'condition-flag' } },
      operator: 'truthy',
    };
    room.cast = [
      {
        id: 'actor',
        character: { $ref: { collection: 'characters', id: 'alice' } },
        condition: { kind: 'always' },
        placementId: 'door',
        poseId: null,
        expressionId: null,
        idleId: null,
        visible: true,
        order: 1,
      },
    ];
    const script = (id: string, source: string) => ({
      id,
      label: id,
      data: { ...defaultScriptModuleData(), source: { kind: 'inline-lua' as const, source } },
    });
    project.scripts.bootstrap = script(
      'bootstrap',
      "hooks.register('room', 'compose', '*', 'fallback', 'compose')",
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
        hook: 'compose',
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
        sources: {},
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
    project.rooms.bedroom!.data.overlays = [
      {
        id: 'status',
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        condition: { kind: 'always' },
        visible: true,
        order: 3,
      },
    ];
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
    'matches legacy Room text and authored world in %s',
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
      const legacy = await build(project);
      const native = nativeRoomProjection(project);
      expect(native.room).toEqual(legacy.data.room);
      expect(native.world).toEqual(legacy.data.world);
      expect(native.ui).toEqual(legacy.data.ui);
    },
  );

  it('resolves the effective Archetype and keeps condition Variables distinct from Lua admission', async () => {
    const project = fixture();
    const inherited = structuredClone(project.rooms.bedroom!.data);
    inherited.displayName = 'Inherited Bedroom';
    inherited.placements[0]!.bounds = { x: 0.4, y: 0.3, width: 0.2, height: 0.25 };
    project.archetypes['room-base'] = {
      id: 'room-base',
      label: 'Room Base',
      data: { ...defaultArchetypeData('room'), overrides: { '/data': inherited } },
    };
    project.rooms.bedroom!.archetype = { $ref: { collection: 'archetypes', id: 'room-base' } };
    project.rooms.bedroom!.archetypeOverrides = {};
    project.rooms.bedroom!.data.displayName = 'Stale local Bedroom';
    const legacy = await build(project);
    const native = nativeRoomProjection(project);
    expect(native.room).toEqual(legacy.data.room);
    expect(native.world).toEqual(legacy.data.world);
    expect(native.ui).toEqual(legacy.data.ui);
    expect(native.conditionVariableIds).toEqual([]);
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
    project.rooms.bedroom!.data.overlays = [
      {
        id: 'status',
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        condition: { kind: 'always' },
        visible: true,
        order: 3,
      },
    ];
    project.editor.previewLocale = PSEUDO_PREVIEW_LOCALE;
    const legacy = await build(project);
    // The native host already prepares this standalone Layout document shape.
    // Reuse the characterized adapter output here to test only mount lowering.
    const layout = await focusedPreviewAdapterFor('layout-preview').build({
      project,
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-instance',
      projectRevision: 1,
      root: { kind: 'layout-preview', recordId: 'overlay' },
      inputs: { displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE },
      inputRevision: `sha256:${'0'.repeat(64)}`,
      graph: null,
      sourceAnalysis: [],
      hostCapabilities: { activeShaderVariant: 'glsl-330' },
    });
    const native = nativeRoomProjection(project, [layout.data]);
    expect(native.layouts).toEqual(legacy.data.layouts);
    expect(native.layouts?.[1]).not.toHaveProperty('sampleState');
  });

  it.each([
    ['world-composition', 1, 3, 3],
    ['hotspots-and-cursors', 0, 2, 9],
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
      expect(world.hotspots).toHaveLength(hotspots);
      expect(reply.animationIds.length).toBeGreaterThan(0);
      expect(reply.layoutMounts[0].instanceId).toBe('game-hud');
      expect(focusedRoomIdentityAndVisitSchema.parse(reply.room).roomId).toBe(roomId);
      expect(focusedRoomUiDefinitionSchema.safeParse(reply.ui).success).toBe(true);
    },
    60_000,
  );
});

it('builds explicit Room stacks without losing mount slots or Room metadata', async () => {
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
  room.background.asset = { $ref: { collection: 'assets', id: 'shared' } };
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
  project.stages.unused = {
    id: 'unused',
    label: 'Unused',
    data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
  };
  project.rooms.bedroom = { ...project.rooms.bedroom!, data: room };
  const buildDocument = () =>
    focusedPreviewAdapterFor('room-preview').build({
      project,
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-instance',
      projectRevision: 1,
      root: { kind: 'room-preview', recordId: 'bedroom' },
      inputs: { displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE },
      inputRevision: `sha256:${'0'.repeat(64)}`,
      graph: {
        projectInstanceId: 'project-instance',
        projectRevision: 1,
        graphRevision: 1,
        graph: nativeViewRecordGraphFixture(project),
      },
      sourceAnalysis: [],
      hostCapabilities: { activeShaderVariant: 'glsl-330' },
    });
  const stacked = await buildDocument();
  expect(stacked.kind).toBe('room-preview');
  expect(stacked.resources.filter((entry) => entry.resourceId === 'asset:shared')).toEqual([
    expect.objectContaining({
      retainAlphaCoverage: true,
      usageRoles: ['room-preview', 'stage-preview'],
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
  expect((await buildDocument()).data.spatial).toMatchObject({ stages: [], mounts: [] });
  delete room.stages;
  expect((await buildDocument()).data).not.toHaveProperty('spatial');
});

function fixtureWithRoomMaterial() {
  const project = fixture();
  project.materials.room = {
    id: 'room',
    label: 'Room Material',
    data: defaultMaterialData('Room Material', 'engine-2d'),
  };
  project.rooms.bedroom!.data.background.materialApplication = emptyMaterialApplication('room');
  return project;
}

describe('graph-driven Room builder', () => {
  it('keeps an unrelated Room preview and its image resources when another Room has invalid text', async () => {
    const project = fixture();
    const invalidRoom = defaultRoomData('Invalid room');
    invalidRoom.description = {
      markup: 'active-text',
      source: { kind: 'localized', key: '' },
    };
    project.rooms.invalid = { id: 'invalid', label: 'Invalid room', data: invalidRoom };
    project.assets.backdrop = {
      id: 'backdrop',
      label: 'Bedroom background',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/bedroom.png' },
        aliases: [],
        imageMetadata: { width: 800, height: 450, hasAlpha: false, orientation: 1 },
      },
    };
    project.rooms.bedroom!.data.background.asset = {
      $ref: { collection: 'assets', id: 'backdrop' },
    };
    const snapshot = nativeViewRecordGraphSnapshotFixture(project);
    const partial = projectNativeGraphForRenderer(
      { ...snapshot.nativeGraph, complete: false, incompleteOwners: ['rooms/invalid'] },
      'project-instance',
      1,
      { readOnlyScopedPreview: true },
    );
    const result = await build(project, partial);
    expect(result.data.room.roomId).toBe('bedroom');
    expect(result.resources).toEqual(
      expect.arrayContaining([expect.objectContaining({ resourceId: 'asset:backdrop' })]),
    );
    expect(result.diagnostics.filter((issue) => issue.severity === 'error')).toEqual([]);
  });

  it('rejects an invalid Record inside the focused Room dependency closure', async () => {
    const project = fixture();
    const snapshot = nativeViewRecordGraphSnapshotFixture(project);
    const partial = projectNativeGraphForRenderer(
      { ...snapshot.nativeGraph, complete: false, incompleteOwners: ['rooms/bedroom'] },
      'project-instance',
      1,
      { readOnlyScopedPreview: true },
    );
    await expect(build(project, partial)).rejects.toThrow(
      /depends on an invalid Project Record 'rooms\/bedroom'/,
    );
  });

  it('blocks a focused Room whose Image dependency has an incomplete native owner', async () => {
    const project = fixture();
    project.assets.backdrop = {
      id: 'backdrop',
      label: 'Bedroom background',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/bedroom.png' },
        aliases: [],
        imageMetadata: { width: 800, height: 450, hasAlpha: false, orientation: 1 },
      },
    };
    project.rooms.bedroom!.data.background.asset = {
      $ref: { collection: 'assets', id: 'backdrop' },
    };
    const room = { kind: 'record' as const, collection: 'rooms', id: 'bedroom' };
    const asset = { kind: 'record' as const, collection: 'assets', id: 'backdrop' };
    const snapshot = nativeViewRecordGraphSnapshotFixture(project, {
      edges: [
        {
          id: 'room-background-dependency',
          source: room,
          target: asset,
          sourcePath: '/rooms/bedroom/data/background/asset',
          targetPath: '/assets/backdrop',
          role: 'room-background',
          facets: ['preview-visual', 'resource'],
          targetImpactPaths: [],
          repair: { kind: 'set-null', path: '/rooms/bedroom/data/background/asset' },
        },
      ],
    });
    const partial = projectNativeGraphForRenderer(
      { ...snapshot.nativeGraph, complete: false, incompleteOwners: ['assets/backdrop'] },
      'project-instance',
      1,
      { readOnlyScopedPreview: true },
    );
    await expect(build(project, partial)).rejects.toThrow(
      /depends on an invalid Project Record 'assets\/backdrop'/,
    );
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
    project.characters.alice!.data.profiles[0]!.poses[0]!.layers[0]!.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'portrait' } },
      motionId: null,
      playback: null,
    };
    project.rooms.bedroom!.data.cast = [
      {
        id: 'alice',
        character: { $ref: { collection: 'characters', id: 'alice' } },
        condition: { kind: 'always' },
        placementId: 'door',
        poseId: null,
        expressionId: null,
        idleId: null,
        visible: true,
        order: 1,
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
    animatedKey.presentation.hotspots = {
      kind: 'visual-alpha',
      hotspot: defaultHotspotBehavior('Key'),
    };
    project.interactables.key!.data = animatedKey;
    project.rooms.bedroom!.data.environments = [
      {
        id: 'rain',
        condition: { kind: 'always' },
        visual: {
          kind: 'animation',
          animation: { $ref: { collection: 'animations', id: 'rain' } },
          motionId: null,
          playback: null,
        },
        materialApplication: emptyMaterialApplication('rain'),
        bounds: { x: 0, y: 0, width: 1, height: 1 },
        plane: 'world-overlay',
        order: 2,
        clock: 'gameplay',
        scrollPerSecond: { x: 0, y: 0 },
        opacity: 1,
        visible: true,
      },
    ];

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
    expect(result.data.world.hotspots).toContainEqual(
      expect.objectContaining({
        ownerKind: 'interactable',
        occurrenceId: 'key',
        shape: { kind: 'alpha' },
        sourceAssetId: null,
        sourceWidth: 64,
        sourceHeight: 32,
      }),
    );
    expect(result.data.world.environments[0]?.visual).toEqual({
      kind: 'animation',
      animationId: 'rain',
      motionId: null,
      playback: null,
    });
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

  it('canonically prepares video motions into bounded focused-preview raster resources', async () => {
    const project = fixture();
    project.assets.clip = {
      id: 'clip',
      label: 'Clip',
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
        canvas: { width: 320, height: 180 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'video',
            video: { $ref: { collection: 'assets', id: 'clip' } },
            sourceRange: { startMs: 250, endMs: 1250 },
            markers: [],
          },
        ],
      },
    };
    project.materials.clip = {
      id: 'clip',
      label: 'Clip Material',
      data: defaultMaterialData('Clip Material', 'engine-2d'),
    };
    project.rooms.bedroom!.data.environments = [
      {
        id: 'clip',
        condition: { kind: 'always' },
        visual: {
          kind: 'animation',
          animation: { $ref: { collection: 'animations', id: 'clip' } },
          motionId: null,
          playback: null,
        },
        materialApplication: emptyMaterialApplication('clip'),
        bounds: { x: 0, y: 0, width: 1, height: 1 },
        plane: 'world-overlay',
        order: 2,
        clock: 'gameplay',
        scrollPerSecond: { x: 0, y: 0 },
        opacity: 1,
        visible: true,
      },
    ];
    vi.mocked(window.noveltea.prepareOpaqueVideo).mockResolvedValueOnce({
      contentHash: 'a'.repeat(64),
      hadAudio: true,
      reducedColorPrecision: false,
      browserVideo: {
        sourcePath: '/project/.noveltea/build/prepared-media/a/opaque.webm',
        projectRelativePath: '.noveltea/build/prepared-media/a/opaque.webm',
        contentHash: 'd'.repeat(64),
        byteSize: 13,
        width: 320,
        height: 180,
      },
      alphaWebp: {
        sourcePath: '/project/.noveltea/build/prepared-media/a/alpha.webp',
        projectRelativePath: '.noveltea/build/prepared-media/a/alpha.webp',
        contentHash: 'e'.repeat(64),
        byteSize: 11,
        width: 320,
        height: 180,
      },
      frameDurationsMs: [500, 500],
    });

    const result = await build(project);

    expect(window.noveltea.prepareOpaqueVideo).toHaveBeenCalledWith(
      '11111111-1111-4111-8111-111111111111',
      expect.objectContaining({
        animationId: 'clip',
        motionId: 'idle',
        assetId: 'clip',
        sourcePath: 'assets/video/clip.mov',
        sourceRange: { startMs: 250, endMs: 1250 },
      }),
    );
    expect(result.data.world.animations).toEqual([
      {
        id: 'clip',
        canvas: { width: 320, height: 180 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [
              { assetId: 'prepared-video-aaaaaaaaaaaaaaaa-stream', durationMs: 500 },
              { assetId: 'prepared-video-aaaaaaaaaaaaaaaa-stream', durationMs: 500 },
            ],
          },
        ],
      },
    ]);
    expect(result.resources).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          sourceKind: 'prepared-media',
          assetId: 'prepared-video-aaaaaaaaaaaaaaaa-stream',
          kind: 'video',
          width: 320,
          height: 180,
          fetchProjectRelativePath: '.noveltea/build/prepared-media/a/opaque.webm',
        }),
        expect.objectContaining({
          sourceKind: 'prepared-media',
          assetId: 'prepared-video-aaaaaaaaaaaaaaaa-alpha',
          kind: 'video-alpha',
          width: 320,
          height: 180,
          contentHash: `sha256:${'e'.repeat(64)}`,
          fetchProjectRelativePath: '.noveltea/build/prepared-media/a/alpha.webp',
        }),
      ]),
    );
    expect(result.diagnostics).toContainEqual(
      expect.objectContaining({ code: 'focused-room.video-audio-ignored', severity: 'warning' }),
    );
  });

  it('uses the bounded Asset protocol for Room original-image resources', async () => {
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
    project.rooms.bedroom!.data.background.asset = {
      $ref: { collection: 'assets', id: 'background' },
    };

    const result = await build(project);
    const resource = result.resources.find((entry) => entry.resourceId === 'asset:background');
    expect(resource).toMatchObject({
      assetId: 'background',
      fetchUrl: 'noveltea-asset://source/session/logo',
      logicalPath: 'project:/assets/images/background.png',
      contentHash: `sha256:${'0'.repeat(64)}`,
      byteSize: 1,
    });
    expect(resource).not.toHaveProperty('fetchProjectRelativePath');
  });

  it('resolves attached Archetypes before building focused Room preview data', async () => {
    const project = fixture();
    const inheritedRoom = structuredClone(project.rooms.bedroom!.data);
    inheritedRoom.displayName = 'Inherited Bedroom';
    inheritedRoom.placements[0]!.bounds = { x: 0.4, y: 0.3, width: 0.2, height: 0.25 };
    project.archetypes['room-base'] = {
      id: 'room-base',
      label: 'Room Base',
      data: {
        ...defaultArchetypeData('room'),
        overrides: { '/data': inheritedRoom },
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
      x: 0.4,
      y: 0.3,
      width: 0.2,
      height: 0.25,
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
    masha.presentation.hotspots = {
      kind: 'visual-alpha',
      hotspot: {
        id: 'primary',
        label: 'Masha',
        condition: { kind: 'always' },
        inputOrder: 0,
        highlight: { kind: 'default' },
        target: { kind: 'owner' },
      },
    };
    project.interactables.masha = { id: 'masha', label: 'Masha', data: masha };
    project.interactableInstances['masha-4'] = defaultInteractableInstanceData('masha-4', 'masha', {
      kind: 'room',
      room: { $ref: { collection: 'rooms', id: 'bedroom' } },
    });
    project.rooms.bedroom!.data.interactables[0]!.id = 'z-key';
    project.rooms.bedroom!.data.interactables.push({
      id: 'masha-4',
      interactable: { $ref: { registry: 'interactableInstances', id: 'masha-4' } },
      condition: { kind: 'always' },
      placementId: 'door',
      visible: true,
      order: 1,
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
    project.rooms.bedroom!.data.background.asset = {
      $ref: { collection: 'assets', id: 'pointer' },
    };
    project.rooms.bedroom!.data.hotspots = [
      {
        id: 'room-hotspot',
        label: 'Room hotspot',
        condition: { kind: 'always' },
        inputOrder: 2,
        highlight: { kind: 'default' },
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 0.25, height: 0.25 } },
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
    key.presentation.hotspots = {
      kind: 'visual-alpha',
      hotspot: {
        id: 'key-alpha',
        label: 'Key',
        condition: { kind: 'always' },
        inputOrder: 0,
        highlight: { kind: 'default' },
        target: { kind: 'owner' },
      },
    };

    const coin = defaultInteractableData('Coin');
    coin.presentation.visual = {
      kind: 'image',
      image: { $ref: { collection: 'assets', id: 'pointer' } },
    };
    coin.presentation.cursor = { kind: 'system', cursor: 'pointer' };
    coin.presentation.hotspots = {
      kind: 'custom',
      hotspots: [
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
      ],
    };
    project.interactables.coin = { id: 'coin', label: 'Coin', data: coin };
    project.interactableInstances.coin = defaultInteractableInstanceData('coin', 'coin', {
      kind: 'room',
      room: { $ref: { collection: 'rooms', id: 'bedroom' } },
    });
    project.rooms.bedroom!.data.interactables.push({
      id: 'coin',
      interactable: { $ref: { registry: 'interactableInstances', id: 'coin' } },
      condition: { kind: 'always' },
      placementId: 'door',
      visible: true,
      order: 1,
    });

    const result = await build(project);

    expect(result.data.cursors.hotspotCursor).toBe('tea');
    expect(result.data.world.hotspots).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ ownerKind: 'room', hotspotId: 'room-hotspot', cursor: 'tea' }),
        expect.objectContaining({
          ownerKind: 'interactable',
          ownerId: 'key',
          hotspotId: 'key-alpha',
          shape: { kind: 'alpha' },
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
    project.rooms.bedroom!.data.overlays = [
      {
        id: 'status',
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        condition: { kind: 'always' },
        visible: true,
        order: 3,
      },
    ];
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
    expect(result.data.world.persistentCharacters).toEqual([]);
    expect(result.data.world.interactables.map((item) => item.interactableId)).toEqual(['key']);
    expect(result.data.ui.description).toEqual({
      markup: 'plain',
      source: { kind: 'resolved', text: 'A quiet bedroom.' },
    });
    expect(result.data.world.placements).toEqual([
      {
        id: 'door',
        bounds: { x: 0.1, y: 0.2, width: 0.3, height: 0.4 },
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
    project.rooms.bedroom!.data.overlays = [
      {
        id: 'status',
        layout: { $ref: { collection: 'layouts', id: 'overlay' } },
        condition: { kind: 'always' },
        visible: true,
        order: 3,
      },
    ];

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
    const placement = project.rooms.bedroom!.data.placements[0]!;
    placement.presentation = {
      label: placement.presentation.label,
      layout: { $ref: { collection: 'layouts', id: 'placement' } },
      layoutOrder: 2048,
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
    bedroom.placements = structuredClone(project.rooms.bedroom!.data.placements);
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

  it('fails closed when the current graph omits the requested Room root', async () => {
    const project = fixture();
    const graph = nativeViewRecordGraphFixture(project);
    const nodesByKey = new Map(graph.nodesByKey);
    nodesByKey.delete(serializeAuthoringDependencyNodeKey(recordNodeKey('rooms', 'bedroom')));
    await expect(
      buildFocusedRoomPreview({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        roomId: 'bedroom',
        inputs: { displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE },
        graph: {
          projectInstanceId: 'project-instance',
          projectRevision: 1,
          graphRevision: 1,
          graph: { ...graph, nodesByKey },
        },
        sourceAnalysis: [],
        activeShaderVariant: 'glsl-330',
      }),
    ).rejects.toThrow(/absent from the current dependency graph snapshot/);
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
