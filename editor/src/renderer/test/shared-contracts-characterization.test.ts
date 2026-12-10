import fs from 'node:fs';
import path from 'node:path';
import { describe, expect, it } from 'vite-plus/test';
import { lowerSharedAuthoringProject } from '../../shared/authoring-compiler-shared-lowering';
import { compileCondition } from '../../shared/authoring-condition-lowering';
import { compileGameplayCommand } from '../../shared/authoring-compiler-dialogue-interaction-lowering';
import { validateCondition } from '../../shared/project-schema/authoring-condition-validation';
import {
  compiledConditionSchema,
  compiledGameplayCommandSchema,
} from '../../shared/project-schema/compiled-project';
import {
  FOCUSED_EDITOR_DOCUMENT_LIMITS,
  FOCUSED_PREVIEW_RESOURCE_LIMITS,
  appliedPreviewDocumentResultSchema,
  encodeFocusedEditorDocumentRequest,
  focusedEditorDocumentRequestEnvelopeSchema,
  focusedPreviewRequestSchema,
  focusedRecordPreviewDocumentSchema,
  layoutPreviewInputsSchema,
  previewResourceManifestEntrySchema,
  projectNativeManifest,
  roomPreviewInputsSchema,
  shaderPreviewInputsSchema,
} from '../../shared/focused-preview-contracts';
import {
  AUTHORING_SOURCE_ANALYZER_VERSION,
  AUTHORING_LUA_EXECUTION_SURFACES,
  LUA_REFERENCE_ANALYSIS_LIMITS,
  isSupportedLuaExplicitFallbackOwner,
  luaExplicitDependenciesSchema,
  validateLuaExplicitFallbackOwner,
} from '../../shared/project-schema/authoring-lua-analysis';
import {
  conditionSchema,
  gameplayCommandSchema,
  textSourceSchema,
} from '../../shared/project-schema/authoring-flow';
import { defaultRoomData, roomDataSchema } from '../../shared/project-schema/authoring-rooms';
import {
  focusedRoomLayoutDefinitionSchema,
  roomPreviewDocumentSchema,
} from '../../shared/project-schema/room-preview';
import { defaultLayoutData, layoutDataSchema } from '../../shared/project-schema/authoring-layouts';
import {
  authoringProjectSchema,
  createAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultScriptModuleData } from '../../shared/project-schema/authoring-script-modules';
import { shaderVariantValues } from '../../shared/shader-variants';

const hash = `sha256:${'a'.repeat(64)}`;

