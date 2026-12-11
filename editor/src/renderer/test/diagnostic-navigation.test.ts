import { describe, expect, it } from 'vite-plus/test';
import {
  parseJsonPointer,
  resolveProjectDiagnosticTarget,
  resolveRepairDiagnosticTarget,
} from '@/diagnostics/diagnostic-navigation';
import {
  createAuthoringProject,
  type AuthoringProject,
} from '../../shared/project-schema/authoring-project';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';

function projectWithRecords(): AuthoringProject {
  const project = createAuthoringProject();
  project.characters.dfs = {
    id: 'dfs',
    label: 'DFS',
    data: {
      profiles: [
        {
          id: 'stage',
          poses: [{ id: 'idle' }, { id: 'wave' }],
        },
      ],
      expressions: [{ id: 'neutral' }],
      appearances: [{ id: 'formal' }],
    } as never,
  };
  project.layouts.room_1 = { id: 'room_1', label: 'Room Layout', data: {} as never };
  project.rooms.foyer = {
    id: 'foyer',
    label: 'Foyer',
    data: {
      stages: [{ inline: { id: 'default' } }],
      exits: [{ id: 'north-door' }],
      features: [{ id: 'door' }],
      regionBindings: [],
    } as never,
  };
  project.interactables.door = {
    id: 'door',
    label: 'Door',
    data: {
      presentation: {
        inputRegions: [{ id: 'handle' }],
      },
    } as never,
  };
  project.interactions.inspect = {
    id: 'inspect',
    label: 'Inspect',
    data: { rules: [{ id: 'handle-rule' }] } as never,
  };
  project.dialogues.intro = {
    id: 'intro',
    label: 'Intro',
    data: {
      blocks: [{ id: 'start', segments: [{ id: 'line-1' }] }],
      edges: [{ id: 'choice-1', fromBlockId: 'start', toBlockId: 'start' }],
    } as never,
  };
  project.scenes.opening = {
    id: 'opening',
    label: 'Opening',
    data: {
      steps: [{ id: 'show-bg' }, { id: 'say-hi' }],
    } as never,
  };
  project.tests.smoke = {
    id: 'smoke',
    label: 'Smoke',
    data: {
      steps: [{ id: 'continue-start' }],
    } as never,
  };
  project.assets.logo = {
    id: 'logo',
    label: 'Logo',
    data: {
      kind: 'binary',
      source: { type: 'project-file', path: 'assets/logo.bin' },
      aliases: [],
      imageMetadata: null,
      attachments: [{ path: 'support/sources/drawing.psd', purpose: 'authoring-source' }],
    },
  };
  project.materials.tint = { id: 'tint', label: 'Tint', data: {} as never };
  project.variables.score = { id: 'score', label: 'Score', data: {} as never };
  return project;
}