describe('shared contracts characterization', () => {
  it('admits and lowers typed player profile declarations with required defaults', () => {
    const project = createAuthoringProject({ id: 'profile-test', name: 'Profiles' });
    project.rooms.room = { id: 'room', label: 'Room', data: defaultRoomData('Room') };
    project.entrypoint = { kind: 'room', id: 'room' };
    const authored = authoringProjectSchema.parse({
      ...project,
      profiles: {},
      unlocks: { ending: { kind: 'ending' } },
      profileProperties: { count: { type: 'integer', nullable: false, defaultValue: 0 } },
    });
    const lowered = lowerSharedAuthoringProject(authored);
    expect(lowered.diagnostics).toEqual([]);
    expect(lowered.draft?.profiles).toEqual({ allowMultiple: true });
    expect(lowered.draft?.unlocks).toEqual({ ending: { kind: 'ending' } });
    expect(lowered.draft?.profileProperties).toEqual({
      count: { type: 'integer', nullable: false, hasDefault: true, defaultValue: 0 },
    });
    for (const shape of [
      { type: 'integer', nullable: false },
      { type: 'integer', nullable: false, defaultValue: 'invalid' },
    ]) {
      expect(
        authoringProjectSchema.safeParse({ ...authored, profileProperties: { count: shape } })
          .success,
      ).toBe(false);
    }
  });
  it('lowers profile conditions and commands without interpreting persistent values as references', () => {
    const project = authoringProjectSchema.parse({
      ...createAuthoringProject({ id: 'profile-test', name: 'Profiles' }),
      unlocks: { ending: { kind: 'ending' } },
      profileProperties: { count: { type: 'integer', nullable: false, defaultValue: 0 } },
    });
    for (const value of [
      { kind: 'profile-unlocked', unlockId: 'ending' },
      { kind: 'profile-property', propertyId: 'count', operator: 'greater', value: 1 },
    ]) {
      const condition = conditionSchema.parse(value);
      expect(validateCondition(project, condition, '/condition')).toEqual([]);
      expect(compiledConditionSchema.parse(compileCondition(condition))).toEqual(condition);
    }
    for (const value of [
      { kind: 'profile-unlocked', unlockId: 'unknown' },
      { kind: 'profile-property', propertyId: 'count', operator: 'equal', value: 'wrong' },
    ]) {
      expect(validateCondition(project, conditionSchema.parse(value), '/condition')).not.toEqual(
        [],
      );
    }
    for (const value of [
      { id: 'unlock', kind: 'unlock-profile-entry', unlockId: 'ending' },
      { id: 'set', kind: 'set-profile-property', propertyId: 'count', value: 2 },
      { id: 'clear', kind: 'clear-profile-property', propertyId: 'count' },
      {
        id: 'structured',
        kind: 'set-profile-property',
        propertyId: 'data',
        value: { nested: [1, { id: 'literal' }] },
      },
    ]) {
      const command = gameplayCommandSchema.parse(value);
      expect(
        compiledGameplayCommandSchema.parse(compileGameplayCommand(project, command, '/command')),
      ).toEqual(command);
    }
  });
  it('keeps focused limits and shader variants closed and in native parity', () => {
    expect(shaderVariantValues).toEqual(['glsl-330', 'essl-300', 'metal']);
    expect(FOCUSED_PREVIEW_RESOURCE_LIMITS).toEqual({
      maxResourceBytes: 134_217_728,
      maxTotalResourceBytes: 536_870_912,
    });
    expect(FOCUSED_EDITOR_DOCUMENT_LIMITS).toEqual({
      maxRequestBytes: 16_777_216,
      maxSourceBytes: 4_194_304,
      maxStringBytes: 16_384,
      maxJsonDepth: 64,
      maxLayouts: 512,
      maxResources: 16_384,
      maxItemsPerArray: 8_192,
      maxAdmissionItemsPerSource: 8_192,
    });
    const header = fs.readFileSync(
      path.resolve('../engine/include/noveltea/core/editor_preview_contracts.hpp'),
      'utf8',
    );
    expect(header).toContain('kFocusedPreviewMaxResourceBytes = 128U * 1024U * 1024U');
    expect(header).toContain('kFocusedPreviewMaxTotalResourceBytes = 512U * 1024U * 1024U');
    expect(header).toMatch(
      /struct FocusedEditorManifestProjection \{[\s\S]*std::string resource_id;[\s\S]*std::string source_kind;[\s\S]*std::string logical_path;[\s\S]*std::string content_hash;[\s\S]*std::uint64_t byte_size = 0;[\s\S]*std::string kind;[\s\S]*std::optional<std::string> sampling;/,
    );
    expect(header).toContain('max_request_bytes = 16U * 1024U * 1024U');
    expect(header).toContain('max_source_bytes = 4U * 1024U * 1024U');
    expect(header).toContain('max_string_bytes = 16U * 1024U');
    expect(header).toContain('max_json_depth = 64U');
    expect(header).toContain('max_layouts = 512U');
    expect(header).toContain("max_resources = 16'384U");
    expect(header).toContain("max_items_per_array = 8'192U");
    expect(header).toContain("max_admission_items_per_source = 8'192U");
  });

  it('strictly validates focused documents, manifests, and apply results', () => {
    const manifest = previewResourceManifestEntrySchema.parse({
      resourceId: 'asset:image',
      sourceKind: 'authoring-asset',
      assetId: 'image',
      kind: 'image',
      usageRoles: ['room-background'],
      fetchUrl: 'noveltea-asset://source/session/image',
      logicalPath: 'project:/assets/image.png',
      contentHash: hash,
      byteSize: 12,
      sampling: 'linear',
    });
    expect(projectNativeManifest([manifest])).toEqual([
      {
        resourceId: 'asset:image',
        sourceKind: 'authoring-asset',
        logicalPath: 'project:/assets/image.png',
        contentHash: hash,
        byteSize: 12,
        kind: 'image',
        assetId: 'image',
        sampling: 'linear',
      },
    ]);
    expect(() =>
      previewResourceManifestEntrySchema.parse({ ...manifest, sampling: undefined }),
    ).toThrow();
    expect(() =>
      previewResourceManifestEntrySchema.parse({
        ...manifest,
        fetchUrl: undefined,
        fetchProjectRelativePath: 'assets/image.png',
      }),
    ).toThrow();
    const nearestManifest = previewResourceManifestEntrySchema.parse({
      ...manifest,
      sampling: 'nearest',
    });
    expect(nearestManifest.kind === 'image' ? nearestManifest.sampling : undefined).toBe('nearest');
    expect(() =>
      previewResourceManifestEntrySchema.parse({
        ...manifest,
        kind: 'font',
        sampling: 'linear',
      }),
    ).toThrow();
    const request = focusedEditorDocumentRequestEnvelopeSchema.parse({
      protocol: 'noveltea.focused-editor-document',
      protocolVersion: 1,
      requestId: 'request-1',
      applySequence: 1,
      projectInstanceId: 'project',
      resourceStageGeneration: 1,
      kind: 'layout-preview',
      recordId: 'layout',
      revision: hash,
      resourceRevision: hash,
      resources: projectNativeManifest([manifest]),
      data: {},
    });
    expect(encodeFocusedEditorDocumentRequest(request)).toContain('"protocolVersion":1');
    expect(() =>
      focusedEditorDocumentRequestEnvelopeSchema.parse({ ...request, protocolVersion: 2 }),
    ).toThrow();
    expect(() =>
      previewResourceManifestEntrySchema.parse({ ...manifest, unknown: true }),
    ).toThrow();
    expect(() =>
      focusedRecordPreviewDocumentSchema.parse({
        kind: 'room-preview',
        recordId: 'room',
        revision: hash,
        projectInstanceId: 'project',
        projectRevision: 1,
        inputRevision: hash,
        resourceRevision: hash,
        resources: [manifest],
        data: {},
        unknown: true,
      }),
    ).toThrow();
    expect(
      appliedPreviewDocumentResultSchema.parse({
        disposition: 'applied',
        projectInstanceId: 'project',
        kind: 'room-preview',
        recordId: 'room',
        revision: hash,
        resourceStageGeneration: 1,
      }).disposition,
    ).toBe('applied');
    const roomRequest = focusedPreviewRequestSchema(roomPreviewInputsSchema).parse({
      root: { kind: 'room-preview', recordId: 'room' },
      inputs: { displayPreference: { mode: 'project' } },
    });
    expect(roomRequest.root.recordId).toBe('room');
    expect(
      layoutPreviewInputsSchema.parse({
        displayPreference: {
          mode: 'custom',
          aspectRatio: { width: 16, height: 9 },
          orientation: 'landscape',
        },
      }),
    ).toBeTruthy();
    expect(shaderPreviewInputsSchema.parse({})).toEqual({});
    expect(() => shaderPreviewInputsSchema.parse({ variant: 'invalid-variant' })).toThrow();
    expect(() =>
      roomPreviewInputsSchema.parse({ displayPreference: { mode: 'project' }, unknown: true }),
    ).toThrow();
  });

  it('pins the complete source-analysis contract and accepts explicit fallback metadata', () => {
    expect(AUTHORING_SOURCE_ANALYZER_VERSION).toBe('lua-rml-v4');
    expect(LUA_REFERENCE_ANALYSIS_LIMITS.maxSnapshotBytes).toBe(64 * 1024 * 1024);
    const dependency = luaExplicitDependenciesSchema.parse({
      targets: [{ kind: 'record', collection: 'rooms', id: 'hall' }],
    });
    expect(luaExplicitDependenciesSchema.parse(dependency)).toEqual(dependency);
    expect(
      conditionSchema.parse({
        kind: 'lua-predicate',
        source: 'can_enter()',
        additionalDependencies: dependency,
      }),
    ).toMatchObject({ additionalDependencies: dependency });
    expect(
      textSourceSchema.parse({
        kind: 'lua-expression',
        source: 'label()',
        additionalDependencies: dependency,
      }),
    ).toMatchObject({ additionalDependencies: dependency });
    expect(conditionSchema.parse({ kind: 'lua-predicate', source: 'can_enter()' })).toMatchObject({
      additionalDependencies: { targets: [] },
    });
    expect(textSourceSchema.parse({ kind: 'lua-expression', source: 'label()' })).toMatchObject({
      additionalDependencies: { targets: [] },
    });
    const layout = defaultLayoutData('Layout');
    expect(
      layoutDataSchema.parse({
        ...layout,
        script: { enabled: true },
      }).script,
    ).toMatchObject({ additionalDependencies: { targets: [] } });
    expect(AUTHORING_LUA_EXECUTION_SURFACES).toEqual([
      'script-record',
      'layout-rml',
      'layout-dedicated-lua',
      'shared-lua-predicate',
      'shared-lua-expression',
      'shared-run-lua-effect',
      'scene-run-lua-step',
      'dialogue-run-lua-segment',
    ]);
    expect(isSupportedLuaExplicitFallbackOwner('/rooms/room/data/exits/0/condition')).toBe(true);
    expect(isSupportedLuaExplicitFallbackOwner('/layouts/hud/data/script')).toBe(true);
    expect(isSupportedLuaExplicitFallbackOwner('/rooms/room/data/lifecycle/canEnter')).toBe(false);
    expect(validateLuaExplicitFallbackOwner('/verbs/use/data/availability', dependency)).toEqual([
      expect.objectContaining({ severity: 'warning' }),
    ]);
    expect(validateLuaExplicitFallbackOwner('/scenes/intro/data/steps/0', dependency)).toEqual([
      expect.objectContaining({ severity: 'warning' }),
    ]);
  });

  it('accepts the shared recursive typed Condition vocabulary', () => {
    expect(
      conditionSchema.parse({
        kind: 'all',
        conditions: [
          {
            kind: 'property-comparison',
            owner: { kind: 'interaction-slot', slotId: 'target' },
            propertyId: 'enabled',
            operator: 'truthy',
          },
          {
            kind: 'not',
            condition: {
              kind: 'trait-presence',
              owner: {
                kind: 'interactable',
                interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
              },
              trait: { $ref: { collection: 'traits', id: 'locked' } },
              present: true,
            },
          },
          {
            kind: 'location-comparison',
            subject: { kind: 'command-result', bindingId: 'created' },
            operator: 'equal',
            location: { kind: 'room', room: { kind: 'current-room' } },
          },
          {
            kind: 'inventory-quantity-comparison',
            inventory: {
              kind: 'owner-inventory',
              owner: { kind: 'interaction-slot', slotId: 'container' },
              inventoryId: 'contents',
            },
            matcher: {
              definition: { $ref: { collection: 'interactables', id: 'coin' } },
              traits: [{ $ref: { collection: 'traits', id: 'currency' } }],
              properties: [{ propertyId: 'quality', value: 'mint' }],
              exact: { kind: 'command-result', bindingId: 'created' },
            },
            operator: 'greater-equal',
            quantity: 2,
          },
        ],
      }),
    ).toMatchObject({ kind: 'all', conditions: expect.any(Array) });
  });

  it('keeps focused preview contracts free of compiled publication imports', () => {
    for (const relative of [
      'src/shared/focused-preview-contracts.ts',
      'src/shared/project-schema/authoring-lua-analysis.ts',
      'src/shared/authoring-dependency-contracts.ts',
    ]) {
      const source = fs.readFileSync(path.resolve(relative), 'utf8');
      expect(source).not.toMatch(
        /authoring-compiler|runtime-artifact-preparation|compiled-artifact-publication/,
      );
    }
  });

  it('defines the production Room document strictly', () => {
    const base = {
      schema: 'noveltea.room-preview',
      environment: {
        profile: { name: 'Desktop', nativeResolution: { width: 1920, height: 1080 } },
        project: {
          referenceResolution: { width: 1920, height: 1080 },
          worldRasterPolicy: 'capped',
          barColor: '#000000',
          accessibility: {
            uiScale: { enabled: true, minimum: 0.75, maximum: 1.5 },
            textScale: { enabled: true, minimum: 0.75, maximum: 1.5 },
          },
        },
      },
      room: {
        roomId: 'room',
        recordLabel: 'Room',
        displayName: 'Room',
        visit: { visitIndex: 1, sourceRoomId: null, entryExitId: null },
      },
      luaAdmission: {
        definitions: [],
        variableIds: [],
        properties: [],
        interactableLocationIds: [],
        compositionDraftCharacterIds: [],
        compositionDraftInteractableIds: [],
      },
      queryState: { variables: [], properties: [], definitions: [], interactableLocations: [] },
      shaderMaterials: { schema: 'noveltea.shader-materials', shaders: {}, materials: {} },
      cursors: {
        defaultCursor: 'default',
        pointerCursor: 'pointer',
        hotspotCursor: 'pointer',
        named: [],
      },
      world: {
        placements: [],
        cast: [],
        interactables: [],
        overlays: [],
        inputRegions: [],
      },
      spatial: { stages: [], mounts: [], roomStageMounts: { room: [] } },
      layouts: [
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
      ],
      ui: {
        description: { markup: 'plain', source: { kind: 'resolved', text: '' } },
        exits: [],
      },
      composition: null,
    } as const;
    expect(roomPreviewDocumentSchema.parse(base).schema).toBe('noveltea.room-preview');
    expect(() => roomPreviewDocumentSchema.parse({ ...base, unknown: true })).toThrow();
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        environment: {
          ...base.environment,
          profile: { ...base.environment.profile, unknown: true },
        },
      }),
    ).toThrow();
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        world: { ...base.world, background: { color: '#ffffff' } },
      }),
    ).toThrow();
    const { spatial: _spatial, ...missingStack } = base;
    expect(() => roomPreviewDocumentSchema.parse(missingStack)).toThrow();
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        spatial: { ...base.spatial, roomStageMounts: {} },
      }),
    ).toThrow();
    for (const field of [
      'background',
      'presentationSpace',
      'anchors',
      'persistentCharacters',
      'props',
      'environments',
      'hotspots',
    ]) {
      expect(() =>
        roomPreviewDocumentSchema.parse({
          ...base,
          world: { ...base.world, [field]: [] },
        }),
      ).toThrow();
    }
    const interactable = {
      occurrenceId: 'key-entry',
      interactableId: 'key-instance',
      condition: { kind: 'always' as const },
      placementId: 'key-placement',
      visual: null,
      materialId: null,
      materialParameters: [],
      materialTextures: [],
      enabled: true,
      visible: true,
      occurrenceVisible: true,
      order: 0,
    };
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        world: {
          ...base.world,
          interactables: [{ ...interactable, materialParameters: undefined }],
        },
      }),
    ).toThrow();
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        world: {
          ...base.world,
          interactables: [{ ...interactable, materialTextures: undefined }],
        },
      }),
    ).toThrow();
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        layouts: [
          {
            instanceId: 'game-hud',
            layoutId: null,
            mount: { kind: 'game-hud' },
            source: { kind: 'builtin-game-hud' },
            scriptEnabled: false,
            containsDedicatedLuaSource: false,
            containsExecutableRmlLua: false,
            scalePolicy: { ui: 'inherit', text: 'inherit', unknown: true },
          },
        ],
      }),
    ).toThrow();
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        composition: { moduleId: 'compose', exportName: 'compose', source: { kind: 'inline' } },
      }),
    ).toThrow();
    expect(
      roomPreviewDocumentSchema.parse({
        ...base,
        composition: {
          moduleId: 'compose',
          exportName: 'compose',
          source: { kind: 'project-file', logicalPath: 'project:/scripts/compose.lua' },
        },
      }).composition?.source,
    ).toEqual({ kind: 'project-file', logicalPath: 'project:/scripts/compose.lua' });
    expect(() =>
      roomPreviewDocumentSchema.parse({
        ...base,
        composition: {
          moduleId: 'compose',
          exportName: 'compose',
          source: { kind: 'asset', logicalPath: 'project:/scripts/compose.lua' },
        },
      }),
    ).toThrow();
  });

  it('rejects obsolete Asset-backed dedicated Lua in focused Layout preview contracts', () => {
    const obsolete = {
      instanceId: 'room-overlay:hud',
      layoutId: 'hud',
      mount: { kind: 'room-overlay', overlayId: 'hud', order: 0, visible: true },
      source: {
        kind: 'authored',
        layoutKind: 'fragment',
        templateId: 'layout-fragment-host-v1',
        sourceUrl: 'project:/__noveltea_inline_layout_hud.rml',
        defaultParent: null,
        scopedStyles: true,
        scriptNamespace: null,
        rml: { kind: 'inline', text: '<div />' },
        rcss: { kind: 'inline', text: '' },
        lua: { kind: 'asset', logicalPath: 'project:/scripts/ui/hud.lua' },
      },
      scriptEnabled: true,
      containsDedicatedLuaSource: true,
      containsExecutableRmlLua: false,
      contract: { inputs: [], signals: [], state: null },
      scalePolicy: { ui: 'inherit', text: 'inherit' },
    };

    expect(focusedRoomLayoutDefinitionSchema.safeParse(obsolete).success).toBe(false);
  });

  it('adds Layout templates and fallback metadata without changing compiled gameplay bytes', () => {
    const project = createAuthoringProject({ id: 'metadata', name: 'Metadata' });
    const room = defaultRoomData('Room');
    room.description.source = { kind: 'lua-expression', source: 'label()' };
    room.scriptHooks = [
      {
        hook: 'resolve',
        handler: {
          module: { $ref: { collection: 'scripts', id: 'compose' } },
          export: 'compose',
        },
      },
    ];
    project.rooms.room = { id: 'room', label: 'Room', data: room };
    project.scripts.compose = {
      id: 'compose',
      label: 'Compose',
      data: defaultScriptModuleData(),
    };
    const layout = defaultLayoutData('Layout');
    project.layouts.layout = { id: 'layout', label: 'Layout', data: layout };
    project.entrypoint = { kind: 'room', id: 'room' };
    const before = lowerSharedAuthoringProject(project);
    expect(before.draft, JSON.stringify(before.diagnostics)).toBeDefined();
    if (!before.draft) return;

    project.rooms.room!.data = roomDataSchema.parse({
      ...room,
      description: {
        ...room.description,
        source: {
          ...room.description.source,
          additionalDependencies: { targets: [] },
        },
      },
    });
    project.layouts.layout!.data = layoutDataSchema.parse({
      ...layout,
      script: { ...layout.script, additionalDependencies: { targets: [] } },
      dependencies: { ...layout.dependencies, templates: [] },
    });
    expect(project.layouts.layout.data.dependencies.templates).toEqual([]);
    const after = lowerSharedAuthoringProject(project);
    expect(after.draft, JSON.stringify(after.diagnostics)).toBeDefined();
    if (!after.draft) return;
    const clean = after.draft;
    expect(JSON.stringify(clean)).not.toContain('additionalDependencies');
    expect(JSON.stringify(clean)).not.toContain('templates');
    expect(after.draft).toEqual(before.draft);
  });
});