describe('diagnostic navigation', () => {
  it('opens a physical source diagnostic at its native line and column', () => {
    const project = projectWithRecords();
    const source = {
      id: 'shaders/effects/blur.sc',
      displayPath: 'shaders/effects/blur.sc',
      projectRelativePath: 'shaders/effects/blur.sc',
      kind: 'shader' as const,
      text: true,
    };
    expect(
      resolveProjectDiagnosticTarget(
        project,
        {
          path: '/shaders',
          sourcePath: source.projectRelativePath,
          line: 17,
          column: 9,
        },
        [source],
      ),
    ).toMatchObject({
      tab: { editorType: 'source-file', resource: { sourceId: source.id } },
      target: { id: 'source.line', payload: { line: 17, column: 9 } },
    });
    expect(
      resolveProjectDiagnosticTarget(
        project,
        {
          path: '/shaders',
          sourcePath: 'shaders/outside.sc',
          line: 1,
        },
        [source],
      ),
    ).toBeNull();
  });

  it('navigates Asset attachment diagnostics to the exact associated file', () => {
    const project = projectWithRecords();
    expect(
      resolveProjectDiagnosticTarget(project, '/assets/logo/data/attachments/0/sourceBaselineHash')
        ?.target?.id,
    ).toBe('asset.attachment.support%2Fsources%2Fdrawing.psd');
    expect(
      resolveProjectDiagnosticTarget(project, '/assets/logo/data/attachments')?.target?.id,
    ).toBe('asset.attachments');
  });
  it('parses JSON pointer escapes', () => {
    expect(parseJsonPointer('/rooms/a~1b/data/~0key')).toEqual(['rooms', 'a/b', 'data', '~key']);
  });

  it('resolves character preview and collection sections', () => {
    const project = projectWithRecords();

    expect(resolveProjectDiagnosticTarget(project, '/characters/dfs/data/preview')).toMatchObject({
      tab: { editorType: 'character-detail', resource: { stableId: 'record:characters:dfs' } },
      target: { id: 'character.preview' },
    });
    expect(
      resolveProjectDiagnosticTarget(
        project,
        '/characters/dfs/data/profiles/0/poses/1/layers/0/visual/animation/$ref',
      )?.target?.id,
    ).toBe('character.profile.stage.pose.wave');
    expect(
      resolveProjectDiagnosticTarget(project, '/characters/dfs/data/expressions/0/profiles/0')
        ?.target?.id,
    ).toBe('character.expression.neutral');
    expect(
      resolveProjectDiagnosticTarget(project, '/characters/dfs/data/appearances/0/profiles/0')
        ?.target?.id,
    ).toBe('character.appearance.formal');
    expect(
      resolveProjectDiagnosticTarget(project, '/characters/dfs/data/profiles/9/poses/0')?.target
        ?.id,
    ).toBe('character.profiles');
  });

  it('resolves layouts, rooms, project settings, and entrypoint paths', () => {
    const project = projectWithRecords();

    expect(
      resolveProjectDiagnosticTarget(project, '/layouts/room_1/data/rcss/sourceText')?.target?.id,
    ).toBe('layout.source.rcss');
    expect(
      resolveProjectDiagnosticTarget(project, '/layouts/room_1/data/rml/sourceText')?.target?.id,
    ).toBe('layout.source.rml');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/stages/0/inline/nodes/0')?.target
        ?.id,
    ).toBe('room.stages');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/features/0')?.target?.id,
    ).toBe('room.feature.door');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/exits/0/target/$ref')?.target?.id,
    ).toBe('room.exit.north-door');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/lifecycle/canEnter')?.target?.id,
    ).toBe('room.lifecycle');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/dropSurfaces/0')?.target?.id,
    ).toBe('room.dropSurfaces');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/regionBindings/0/target/featureId')
        ?.target?.id,
    ).toBe('room.regionBindings');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/reachability/0')?.target?.id,
    ).toBe('room.reachability');
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/data/scriptHooks/resolve')?.target?.id,
    ).toBe('room.script-hooks');
    expect(
      resolveProjectDiagnosticTarget(
        project,
        '/interactables/door/data/presentation/inputRegions/0/target/featureId',
      )?.target?.id,
    ).toBe('interactable.hotspot.handle');
    expect(
      resolveProjectDiagnosticTarget(project, '/interactables/door/data/presentation/inputRegions')
        ?.target?.id,
    ).toBe('interactable.hotspots');
    expect(
      resolveProjectDiagnosticTarget(project, '/interactables/door/data/presentation/visual/image')
        ?.target?.id,
    ).toBe('interactable.visual');
    expect(
      resolveProjectDiagnosticTarget(project, '/interactables/door/data/presentation/material')
        ?.target?.id,
    ).toBe('interactable.material');
    expect(
      resolveProjectDiagnosticTarget(
        project,
        '/interactions/inspect/data/rules/0/slots/0/selectors/0/subject/feature',
      )?.target?.id,
    ).toBe('interaction.rule.handle-rule');
    expect(resolveProjectDiagnosticTarget(project, '/project/name')?.target?.id).toBe(
      'projectSettings.field.projectName',
    );
    expect(resolveProjectDiagnosticTarget(project, '/project/version')?.target?.id).toBe(
      'projectSettings.field.projectVersion',
    );
    expect(resolveProjectDiagnosticTarget(project, '/project/version')?.target).toMatchObject({
      focus: true,
      flash: true,
    });
    expect(
      resolveProjectDiagnosticTarget(project, '/settings/startup/initScript')?.target?.id,
    ).toBe('projectSettings.startup');
    expect(
      resolveProjectDiagnosticTarget(project, '/settings/ui/systemLayouts/title/$ref')?.target?.id,
    ).toBe('projectSettings.field.systemLayout.title');
    expect(
      resolveProjectDiagnosticTarget(project, '/settings/text/defaultFont/$ref')?.target?.id,
    ).toBe('projectSettings.field.defaultFont');
    expect(
      resolveProjectDiagnosticTarget(project, '/settings/display/referenceResolution/width')?.target
        ?.id,
    ).toBe('projectSettings.field.referenceResolutionWidth');
    expect(
      resolveProjectDiagnosticTarget(project, '/settings/accessibility/textScale/maximum')?.target
        ?.id,
    ).toBe('projectSettings.field.textScaleMaximum');
    expect(resolveProjectDiagnosticTarget(project, '/settings/app/applicationId')?.target?.id).toBe(
      'projectSettings.field.applicationId',
    );
    expect(
      resolveProjectDiagnosticTarget(
        project,
        '/settings/presentation/roomNavigationTransition/durationMs',
      )?.target,
    ).toMatchObject({ id: 'projectSettings.field.transitionDuration', focus: true });
    expect(resolveProjectDiagnosticTarget(project, '/entrypoint')?.target?.id).toBe(
      'projectSettings.field.entrypoint',
    );
  });

  it('routes Room Trait and local Property diagnostics to the Properties editor', () => {
    const project = projectWithRecords();

    expect(resolveProjectDiagnosticTarget(project, '/rooms/foyer/traits')?.target?.id).toBe(
      'room.properties',
    );
    expect(
      resolveProjectDiagnosticTarget(project, '/rooms/foyer/localProperties/0/value')?.target?.id,
    ).toBe('room.properties');
  });

  it('routes exact Instance Property diagnostics through canonical Stage slot claims', () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Foyer');
    room.stages = [
      {
        inline: {
          id: 'default',
          space: 'canvas-2d',
          nodes: [{ id: 'key-node', bounds: { x: 0.1, y: 0.1, width: 0.2, height: 0.2 } }],
        },
        slotClaims: [
          {
            node: ['key-node'],
            placementId: 'key-slot',
            occupants: [
              {
                id: 'key-occurrence',
                interactable: { $ref: { registry: 'interactableInstances', id: 'key-instance' } },
                condition: { kind: 'always' },
                visible: true,
              },
            ],
          },
        ],
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    project.interactables.key = {
      id: 'key',
      label: 'Key',
      data: defaultInteractableData('Key'),
    };
    project.interactableInstances['key-instance'] = defaultInteractableInstanceData(
      'key-instance',
      'key',
      { kind: 'room', room: { $ref: { collection: 'rooms', id: 'foyer' } } },
    );
    expect(
      resolveProjectDiagnosticTarget(project, {
        path: '/interactableInstances/key-instance/localProperties',
        navigation: {
          kind: 'interactable-instance-property',
          instanceId: 'key-instance',
          propertyId: 'quality',
        },
      }),
    ).toMatchObject({
      tab: { editorType: 'room-detail', resource: { stableId: 'record:rooms:foyer' } },
      target: { payload: { placementId: 'key-slot' } },
    });
  });

  it('resolves coarse targets for common record families and ignores unknown paths', () => {
    const project = projectWithRecords();

    expect(
      resolveProjectDiagnosticTarget(project, '/dialogues/intro/data/blocks/0')?.target?.id,
    ).toBe('dialogue.block.start');
    expect(
      resolveProjectDiagnosticTarget(
        project,
        '/dialogues/intro/data/blocks/0/segments/0/text/source',
      )?.target?.id,
    ).toBe('dialogue.segment.line-1');
    expect(
      resolveProjectDiagnosticTarget(project, '/dialogues/intro/data/edges/0/toBlockId')?.target
        ?.id,
    ).toBe('dialogue.edge.choice-1');
    expect(
      resolveProjectDiagnosticTarget(project, '/dialogues/intro/data/blocks/9')?.target?.id,
    ).toBe('dialogue.summary');
    expect(
      resolveProjectDiagnosticTarget(project, '/scenes/opening/data/steps/1')?.target?.id,
    ).toBe('scene.step.say-hi');
    expect(
      resolveProjectDiagnosticTarget(project, '/scenes/opening/data/steps/9')?.target?.id,
    ).toBe('scene.summary');
    expect(resolveProjectDiagnosticTarget(project, '/tests/smoke/data/steps/0')?.target?.id).toBe(
      'test.step.continue-start',
    );
    expect(resolveProjectDiagnosticTarget(project, '/tests/smoke/data/steps/9')?.target?.id).toBe(
      'test.summary',
    );
    expect(
      resolveProjectDiagnosticTarget(project, '/assets/logo/data/source/path')?.tab.editorType,
    ).toBe('asset-detail');
    expect(resolveProjectDiagnosticTarget(project, '/materials/tint/data')?.tab.editorType).toBe(
      'material-detail',
    );
    expect(resolveProjectDiagnosticTarget(project, '/shaders/flat/data')).toBeNull();
    expect(
      resolveProjectDiagnosticTarget(project, '/variables/score/data/defaultValue'),
    ).toMatchObject({
      tab: { editorType: 'variables', resource: { stableId: 'variables' } },
      target: { id: 'variable.row.score' },
    });
    expect(resolveProjectDiagnosticTarget(project, '/characters/missing/data/preview')).toBeNull();
    expect(resolveProjectDiagnosticTarget(project, 'not/a/pointer')).toBeNull();
  });

  it('prefers a safe structured field, but uses exact physical source anchors for invalid YAML', () => {
    const project = projectWithRecords();
    const sourceFiles = [
      {
        id: 'scripts/room-source.lua',
        displayPath: 'scripts/room-source.lua',
        projectRelativePath: 'scripts/room-source.lua',
        kind: 'lua' as const,
        text: true,
      },
    ];
    expect(
      resolveRepairDiagnosticTarget(
        project,
        {
          code: 'room.invalid-data',
          severity: 'error',
          path: '/rooms/foyer/data',
          sourcePath: 'scripts/room-source.lua',
          line: 8,
          column: 11,
          message: 'Invalid Room field',
        },
        sourceFiles,
      )?.tab.editorType,
    ).toBe('room-detail');
    expect(
      resolveRepairDiagnosticTarget(
        project,
        {
          code: 'native.source.invalid',
          severity: 'error',
          path: '/rooms/foyer/data',
          sourcePath: 'scripts/room-source.lua',
          line: 8,
          column: 11,
          message: 'Malformed YAML source',
        },
        sourceFiles,
      ),
    ).toMatchObject({
      tab: { editorType: 'source-file' },
      target: { id: 'source.line', payload: { line: 8, column: 11 } },
    });

    expect(
      resolveRepairDiagnosticTarget(
        project,
        {
          code: 'record.normalization.failed',
          severity: 'error',
          path: '/rooms/foyer/data',
          sourcePath: 'records/rooms/foyer.yaml',
          line: 14,
          column: 2,
          message: 'Unsupported record shape',
        },
        [
          ...sourceFiles,
          {
            id: 'records/rooms/foyer.yaml',
            displayPath: 'records/rooms/foyer.yaml',
            projectRelativePath: 'records/rooms/foyer.yaml',
            kind: 'yaml',
            text: true,
          },
        ],
      ),
    ).toMatchObject({
      tab: { editorType: 'source-file' },
      target: { id: 'source.line', payload: { line: 14, column: 2 } },
    });
  });
});
