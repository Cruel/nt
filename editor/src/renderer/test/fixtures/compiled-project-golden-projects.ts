import {
  assetDataFromImportMetadata,
  type AssetKind,
} from '../../../shared/project-schema/authoring-assets';
import { defaultArchetypeData } from '../../../shared/project-schema/authoring-archetypes';
import {
  characterAssetRef,
  defaultCharacterData,
} from '../../../shared/project-schema/authoring-characters';
import {
  defaultDialogueBlock,
  defaultDialogueData,
  defaultDialogueSegment,
} from '../../../shared/project-schema/authoring-dialogues';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
  interactableAssetRef,
  interactableMaterialRef,
} from '../../../shared/project-schema/authoring-interactables';
import { defaultInteractionData } from '../../../shared/project-schema/authoring-interactions';
import {
  defaultLayoutData,
  layoutRecordRef,
} from '../../../shared/project-schema/authoring-layouts';
import { defaultMapData } from '../../../shared/project-schema/authoring-maps';
import { defaultMaterialData } from '../../../shared/project-schema/authoring-materials';
import { emptyMaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import {
  createAuthoringProject,
  type AuthoringProject,
} from '../../../shared/project-schema/authoring-project';
import { assetRef as projectAssetRef } from '../../../shared/project-schema/authoring-project-settings';
import { testTranslation } from './localization-workflow';
import {
  defaultRoomData,
  roomAssetRef,
  roomLayoutRef,
  roomRoomRef,
} from '../../../shared/project-schema/authoring-rooms';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneAssetRef,
  sceneCharacterRef,
  sceneDialogueRef,
  sceneLayoutRef,
  sceneMaterialRef,
  sceneRoomRef,
  sceneSceneRef,
  sceneVariableRef,
} from '../../../shared/project-schema/authoring-scenes';
import { defaultScriptModuleData } from '../../../shared/project-schema/authoring-script-modules';
import { defaultVariableData } from '../../../shared/project-schema/authoring-variables';
import { defaultVerbData } from '../../../shared/project-schema/authoring-verbs';

const assetReference = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
const characterReference = (id: string) => ({ $ref: { collection: 'characters' as const, id } });
const dialogueReference = (id: string) => ({ $ref: { collection: 'dialogues' as const, id } });
const interactableReference = (id: string) => ({
  $ref: { collection: 'interactables' as const, id },
});
const interactableInstanceReference = (id: string) => ({
  $ref: { registry: 'interactableInstances' as const, id },
});
const roomReference = (id: string) => ({ $ref: { collection: 'rooms' as const, id } });
const sceneReference = (id: string) => ({ $ref: { collection: 'scenes' as const, id } });
const variableReference = (id: string) => ({ $ref: { collection: 'variables' as const, id } });
const verbReference = (id: string) => ({ $ref: { collection: 'verbs' as const, id } });

const GOLDEN_DOCUMENT_RML_SOURCE = `<rml>\n<head>\n  <title>Default UI</title>\n</head>\n<body>\n  <div class="noveltea-layout-preview">\n    <h1>NovelTea Layout</h1>\n    <p>Edit this RML, RCSS, and Lua to build runtime UI.</p>\n    <button id="layout-preview-counter" onclick="layout_preview.on_click(event, element, document)">Clicked 0 times</button>\n  </div>\n</body>\n</rml>\n`;
const GOLDEN_DOCUMENT_RCSS_SOURCE = `body {\n  pointer-events: none;\n}\n\n.noveltea-layout-preview {\n  pointer-events: auto;\n  margin: 48px;\n  padding: 24px;\n  background-color: rgba(15, 23, 42, 214);\n  border-radius: 12px;\n}\n`;
const GOLDEN_DOCUMENT_LUA_SOURCE = `layout_preview = layout_preview or {}\nlayout_preview.click_count = layout_preview.click_count or 0\n\nfunction layout_preview.on_click(event, element, document)\n  layout_preview.click_count = layout_preview.click_count + 1\n  element.inner_rml = 'Clicked ' .. layout_preview.click_count .. ' times'\nend\n`;

function goldenDocumentLayoutData(label: string) {
  const data = defaultLayoutData(label, 'document');
  data.contract = { inputs: {}, signals: {} };
  data.rml.sourceText = GOLDEN_DOCUMENT_RML_SOURCE;
  data.rcss.sourceText = GOLDEN_DOCUMENT_RCSS_SOURCE;
  data.lua.sourceText = GOLDEN_DOCUMENT_LUA_SOURCE;
  return data;
}

function extensionOf(path: string): string {
  const index = path.lastIndexOf('.');
  return index >= 0 ? path.slice(index) : '';
}

function addAsset(
  project: AuthoringProject,
  id: string,
  kind: AssetKind,
  path: string,
  aliases: string[] = [],
): void {
  const metadata =
    kind === 'image'
      ? {
          kind,
          projectRelativePath: path,
          aliases,
          extension: extensionOf(path),
          contentHash: `golden-${id}`,
          imageMetadata: { width: 1920, height: 1080, hasAlpha: true, orientation: 1 as const },
        }
      : {
          kind,
          projectRelativePath: path,
          aliases,
          extension: extensionOf(path),
          contentHash: `golden-${id}`,
          imageMetadata: null,
        };
  project.assets[id] = {
    id,
    label: id,
    data: assetDataFromImportMetadata(metadata),
  };
}

function renameProject(project: AuthoringProject, id: string, name: string): void {
  const applicationId = `org.noveltea.${id}`;
  project.project = {
    ...project.project,
    id,
    name,
    description: `${name} decoder fixture.`,
  };
  if (project.settings.app) {
    project.settings.app = {
      ...project.settings.app,
      displayName: name,
      applicationId,
      saveNamespace: applicationId,
    };
  }
}

export function minimalGoldenProject(): AuthoringProject {
  const project = createAuthoringProject({ id: 'golden-minimal', name: 'Golden Minimal' });
  project.settings.ui.systemLayouts = {};
  project.scripts.bootstrap!.data.source = {
    kind: 'project-file',
    path: 'scripts/bootstrap.lua',
  };
  const room = defaultRoomData('Start');
  room.description = { markup: 'plain', source: { kind: 'inline', text: 'Minimal room.' } };
  project.rooms.start = { id: 'start', label: 'Start', data: room };
  project.entrypoint = { kind: 'room', id: 'start' };
  return project;
}

export function runtimePresentationDemoProject(): AuthoringProject {
  const project = minimalGoldenProject();
  addAsset(project, 'demo-notification', 'audio', 'audio/notification.mp3');
  project.rooms.start!.data.stages = [
    {
      inline: {
        id: 'default',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'background-color',
            plane: 'world-background',
            visualColor: '#204060',
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
          },
        ],
      },
    },
  ];
  return project;
}

export function canonicalLinearGoldenProject(): AuthoringProject {
  const project = createAuthoringProject({
    id: 'golden-canonical-linear',
    name: 'Golden Canonical Linear',
  });
  project.settings.ui.systemLayouts = {};

  const dialogue = defaultDialogueData('Conversation');
  dialogue.blocks[0] = {
    ...dialogue.blocks[0]!,
    type: 'sequence',
    defaultSpeaker: null,
    segments: [
      {
        ...defaultDialogueSegment('line', 'opening-line'),
        text: { markup: 'plain', source: { kind: 'inline', text: 'A linear conversation.' } },
        autosaveSafePoint: true,
      },
    ],
  };
  dialogue.completion = { kind: 'return' };
  project.dialogues.conversation = {
    id: 'conversation',
    label: 'Conversation',
    data: dialogue,
  };

  const scene = defaultSceneData('Opening');
  scene.stage = {
    kind: 'blank',
    background: { asset: null, materialApplication: null, color: '#0f172a', fit: 'cover' },
    layout: null,
  };
  scene.events = [
    {
      ...defaultSceneStep('call-dialogue'),
      id: 'conversation',
      dialogue: sceneDialogueRef('conversation'),
      startBlockId: 'start',
      autosaveSafePoint: true,
    },
  ];
  scene.terminal = { kind: 'complete-game' };
  project.scenes.opening = { id: 'opening', label: 'Opening', data: scene };
  project.entrypoint = { kind: 'scene', id: 'opening' };
  return project;
}

export function canonicalFlowGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-canonical-flow', 'Golden Canonical Flow');

  const dialogue = defaultDialogueData('Repeated Handoff');
  dialogue.blocks[0] = {
    ...dialogue.blocks[0]!,
    type: 'sequence',
    defaultSpeaker: null,
    segments: [
      {
        ...defaultDialogueSegment('line', 'first-line'),
        text: { markup: 'plain', source: { kind: 'inline', text: 'Before the flashback.' } },
      },
      { ...defaultDialogueSegment('handoff', 'first-handoff'), payload: 'first' },
      {
        ...defaultDialogueSegment('line', 'second-line'),
        text: { markup: 'plain', source: { kind: 'inline', text: 'After the flashback.' } },
      },
      { ...defaultDialogueSegment('handoff', 'second-handoff'), payload: 2 },
      {
        ...defaultDialogueSegment('line', 'third-line'),
        text: { markup: 'plain', source: { kind: 'inline', text: 'After the second handoff.' } },
      },
    ],
  };
  dialogue.completion = { kind: 'return' };
  project.dialogues.handoff = { id: 'handoff', label: 'Repeated Handoff', data: dialogue };

  const flashback = defaultSceneData('Flashback');
  flashback.stage = { kind: 'staged-room', room: sceneRoomRef('hall') };
  flashback.events = [
    {
      ...defaultSceneStep('show-text'),
      id: 'memory',
      text: { markup: 'plain', source: { kind: 'inline', text: 'A staged memory.' } },
      wait: 'input',
    },
  ];
  flashback.terminal = { kind: 'return', outcome: null };
  project.scenes.flashback = { id: 'flashback', label: 'Flashback', data: flashback };

  const parent = defaultSceneData('Handoff Parent');
  parent.stage = {
    kind: 'blank',
    background: { asset: null, materialApplication: null, color: '#111827', fit: 'cover' },
    layout: null,
  };
  parent.events = [
    {
      ...defaultSceneStep('call-dialogue'),
      id: 'dialogue',
      dialogue: sceneDialogueRef('handoff'),
      startBlockId: 'start',
    },
    {
      ...defaultSceneStep('call-scene'),
      id: 'flashback',
      scene: sceneSceneRef('flashback'),
      inputs: [],
    },
    { ...defaultSceneStep('resume-dialogue'), id: 'resume-first' },
    {
      ...defaultSceneStep('show-text'),
      id: 'between-handoffs',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Between handoffs.' } },
      wait: 'input',
    },
    { ...defaultSceneStep('resume-dialogue'), id: 'resume-second' },
  ];
  parent.terminal = { kind: 'complete-game' };
  project.scenes['handoff-parent'] = {
    id: 'handoff-parent',
    label: 'Handoff Parent',
    data: parent,
  };
  project.entrypoint = { kind: 'scene', id: 'handoff-parent' };
  return project;
}

export function canonicalFastForwardGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-canonical-fast-forward', 'Golden Canonical Fast Forward');

  const scene = defaultSceneData('Fast Forward');
  scene.stage = {
    kind: 'blank',
    background: { asset: null, materialApplication: null, color: '#0f172a', fit: 'cover' },
    layout: null,
  };
  scene.events = [
    {
      ...defaultSceneStep('show-text'),
      id: 'intro-text',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Intro' } },
      wait: 'input',
      autosaveSafePoint: true,
    },
    {
      ...defaultSceneStep('audio-cue'),
      id: 'skipped-audio',
      owner: 'invocation',
      action: 'play',
      purpose: 'sound-effect',
      lifetime: 'one-shot',
      pausePolicy: 'gameplay',
      asset: sceneAssetRef('audio-voice'),
      fadeMs: 0,
      gain: 1,
      pan: 0,
      panSource: null,
      waitForCompletion: true,
      causality: 'causal',
      synchronized: false,
      skipBehavior: 'stop',
      instanceId: null,
      replacementGroup: null,
    },
    {
      ...defaultSceneStep('run-lua'),
      id: 'semantic-effect',
      source:
        "local value, present, err = Game.prop('count'); assert(present, err); local ok, set_err = Game.set_prop('count', value + 1); assert(ok, set_err)",
      mayYield: false,
      autosaveSafePoint: false,
    },
    {
      ...defaultSceneStep('wait'),
      id: 'skippable-delay',
      waitKind: 'duration',
      durationMs: 1500,
      skippable: true,
    },
    {
      id: 'real-barrier',
      label: 'Real Barrier',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'input',
      skippable: false,
    },
    {
      ...defaultSceneStep('set-variable'),
      id: 'after-barrier',
      variable: sceneVariableRef('count'),
      value: 9,
    },
  ];
  scene.terminal = { kind: 'complete-game' };
  project.scenes['fast-forward'] = {
    id: 'fast-forward',
    label: 'Fast Forward',
    data: scene,
  };
  project.entrypoint = { kind: 'scene', id: 'fast-forward' };
  return project;
}

export function canonicalLayoutSignalGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-canonical-layout-signal', 'Golden Canonical Layout Signal');

  const statefulLayout = goldenDocumentLayoutData('Stateful Overlay');
  statefulLayout.target = 'room-overlay';
  statefulLayout.contract = {
    inputs: {},
    signals: {
      confirm: {
        fields: { accepted: { type: 'boolean', nullable: false, required: true } },
      },
    },
    state: {
      type: 'object',
      nullable: false,
      fields: {
        page: {
          required: true,
          shape: { type: 'integer', nullable: false, defaultValue: 0 },
        },
      },
      defaultValue: { page: 0 },
    },
  };
  project.layouts['stateful-overlay'] = {
    id: 'stateful-overlay',
    label: 'Stateful Overlay',
    data: statefulLayout,
  };

  const scene = defaultSceneData('Layout Signal');
  scene.stage = {
    kind: 'blank',
    background: { asset: null, materialApplication: null, color: '#111827', fit: 'cover' },
    layout: null,
  };
  scene.events = [
    {
      ...defaultSceneStep('set-layout'),
      id: 'mount-layout',
      owner: 'invocation',
      layout: sceneLayoutRef('stateful-overlay'),
      slot: 'custom',
      action: 'show',
    },
    {
      id: 'wait-confirm',
      label: 'Wait Confirm',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'layout-signal',
      owner: 'invocation',
      slot: 'custom',
      signalId: 'confirm',
      skippable: false,
    },
    {
      ...defaultSceneStep('set-variable'),
      id: 'signal-effect',
      variable: sceneVariableRef('count'),
      value: 7,
    },
    {
      ...defaultSceneStep('show-text'),
      id: 'signal-complete',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Signal accepted.' } },
      wait: 'input',
      autosaveSafePoint: true,
    },
  ];
  scene.terminal = { kind: 'complete-game' };
  project.scenes['layout-signal'] = {
    id: 'layout-signal',
    label: 'Layout Signal',
    data: scene,
  };
  project.entrypoint = { kind: 'scene', id: 'layout-signal' };
  return project;
}

export function comprehensiveGoldenProject(): AuthoringProject {
  const project = createAuthoringProject({
    id: 'golden-comprehensive',
    name: 'Golden Comprehensive',
    version: '1.0.0',
    author: 'NovelTea',
    description: 'Every compiled definition, declaration, localization, and resource family.',
  });

  addAsset(project, 'image-main', 'image', 'assets/images/main.png', ['main-image']);
  addAsset(project, 'font-main', 'font', 'assets/fonts/main.ttf', ['main-font']);
  addAsset(project, 'audio-voice', 'audio', 'assets/audio/voice.ogg');
  addAsset(project, 'text-rml', 'text', 'assets/ui/layout.rml');
  addAsset(project, 'text-rcss', 'text', 'assets/ui/layout.rcss');
  addAsset(project, 'data-config', 'data', 'assets/data/config.json');
  addAsset(project, 'binary-blob', 'binary', 'assets/binary/blob.bin');

  const material = defaultMaterialData('Sprite Material', 'engine-2d');
  project.materials['sprite-material'] = {
    id: 'sprite-material',
    label: 'Sprite Material',
    data: material,
  };
  project.materials['layout-material'] = {
    id: 'layout-material',
    label: 'Layout Material',
    data: defaultMaterialData('Layout Material', 'rmlui-decorator'),
  };

  const inlineLayout = goldenDocumentLayoutData('Inline HUD');
  inlineLayout.target = 'default-ui';
  inlineLayout.dependencies = {
    images: [assetReference('image-main')],
    fonts: [assetReference('font-main')],
    stylesheets: [assetReference('text-rcss')],
    materials: [emptyMaterialApplication('layout-material')],
    scripts: ['scripts/layout.lua'],
  };
  project.layouts['hud-inline'] = { id: 'hud-inline', label: 'Inline HUD', data: inlineLayout };

  const assetLayout = defaultLayoutData('Asset HUD', 'fragment');
  assetLayout.target = 'room-overlay';
  assetLayout.rml = {
    sourceMode: 'asset',
    sourceText: '',
    sourceAsset: assetReference('text-rml'),
  };
  assetLayout.rcss = {
    sourceMode: 'asset',
    sourceText: '',
    sourceAsset: assetReference('text-rcss'),
  };
  assetLayout.dependencies = {
    images: [assetReference('image-main')],
    fonts: [assetReference('font-main')],
    stylesheets: [assetReference('text-rcss')],
    materials: [emptyMaterialApplication('layout-material')],
    scripts: ['scripts/layout.lua'],
  };
  project.layouts['hud-assets'] = { id: 'hud-assets', label: 'Asset HUD', data: assetLayout };

  const inlineScript = defaultScriptModuleData();
  inlineScript.source = { kind: 'inline-lua', source: 'return { fixture = true }' };
  project.scripts['inline-module'] = {
    id: 'inline-module',
    label: 'Inline Module',
    data: inlineScript,
  };
  project.scripts['asset-module'] = {
    id: 'asset-module',
    label: 'File Module',
    data: {
      kind: 'script-module',
      source: { kind: 'project-file', path: 'scripts/layout.lua' },
    },
  };

  project.variables.flag = { id: 'flag', label: 'Flag', data: defaultVariableData('boolean') };
  const count = defaultVariableData('integer');
  count.value = 2;
  project.variables.count = { id: 'count', label: 'Count', data: count };
  const ratio = defaultVariableData('number');
  ratio.value = 0.5;
  project.variables.ratio = { id: 'ratio', label: 'Ratio', data: ratio };
  const playerName = defaultVariableData('string');
  playerName.value = 'Ada';
  project.variables['player-name'] = { id: 'player-name', label: 'Player Name', data: playerName };
  const moodVariable = defaultVariableData('enum');
  moodVariable.enumValues = ['calm', 'tense'];
  moodVariable.value = 'calm';
  project.variables['mood-variable'] = { id: 'mood-variable', label: 'Mood', data: moodVariable };

  project.traits['tense-room'] = {
    id: 'tense-room',
    label: 'Tense Room',
    description: 'Configures a tense mood while requiring visit tracking.',
    ownerKinds: ['room'],
    properties: [
      {
        id: 'mood',
        type: 'enum',
        nullable: false,
        enumValues: ['calm', 'tense'],
        defaultValue: 'tense',
      },
      { id: 'visit-count', type: 'integer', nullable: false },
    ],
  };
  project.traits['feature-enabled'] = {
    id: 'feature-enabled',
    label: 'Feature Enabled',
    description: 'Requires an enabled state for semantic Features.',
    ownerKinds: ['feature'],
    properties: [{ id: 'enabled', type: 'boolean', nullable: false }],
  };
  project.traits.currency = {
    id: 'currency',
    label: 'Currency',
    ownerKinds: ['interactable'],
    properties: [
      {
        id: 'quality',
        type: 'enum',
        nullable: false,
        enumValues: ['ordinary', 'polished'],
        defaultValue: 'polished',
      },
    ],
  };
  project.inventories = [{ id: 'inventory', label: 'Inventory' }];

  const credits = defaultInteractableData('Credits');
  credits.presentation = {
    visual: { kind: 'image', image: interactableAssetRef('image-main') },
    materialApplication: {
      material: interactableMaterialRef('sprite-material'),
      parameters: {},
      textures: {},
    },
    cursor: null,
    inputRegions: [],
  };
  project.interactables.credits = {
    id: 'credits',
    label: 'Credits',
    traits: ['currency'],
    data: credits,
  };
  project.interactableInstances.wallet = defaultInteractableInstanceData('wallet', 'credits', {
    kind: 'inventory',
    inventory: { owner: { kind: 'project' }, inventoryId: 'inventory' },
  });
  project.interactableInstances.wallet.editorLabel = 'Wallet credits';
  project.interactableInstances.wallet.localProperties.push({
    id: 'quality',
    type: 'enum',
    nullable: false,
    enumValues: ['ordinary', 'polished'],
    value: 'polished',
  });

  const hero = defaultCharacterData('Hero');
  hero.profiles[0]!.poses[0]!.layers[0]!.visual = {
    kind: 'image',
    image: characterAssetRef('image-main'),
  };
  hero.profiles[0]!.poses[0]!.layers[0]!.materialApplication =
    emptyMaterialApplication('sprite-material');
  hero.expressions[0]!.profiles = [
    {
      profileId: 'stage',
      layers: [
        {
          layerId: 'body',
          visual: { kind: 'image', image: characterAssetRef('image-main') },
          materialApplication: emptyMaterialApplication('sprite-material'),
        },
      ],
    },
  ];
  hero.inventories = [{ id: 'carried', label: 'Carried' }];
  hero.initialWorldState.location = { kind: 'room', room: roomReference('start') };
  project.characters.hero = {
    id: 'hero',
    label: 'Hero',
    localProperties: [
      { id: 'affinity', label: 'Affinity', type: 'number', nullable: false, value: 0.75 },
      { id: 'enabled', label: 'Enabled', type: 'boolean', nullable: false, value: true },
    ],
    data: hero,
  };

  const key = defaultInteractableData('Key');
  key.presentation.inputRegions = [];
  key.presentation = {
    visual: { kind: 'image', image: interactableAssetRef('image-main') },
    materialApplication: {
      material: interactableMaterialRef('sprite-material'),
      parameters: {},
      textures: {},
    },
    cursor: null,
    inputRegions: key.presentation.inputRegions,
  };
  key.inventories = [{ id: 'hidden', label: 'Hidden Compartment' }];
  project.interactables.key = {
    id: 'key',
    label: 'Key',
    defaultProperties: [
      { id: 'enabled', label: 'Enabled', type: 'boolean', nullable: false, defaultValue: true },
      {
        id: 'note',
        label: 'Note',
        type: 'string',
        nullable: true,
        defaultValue: 'brass key',
      },
    ],
    data: key,
  };

  const coin = defaultInteractableData('Coin');
  coin.inventories = [{ id: 'pouch', label: 'Coin Pouch' }];
  coin.presentation.inputRegions = [];
  coin.presentation = {
    visual: { kind: 'image', image: interactableAssetRef('image-main') },
    materialApplication: {
      material: interactableMaterialRef('sprite-material'),
      parameters: {},
      textures: {},
    },
    cursor: null,
    inputRegions: coin.presentation.inputRegions,
  };
  project.interactables.coin = { id: 'coin', label: 'Coin', data: coin };

  const dust = defaultInteractableData('Dust');
  dust.presentation.inputRegions = [];
  project.interactables.dust = { id: 'dust', label: 'Dust', data: dust };
  project.interactableInstances.key = defaultInteractableInstanceData('key', 'key', {
    kind: 'room',
    room: roomReference('start'),
  });
  project.interactableInstances.coin = defaultInteractableInstanceData('coin', 'coin');
  project.interactableInstances.dust = defaultInteractableInstanceData('dust', 'dust');

  const start = defaultRoomData('Start');
  start.stages = [
    {
      inline: {
        id: 'default',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'background-color',
            plane: 'world-background',
            visualColor: '#101820',
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
          },
          {
            id: 'background',
            plane: 'world-background',
            visual: { kind: 'image', image: roomAssetRef('image-main') },
            materialApplication: emptyMaterialApplication('sprite-material'),
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
          },
        ],
      },
    },
  ];
  start.description = { markup: 'active-text', source: { kind: 'localized', key: 'room.start' } };
  const startMount = start.stages[0]!;
  if (!('inline' in startMount)) throw new Error('Golden fixture requires an Inline Stage.');
  startMount.inline.nodes.push({
    id: 'start-overlay',
    plane: 'world-overlay',
    canvasLayout: {
      layout: roomLayoutRef('hud-assets'),
      mode: 'screen',
      condition: { kind: 'always' },
      order: 0,
    },
  });
  startMount.inline.nodes.push({
    id: 'key-node',
    bounds: { x: 192, y: 216, width: 384, height: 216 },
  });
  startMount.slotClaims = [
    {
      node: ['key-node'],
      placementId: 'key-placement',
      label: {
        markup: 'plain',
        source: { kind: 'lua-expression', source: 'return key_label()' },
      },
      occupants: [
        {
          id: 'key',
          interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
          condition: { kind: 'always' },
          visible: true,
        },
      ],
    },
  ];
  start.exits = [
    {
      id: 'north-exit',
      label: 'North',
      direction: 'north',
      target: roomRoomRef('hall'),
      condition: {
        kind: 'variable-comparison',
        variable: variableReference('flag'),
        operator: 'truthy',
      },
      onRejected: [],
    },
  ];
  start.lifecycle = {
    canEnter: { kind: 'always' },
    canLeave: { kind: 'lua-predicate', source: 'can_leave_start()' },
    beforeEnter: [],
    afterEnter: [],
    beforeLeave: [],
    afterLeave: [],
    onEnterRejected: [],
    onLeaveRejected: [],
  };
  start.scriptHooks = [
    {
      hook: 'before-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'bootstrap' } },
        export: 'before_enter_start',
      },
    },
    {
      hook: 'after-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'bootstrap' } },
        export: 'after_enter_start',
      },
    },
    {
      hook: 'before-leave',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'bootstrap' } },
        export: 'before_leave_start',
      },
    },
    {
      hook: 'after-leave',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'bootstrap' } },
        export: 'after_leave_start',
      },
    },
  ];
  project.rooms.start = {
    id: 'start',
    label: 'Start',
    localProperties: [
      {
        id: 'mood',
        label: 'Mood',
        description: 'Room mood',
        type: 'enum',
        nullable: false,
        enumValues: ['calm', 'tense'],
        value: 'calm',
      },
      { id: 'visit-count', label: 'Visit Count', type: 'integer', nullable: false, value: 1 },
    ],
    data: start,
  };

  const hall = defaultRoomData('Hall');
  hall.stages = [
    {
      inline: {
        id: 'default',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'background',
            plane: 'world-background',
            visual: { kind: 'image', image: roomAssetRef('image-main') },
            materialApplication: emptyMaterialApplication('sprite-material'),
            bounds: { x: 240, y: 0, width: 1440, height: 1080 },
          },
        ],
      },
    },
  ];
  hall.description = {
    markup: 'plain',
    source: { kind: 'lua-expression', source: 'return hall_description()' },
  };
  const hallMount = hall.stages[0]!;
  if (!('inline' in hallMount)) throw new Error('Golden fixture requires an Inline Stage.');
  hallMount.inline.nodes.push({
    id: 'hall-overlay',
    plane: 'world-overlay',
    visible: false,
    canvasLayout: {
      layout: roomLayoutRef('hud-inline'),
      mode: 'screen',
      condition: { kind: 'always' },
      order: 0,
    },
  });
  hallMount.inline.nodes.push({
    id: 'coin-node',
    bounds: { x: 1152, y: 648, width: 192, height: 108 },
  });
  hallMount.slotClaims = [
    {
      node: ['coin-node'],
      placementId: 'coin-placement',
      label: { markup: 'plain', source: { kind: 'inline', text: 'Coin' } },
    },
  ];
  hall.exits = [
    {
      id: 'south-exit',
      label: 'South',
      direction: 'south',
      target: roomRoomRef('start'),
      condition: { kind: 'always' },
      onRejected: [],
    },
    {
      id: 'east-exit',
      label: 'East',
      direction: 'east',
      target: roomRoomRef('tower'),
      condition: { kind: 'lua-predicate', source: 'tower_open()' },
      onRejected: [],
    },
  ];
  project.rooms.hall = {
    id: 'hall',
    label: 'Hall',
    traits: ['tense-room'],
    localProperties: [
      { id: 'visit-count', label: 'Visit Count', type: 'integer', nullable: false, value: 2 },
    ],
    data: hall,
  };

  const tower = defaultRoomData('Tower');
  tower.description = { markup: 'plain', source: { kind: 'inline', text: 'A quiet tower.' } };
  tower.exits = [
    {
      id: 'west-exit',
      label: 'West',
      direction: 'west',
      target: roomRoomRef('hall'),
      condition: { kind: 'always' },
      onRejected: [],
    },
  ];
  project.rooms.tower = { id: 'tower', label: 'Tower', data: tower };

  const look = defaultVerbData('Look');
  project.verbs.look = { id: 'look', label: 'Look', data: look };
  project.interactions.look = {
    id: 'look',
    label: 'Look Rules',
    data: defaultInteractionData(),
  };

  const opening = defaultSceneData('Opening');
  opening.events = [
    {
      ...defaultSceneStep('show-text'),
      id: 'opening-text',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Opening.' } },
    },
  ];
  project.scenes.opening = {
    id: 'opening',
    label: 'Opening',
    data: opening,
  };

  const intro = defaultDialogueData('Intro');
  intro.blocks[0] = {
    ...intro.blocks[0]!,
    type: 'sequence',
    defaultSpeaker: null,
    segments: [
      {
        ...defaultDialogueSegment('line', 'intro-line'),
        text: { markup: 'active-text', source: { kind: 'localized', key: 'dialogue.intro' } },
      },
    ],
  };
  project.dialogues.intro = {
    id: 'intro',
    label: 'Intro',
    data: intro,
  };

  const map = defaultMapData();
  map.presentation = {
    title: { markup: 'plain', source: { kind: 'localized', key: 'map.title' } },
    background: assetReference('image-main'),
    layout: layoutRecordRef('hud-inline'),
    initialMode: 'minimap',
  };
  map.locations = [
    {
      id: 'start-location',
      room: roomReference('start'),
      regions: [
        {
          points: [
            { x: 0.05, y: 0.1 },
            { x: 0.2, y: 0.1 },
            { x: 0.2, y: 0.3 },
          ],
        },
      ],
      label: null,
      icon: null,
      style: null,
      labelAnchor: { x: 0.12, y: 0.2 },
      connectionAnchor: { x: 0.2, y: 0.2 },
      visibility: { kind: 'always' },
      pickOrder: 0,
      logicalOrder: 0,
    },
    {
      id: 'hall-location',
      room: roomReference('hall'),
      regions: [
        {
          points: [
            { x: 0.35, y: 0.1 },
            { x: 0.55, y: 0.1 },
            { x: 0.55, y: 0.3 },
          ],
        },
      ],
      label: { markup: 'plain', source: { kind: 'inline', text: 'Hall' } },
      icon: null,
      style: 'main-hall',
      labelAnchor: { x: 0.45, y: 0.2 },
      connectionAnchor: { x: 0.55, y: 0.2 },
      visibility: { kind: 'always' },
      pickOrder: 1,
      logicalOrder: 1,
    },
    {
      id: 'tower-location',
      room: roomReference('tower'),
      regions: [
        {
          points: [
            { x: 0.7, y: 0.1 },
            { x: 0.9, y: 0.1 },
            { x: 0.9, y: 0.35 },
            { x: 0.7, y: 0.35 },
          ],
        },
      ],
      label: { markup: 'plain', source: { kind: 'localized', key: 'room.tower' } },
      icon: null,
      style: null,
      labelAnchor: null,
      connectionAnchor: null,
      visibility: { kind: 'always' },
      pickOrder: 2,
      logicalOrder: 2,
    },
  ];
  map.connections = [
    {
      id: 'start-hall',
      exits: [{ room: 'start', exit: 'north-exit' }],
      label: null,
      icon: null,
      style: null,
      visibility: { kind: 'always' },
      logicalOrder: 0,
      path: [
        { x: 0.2, y: 0.2 },
        { x: 0.35, y: 0.2 },
      ],
      hitRegions: [],
    },
    {
      id: 'hall-tower',
      exits: [{ room: 'hall', exit: 'east-exit' }],
      label: null,
      icon: null,
      style: null,
      visibility: { kind: 'always' },
      logicalOrder: 1,
      path: [
        { x: 0.55, y: 0.2 },
        { x: 0.7, y: 0.2 },
      ],
      hitRegions: [],
    },
  ];
  project.maps.house = { id: 'house', label: 'House', data: map };

  project.typography = {
    defaultFontFamily: 'font-main',
    fontFamilies: { 'font-main': { regular: projectAssetRef('font-main'), syntheticStyles: true } },
    fallbackFontStack: [],
    styles: {},
  };
  project.settings.titleScreen.titleImage = projectAssetRef('image-main');
  project.settings.ui.systemLayouts.title = layoutRecordRef('hud-assets');
  project.settings.ui.systemLayouts['game-hud'] = layoutRecordRef('hud-inline');
  if (project.settings.app) {
    project.settings.app.icon = projectAssetRef('image-main');
    project.settings.app.launchImage = projectAssetRef('image-main');
  }

  project.localization.defaultLocale = 'en';
  project.localization.locales.es = { supported: true, parentLocale: null, fontStack: null };
  project.localization.messages = {
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f101': {
      kind: 'named',
      key: 'dialogue.intro',
      source: 'Welcome.',
    },
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f102': {
      kind: 'named',
      key: 'map.title',
      source: 'House Map',
    },
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f103': {
      kind: 'named',
      key: 'room.start',
      source: 'The starting room.',
    },
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f104': {
      kind: 'named',
      key: 'room.tower',
      source: 'Tower',
    },
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f105': {
      kind: 'named',
      key: 'scene.choice',
      source: 'Choose a path.',
    },
  };
  project.localization.translations.es = {
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f101': testTranslation('Bienvenido.'),
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f102': testTranslation('Mapa de la casa'),
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f103': testTranslation('La sala inicial.'),
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f104': testTranslation('Torre'),
    '018f4f8c-9b5d-7ae2-9b36-4c8af613f105': testTranslation('Elige un camino.'),
  };
  project.scripts.bootstrap!.data = {
    kind: 'script-module',
    source: {
      kind: 'inline-lua',
      source:
        "return { before_enter_start = function(...) local ok, err = Game.set_prop('flag', true); assert(ok, err); if type(before_enter_start) == 'function' then before_enter_start(...) end end, after_enter_start = function(...) if type(after_enter_start) == 'function' then after_enter_start(...) end end, before_leave_start = function(...) if type(before_leave_start) == 'function' then before_leave_start(...) end end, after_leave_start = function(...) local ok, err = Game.set_prop('count', 3); assert(ok, err); if type(after_leave_start) == 'function' then after_leave_start(...) end end }\n",
    },
  };
  project.entrypoint = { kind: 'room', id: 'start' };
  return project;
}

export function resourceGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-resources', 'Golden Resources');
  project.scenes = {};
  project.dialogues = {};
  project.verbs = {};
  project.interactions = {};
  return project;
}

export function traitPropertiesLocalizationGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(
    project,
    'golden-trait-properties-localization',
    'Golden Trait Properties Localization',
  );
  project.rooms.hall!.localProperties = [
    { id: 'visit-count', label: 'Visit Count', type: 'integer', nullable: false, value: 7 },
  ];
  project.rooms.tower!.traits = ['tense-room'];
  project.rooms.tower!.localProperties = [
    {
      id: 'mood',
      label: 'Mood',
      type: 'enum',
      nullable: false,
      enumValues: ['calm', 'tense'],
      value: 'calm',
    },
    { id: 'visit-count', label: 'Visit Count', type: 'integer', nullable: false, value: 3 },
  ];
  return project;
}

export function sceneProgramGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-scene-program', 'Golden Scene Program');
  addAsset(project, 'image-arrival-dialogue', 'image', 'assets/images/arrival-dialogue.png');

  const postprocessMaterial = defaultMaterialData('Scene Postprocess Material', 'postprocess-tint');
  project.materials['scene-postprocess-material'] = {
    id: 'scene-postprocess-material',
    label: 'Scene Postprocess Material',
    data: postprocessMaterial,
  };

  const opening = defaultSceneData('Opening');
  opening.stage = {
    kind: 'blank',
    background: {
      asset: null,
      materialApplication: null,
      color: '#112233',
      fit: 'stretch',
    },
    layout: sceneLayoutRef('hud-inline'),
  };
  opening.events = [
    {
      ...defaultSceneStep('set-background'),
      id: 'background',
      asset: sceneAssetRef('image-main'),
      materialApplication: emptyMaterialApplication('sprite-material'),
      color: '#223344',
      fit: 'center',
      transition: 'cut',
      condition: { kind: 'always' },
    },
    {
      ...defaultSceneStep('actor-cue'),
      id: 'actor',
      slotId: 'hero-slot',
      character: sceneCharacterRef('hero'),
      action: 'expression',
      poseId: 'default',
      expressionId: 'neutral',
      position: 'custom',
      offset: { x: 0.25, y: -0.1 },
      scale: 1.25,
      transition: 'none',
      durationMs: 0,
      waitForCompletion: false,
      condition: { kind: 'lua-predicate', source: 'show_hero()' },
    },
    {
      ...defaultSceneStep('call-dialogue'),
      id: 'dialogue',
      dialogue: sceneDialogueRef('intro'),
      startBlockId: 'start',
      autosaveSafePoint: true,
    },
    {
      ...defaultSceneStep('show-text'),
      id: 'inline-text',
      speaker: sceneCharacterRef('hero'),
      text: { markup: 'plain', source: { kind: 'inline', text: 'Inline text.' } },
      wait: 'immediate',
    },
    {
      ...defaultSceneStep('show-text'),
      id: 'localized-text',
      text: { markup: 'active-text', source: { kind: 'localized', key: 'dialogue.intro' } },
      wait: 'input',
    },
    {
      ...defaultSceneStep('show-text'),
      id: 'lua-text',
      text: {
        markup: 'plain',
        source: { kind: 'lua-expression', source: 'return dynamic_line()' },
      },
      wait: 'input',
    },
    {
      ...defaultSceneStep('audio-cue'),
      id: 'audio',
      asset: sceneAssetRef('audio-voice'),
      purpose: 'voice',
      action: 'fade-in',
      lifetime: 'one-shot',
      pausePolicy: 'gameplay',
      gain: 0.8,
      pan: 0,
      panSource: null,
      fadeMs: 250,
      waitForCompletion: true,
      causality: 'causal',
      synchronized: false,
      skipBehavior: 'stop',
      instanceId: null,
      replacementGroup: null,
    },
    {
      ...defaultSceneStep('set-variable'),
      id: 'set-flag',
      variable: sceneVariableRef('flag'),
      value: true,
    },
    {
      ...defaultSceneStep('run-lua'),
      id: 'lua',
      source: 'run_scene_effect()',
      mayYield: true,
      autosaveSafePoint: true,
    },
    {
      ...defaultSceneStep('wait'),
      id: 'duration-wait',
      waitKind: 'duration',
      durationMs: 1500,
      skippable: true,
    },
    {
      id: 'input-wait',
      label: 'Input Wait',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'input',
      skippable: false,
    },
    {
      ...defaultSceneStep('conditional-branch'),
      id: 'branch',
      branches: [
        {
          id: 'count-branch',
          condition: {
            kind: 'variable-comparison',
            variable: sceneVariableRef('count'),
            operator: 'greater-equal',
            value: 2,
          },
          targetStepId: 'choice',
        },
        {
          id: 'lua-branch',
          condition: { kind: 'lua-predicate', source: 'take_layout_branch()' },
          targetStepId: 'layout',
        },
      ],
      fallbackStepId: 'transition',
    },
    {
      ...defaultSceneStep('choice'),
      id: 'choice',
      prompt: { markup: 'active-text', source: { kind: 'localized', key: 'scene.choice' } },
      options: [
        {
          id: 'layout-option',
          label: { markup: 'plain', source: { kind: 'inline', text: 'Show layout' } },
          condition: {
            kind: 'variable-comparison',
            variable: sceneVariableRef('flag'),
            operator: 'truthy',
          },
          effects: [
            {
              id: 'set-ratio',
              kind: 'set-global-property',
              variable: sceneVariableRef('ratio'),
              value: 0.75,
            },
          ],
          targetStepId: 'layout',
        },
        {
          id: 'transition-option',
          label: {
            markup: 'plain',
            source: { kind: 'lua-expression', source: 'return transition_label()' },
          },
          condition: { kind: 'lua-predicate', source: 'can_transition()' },
          effects: [{ id: 'prepare-transition', kind: 'run-lua', source: 'prepare_transition()' }],
          targetStepId: 'transition',
        },
      ],
      autosaveSafePoint: true,
    },
    {
      ...defaultSceneStep('set-layout'),
      id: 'layout',
      layout: sceneLayoutRef('hud-assets'),
      action: 'swap',
      scaleOverrides: { ui: 'inherit', text: 'ignore' },
      slot: 'custom',
      transition: 'none',
      durationMs: 0,
    },
    {
      ...defaultSceneStep('postprocess-effect'),
      id: 'postprocess-add',
      action: 'upsert',
      instanceId: 'scene-grade',
      materialApplication: {
        ...emptyMaterialApplication('scene-postprocess-material'),
        parameters: {
          u_tint: {
            type: 'color',
            source: { kind: 'literal', value: { r: 0.4, g: 0.4, b: 0.4, a: 1 } },
          },
        },
      },
      scope: 'world',
      order: 2,
      clock: 'unscaled-presentation',
    },
    {
      ...defaultSceneStep('set-background'),
      id: 'background-material',
      materialApplication: emptyMaterialApplication('sprite-material'),
    },
    {
      ...defaultSceneStep('material-parameter'),
      id: 'postprocess-material',
      target: { kind: 'postprocess', instanceId: 'scene-grade' },
      material: sceneMaterialRef('scene-postprocess-material'),
      parameter: 'u_tint',
      value: { r: 0.75, g: 0.75, b: 0.75, a: 1 },
      transition: 'tween',
      durationMs: 350,
      easing: 'ease-in-out',
      clock: 'unscaled-presentation',
      waitForCompletion: true,
      skippable: true,
    },
    {
      ...defaultSceneStep('postprocess-effect'),
      id: 'postprocess-remove',
      action: 'remove',
      instanceId: 'scene-grade',
      materialApplication: null,
      scope: 'world',
      order: 0,
      clock: 'gameplay',
    },
    {
      ...defaultSceneStep('transition-group'),
      id: 'transition',
      transitionKind: 'dissolve',
      durationMs: 500,
      color: null,
      waitForCompletion: true,
    },
    { ...defaultSceneStep('comment'), id: 'editor-note', text: 'Must not compile.' },
  ];
  opening.terminal = { kind: 'continue-scene', scene: sceneSceneRef('closing'), inputs: [] };
  project.scenes.opening = {
    id: 'opening',
    label: 'Opening',
    data: opening,
  };

  const closing = defaultSceneData('Closing');
  if (closing.stage.kind !== 'blank') throw new Error('Expected Closing Scene to use blank Stage.');
  closing.stage.background.asset = sceneAssetRef('image-main');
  closing.events = [
    {
      ...defaultSceneStep('show-text'),
      id: 'closing-text',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Closing.' } },
    },
  ];
  closing.terminal = { kind: 'continue-dialogue', dialogue: sceneDialogueRef('intro') };
  project.scenes.closing = { id: 'closing', label: 'Closing', data: closing };

  const arrivalDialogue = defaultDialogueData('Arrival');
  arrivalDialogue.mediaSlots = [
    {
      id: 'arrival-image',
      label: 'Arrival Image',
      initial: { kind: 'image', asset: assetReference('image-arrival-dialogue') },
      visible: true,
    },
  ];
  project.dialogues.arrival = {
    id: 'arrival',
    label: 'Arrival',
    data: arrivalDialogue,
  };
  project.rooms.hall!.data.lifecycle.afterEnter = [
    {
      id: 'current-state-arrival-branch',
      kind: 'if',
      condition: {
        kind: 'variable-comparison',
        variable: variableReference('player-name'),
        operator: 'equal',
        value: 'Ada',
      },
      // oxlint-disable-next-line unicorn/no-thenable -- Authoring wire field.
      then: [
        {
          id: 'current-state-arrival-scene',
          kind: 'call-scene',
          scene: sceneReference('closing'),
        },
      ],
      else: [
        {
          id: 'current-state-arrival-fallback',
          kind: 'call-dialogue',
          dialogue: dialogueReference('arrival'),
        },
      ],
    },
  ];
  project.rooms.hall!.data.lifecycle.beforeLeave = [
    {
      id: 'prepare-arrival-mood',
      kind: 'set-global-property',
      variable: variableReference('mood-variable'),
      value: 'tense',
    },
  ];
  project.rooms.tower!.data.lifecycle.beforeEnter = [
    {
      id: 'prepare-arrival-flag',
      kind: 'set-global-property',
      variable: variableReference('flag'),
      value: true,
    },
  ];
  project.rooms.hall!.data.lifecycle.afterLeave = [
    {
      id: 'prepare-arrival-count',
      kind: 'set-global-property',
      variable: variableReference('count'),
      value: 3,
    },
  ];
  project.rooms.tower!.data.lifecycle.afterEnter = [
    {
      id: 'canonical-arrival-branch',
      kind: 'if',
      condition: {
        kind: 'all',
        conditions: [
          {
            kind: 'variable-comparison',
            variable: variableReference('mood-variable'),
            operator: 'equal',
            value: 'tense',
          },
          {
            kind: 'variable-comparison',
            variable: variableReference('flag'),
            operator: 'truthy',
          },
          {
            kind: 'variable-comparison',
            variable: variableReference('count'),
            operator: 'equal',
            value: 3,
          },
        ],
      },
      // oxlint-disable-next-line unicorn/no-thenable -- canonical authored Gameplay Command field.
      then: [
        { id: 'canonical-arrival-scene', kind: 'call-scene', scene: sceneReference('closing') },
      ],
      else: [
        {
          id: 'canonical-arrival-fallback',
          kind: 'call-dialogue',
          dialogue: dialogueReference('arrival'),
        },
      ],
    },
    { id: 'direct-arrival-scene', kind: 'call-scene', scene: sceneReference('closing') },
    {
      id: 'arrival-flag',
      kind: 'set-global-property',
      variable: variableReference('flag'),
      value: true,
    },
    {
      id: 'known-arrival-branch',
      kind: 'if',
      condition: {
        kind: 'variable-comparison',
        variable: variableReference('flag'),
        operator: 'truthy',
      },
      // oxlint-disable-next-line unicorn/no-thenable -- canonical authored Gameplay Command field.
      then: [{ id: 'arrival-scene', kind: 'call-scene', scene: sceneReference('closing') }],
      else: [
        {
          id: 'arrival-dialogue-fallback',
          kind: 'call-dialogue',
          dialogue: dialogueReference('arrival'),
        },
      ],
    },
    {
      id: 'opaque-arrival-branch',
      kind: 'if',
      condition: { kind: 'lua-predicate', source: 'choose_arrival_followup()' },
      // oxlint-disable-next-line unicorn/no-thenable -- canonical authored Gameplay Command field.
      then: [
        {
          id: 'possible-dialogue',
          kind: 'call-dialogue',
          dialogue: dialogueReference('arrival'),
        },
      ],
      else: [{ id: 'possible-scene', kind: 'call-scene', scene: sceneReference('closing') }],
    },
  ];
  project.rooms.tower!.data.lifecycle.onEnterRejected = [
    {
      id: 'rejected-dialogue',
      kind: 'call-dialogue',
      dialogue: dialogueReference('arrival'),
    },
  ];
  project.entrypoint = { kind: 'scene', id: 'opening' };
  return project;
}

export function dialogueProgramGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-dialogue-program', 'Golden Dialogue Program');

  const intro = defaultDialogueData('Intro');
  intro.defaultSpeaker = characterReference('hero');
  intro.settings = { showDisabledChoices: false, logMode: 'only-lines' };
  intro.entryBlockId = 'start';
  intro.blocks = [
    {
      ...defaultDialogueBlock('sequence', 'start', 'Start'),
      defaultSpeaker: characterReference('hero'),
      segments: [
        {
          ...defaultDialogueSegment('line', 'inline-line'),
          speaker: characterReference('hero'),
          text: { markup: 'plain', source: { kind: 'inline', text: 'Inline dialogue.' } },
          condition: { kind: 'always' },
          effects: [
            {
              id: 'inline-line-effect',
              kind: 'set-global-property',
              variable: variableReference('flag'),
              value: true,
            },
          ],
          showOnce: true,
          logged: true,
          autosaveSafePoint: true,
        },
        {
          ...defaultDialogueSegment('line', 'localized-line'),
          text: { markup: 'active-text', source: { kind: 'localized', key: 'dialogue.intro' } },
          condition: {
            kind: 'variable-comparison',
            variable: variableReference('count'),
            operator: 'less',
            value: 10,
          },
          effects: [
            { id: 'localized-line-effect', kind: 'run-lua', source: 'after_localized_line()' },
          ],
          logged: false,
        },
        {
          ...defaultDialogueSegment('line', 'lua-line'),
          text: {
            markup: 'plain',
            source: { kind: 'lua-expression', source: 'return dialogue_line()' },
          },
          condition: { kind: 'lua-predicate', source: 'show_lua_line()' },
        },
        {
          ...defaultDialogueSegment('run-lua', 'dialogue-lua'),
          source: 'yielding_dialogue_effect()',
          mayYield: true,
          condition: { kind: 'always' },
        },
        { ...defaultDialogueSegment('comment', 'segment-note'), text: 'Must not compile.' },
      ],
    },
    defaultDialogueBlock('choice', 'choice', 'Choice'),
    { ...defaultDialogueBlock('redirect', 'redirect', 'Redirect'), targetBlockId: 'final' },
    {
      ...defaultDialogueBlock('sequence', 'final', 'Final'),
      segments: [
        {
          ...defaultDialogueSegment('line', 'final-line'),
          text: { markup: 'plain', source: { kind: 'inline', text: 'Final line.' } },
        },
      ],
    },
    { ...defaultDialogueBlock('comment', 'block-note', 'Note'), text: 'Must not compile.' },
  ];
  intro.edges = [
    { id: 'start-choice', kind: 'next', fromBlockId: 'start', toBlockId: 'choice' },
    {
      id: 'choice-redirect',
      kind: 'choice',
      fromBlockId: 'choice',
      toBlockId: 'redirect',
      label: { markup: 'plain', source: { kind: 'localized', key: 'scene.choice' } },
      condition: {
        kind: 'variable-comparison',
        variable: variableReference('flag'),
        operator: 'truthy',
      },
      effects: [
        {
          id: 'choice-again-effect',
          kind: 'set-global-property',
          variable: variableReference('count'),
          value: 4,
        },
      ],
      logged: true,
      autosaveSafePoint: true,
    },
    {
      id: 'choice-final',
      kind: 'choice',
      fromBlockId: 'choice',
      toBlockId: 'final',
      label: {
        markup: 'plain',
        source: { kind: 'lua-expression', source: 'return final_choice_label()' },
      },
      condition: { kind: 'lua-predicate', source: 'can_finish_dialogue()' },
      effects: [{ id: 'choice-final-effect', kind: 'run-lua', source: 'finish_dialogue()' }],
      logged: false,
      autosaveSafePoint: false,
    },
  ];
  intro.completion = { kind: 'dialogue', id: 'epilogue' };
  project.dialogues.intro = {
    id: 'intro',
    label: 'Intro',
    data: intro,
  };

  const epilogue = defaultDialogueData('Epilogue');
  epilogue.blocks[0] = {
    ...epilogue.blocks[0]!,
    type: 'sequence',
    defaultSpeaker: null,
    segments: [
      {
        ...defaultDialogueSegment('line', 'epilogue-line'),
        text: { markup: 'plain', source: { kind: 'inline', text: 'Epilogue.' } },
      },
    ],
  };
  epilogue.completion = { kind: 'room', id: 'start' };
  project.dialogues.epilogue = { id: 'epilogue', label: 'Epilogue', data: epilogue };
  project.entrypoint = { kind: 'dialogue', id: 'intro' };
  return project;
}

export function interactionProgramGoldenProject(): AuthoringProject {
  const project = comprehensiveGoldenProject();
  renameProject(project, 'golden-interaction-program', 'Golden Interaction Program');

  const hotspotMaterial = defaultMaterialData('Hotspot Overlay', 'hotspot-overlay-custom');
  project.materials['hotspot-overlay'] = {
    id: 'hotspot-overlay',
    label: 'Hotspot Overlay',
    data: hotspotMaterial,
  };

  const inspect = defaultVerbData('Inspect');
  const targetText = {
    source: { kind: 'inline' as const, text: 'target' },
    markup: 'plain' as const,
  };
  inspect.slots = [
    {
      id: 'target',
      label: targetText,
      prompt: targetText,
      selectors: [{ kind: 'any-subject' }],
    },
  ];
  inspect.bindingOrder = ['target'];
  inspect.offers = [
    {
      id: 'feature-offer',
      slotId: 'target',
      selectors: [{ kind: 'family', family: 'feature' }],
      rank: 10,
      primary: false,
    },
  ];
  project.verbs.inspect = { id: 'inspect', label: 'Inspect', data: inspect };

  const use = defaultVerbData('Use');
  use.slots = [
    {
      id: 'target',
      label: targetText,
      prompt: targetText,
      selectors: [{ kind: 'any-subject' }],
    },
  ];
  use.bindingOrder = ['target'];
  use.offers = [
    {
      id: 'interactable-offer',
      slotId: 'target',
      selectors: [{ kind: 'family', family: 'interactable' }],
      rank: 20,
      primary: false,
    },
  ];
  use.availability = {
    kind: 'variable-comparison',
    variable: variableReference('flag'),
    operator: 'truthy',
  };
  use.defaultProgram = {
    instructions: [],
    completion: { kind: 'return' },
    outcome: 'unhandled',
  };
  project.verbs.use = { id: 'use', label: 'Use', data: use };

  const start = project.rooms.start!.data;
  start.features = [
    {
      id: 'door',
      label: 'Door',
      traits: ['feature-enabled'],
      localProperties: [{ id: 'enabled', type: 'boolean', nullable: false, value: true }],
      defaultProperties: [],
      inventories: [{ id: 'mail-slot', label: 'Mail Slot' }],
    },
  ];
  const startMount = start.stages?.[0];
  if (!startMount || !('inline' in startMount)) throw new Error('Expected starting Inline Stage.');
  const background = startMount.inline.nodes.find((node) => node.id === 'background');
  const inputRegions = [
    {
      id: 'inspect-door',
      inputOrder: 10,
      highlight: { kind: 'default' as const },
      shape: 'rect' as const,
      rect: { x: 1344, y: 108, width: 384, height: 540 },
    },
    {
      id: 'north-door',
      inputOrder: 20,
      highlight: { kind: 'none' as const },
      shape: 'rect' as const,
      rect: { x: 1382.4, y: 129.6, width: 307.2, height: 496.8 },
    },
  ];
  if (background) background.inputRegions = inputRegions;
  else
    startMount.inline.nodes.push({
      id: 'background',
      visual: { kind: 'image', image: roomAssetRef('image-main') },
      bounds: { x: 0, y: 0, width: 1920, height: 1080 },
      plane: 'world-background',
      sourceUv: { x: 0, y: 0, width: 1, height: 1 },
      materialApplication: emptyMaterialApplication('sprite-material'),
      inputRegions,
    });
  start.regionBindings = [
    {
      slotId: startMount.inline.id,
      node: { compositionInstances: [], terminal: ['background'] },
      regionId: 'inspect-door',
      target: { kind: 'owner-feature', featureId: 'door' },
    },
    {
      slotId: startMount.inline.id,
      node: { compositionInstances: [], terminal: ['background'] },
      regionId: 'north-door',
      target: { kind: 'exit', exitId: 'north-exit' },
    },
  ];

  const key = project.interactables.key!.data;
  key.features = [
    {
      id: 'surface',
      label: 'Key Surface',
      traits: ['feature-enabled'],
      localProperties: [],
      defaultProperties: [{ id: 'enabled', type: 'boolean', nullable: false, defaultValue: true }],
      inventories: [{ id: 'groove', label: 'Key Groove' }],
    },
  ];
  key.presentation.inputRegions = [
    {
      id: 'key-alpha',
      label: 'Key',
      condition: { kind: 'always' },
      inputOrder: 0,
      highlight: { kind: 'default' },
      target: { kind: 'owner-feature', featureId: 'surface' },
      shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
      sampleVisualAlpha: true,
    },
  ];
  const coin = project.interactables.coin!.data;
  coin.features = [
    {
      id: 'face',
      label: 'Coin Face',
      traits: ['feature-enabled'],
      localProperties: [],
      defaultProperties: [{ id: 'enabled', type: 'boolean', nullable: false, defaultValue: true }],
      inventories: [],
    },
  ];
  coin.presentation.inputRegions = [
    {
      id: 'coin-front',
      label: 'Coin Front',
      condition: { kind: 'always' },
      inputOrder: 1,
      highlight: {
        kind: 'material',
        materialApplication: emptyMaterialApplication('hotspot-overlay'),
      },
      target: { kind: 'owner-feature', featureId: 'face' },
      shape: { kind: 'rect', bounds: { x: 0.1, y: 0.1, width: 0.7, height: 0.7 } },
    },
    {
      id: 'coin-center',
      label: 'Coin Center',
      condition: { kind: 'always' },
      inputOrder: 2,
      highlight: { kind: 'none' },
      target: { kind: 'owner-feature', featureId: 'face' },
      shape: { kind: 'rect', bounds: { x: 0.3, y: 0.3, width: 0.4, height: 0.4 } },
    },
  ];

  const unlock = defaultVerbData('Unlock');
  unlock.slots = [
    {
      id: 'target',
      label: targetText,
      prompt: targetText,
      selectors: [{ kind: 'any-subject' }],
    },
  ];
  unlock.bindingOrder = ['target'];
  unlock.availability = { kind: 'lua-predicate', source: 'can_unlock()' };
  unlock.defaultProgram = {
    instructions: [
      { id: 'unlock-dialogue', kind: 'call-dialogue', dialogue: dialogueReference('intro') },
    ],
    completion: { kind: 'return' },
    outcome: 'handled',
  };
  project.verbs.unlock = { id: 'unlock', label: 'Unlock', data: unlock };

  const combine = defaultVerbData('Combine');
  const firstText = {
    source: { kind: 'inline' as const, text: 'first' },
    markup: 'plain' as const,
  };
  const secondText = {
    source: { kind: 'inline' as const, text: 'second' },
    markup: 'plain' as const,
  };
  combine.slots = [
    {
      id: 'first',
      label: firstText,
      prompt: firstText,
      selectors: [{ kind: 'any-subject' }],
    },
    {
      id: 'second',
      label: secondText,
      prompt: secondText,
      selectors: [{ kind: 'any-subject' }],
    },
  ];
  combine.bindingOrder = ['first', 'second'];
  combine.defaultProgram = {
    instructions: [],
    completion: { kind: 'return' },
    outcome: 'unhandled',
  };
  project.verbs.combine = { id: 'combine', label: 'Combine', data: combine };

  const interaction = defaultInteractionData();
  interaction.rules = [
    {
      id: 'room-feature',
      verb: verbReference('inspect'),
      slots: [
        {
          slotId: 'target',
          selectors: [
            {
              kind: 'exact',
              subject: {
                kind: 'feature',
                feature: { ownerKind: 'room', room: roomReference('start'), featureId: 'door' },
              },
            },
          ],
        },
      ],
      offer: { slotId: 'target', condition: { kind: 'always' }, rank: 0, primary: true },
      guard: { kind: 'always' },
      priority: 10,
      program: { instructions: [], completion: { kind: 'return' }, outcome: 'handled' },
    },
    {
      id: 'interactable-feature',
      verb: verbReference('use'),
      slots: [
        {
          slotId: 'target',
          selectors: [
            {
              kind: 'exact',
              subject: {
                kind: 'feature',
                feature: {
                  ownerKind: 'interactable',
                  interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
                  featureId: 'surface',
                },
              },
            },
          ],
        },
      ],
      offer: null,
      guard: { kind: 'always' },
      priority: 10,
      program: { instructions: [], completion: { kind: 'return' }, outcome: 'handled' },
    },
    {
      id: 'any-context',
      verb: verbReference('use'),
      slots: [
        {
          slotId: 'target',
          selectors: [
            {
              kind: 'exact',
              subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
            },
          ],
        },
      ],
      offer: { slotId: 'target', condition: { kind: 'always' }, rank: 5, primary: true },
      guard: { kind: 'always' },
      priority: 20,
      program: {
        instructions: [
          {
            id: 'effect',
            kind: 'set-global-property',
            variable: variableReference('flag'),
            value: true,
          },
          {
            id: 'inventory',
            kind: 'move-instance',
            subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
            location: {
              kind: 'inventory',
              inventory: {
                kind: 'inventory',
                inventory: { owner: { kind: 'project' }, inventoryId: 'inventory' },
              },
            },
          },
          {
            id: 'state',
            kind: 'set-visible',
            subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
            visible: false,
          },
          {
            id: 'notify',
            kind: 'notify',
            message: { markup: 'plain', source: { kind: 'localized', key: 'dialogue.intro' } },
          },
        ],
        completion: { kind: 'return' },
        outcome: 'handled',
      },
    },
    {
      id: 'active-room-context',
      verb: verbReference('use'),
      slots: [
        {
          slotId: 'target',
          selectors: [{ kind: 'family', family: 'interactable' }],
        },
      ],
      offer: null,
      guard: { kind: 'lua-predicate', source: 'offer_false()' },
      priority: 0,
      program: {
        instructions: [],
        completion: { kind: 'return' },
        outcome: 'unhandled',
      },
    },
    {
      id: 'placement-context',
      verb: verbReference('unlock'),
      slots: [
        {
          slotId: 'target',
          selectors: [
            {
              kind: 'exact',
              subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
            },
          ],
        },
      ],
      offer: null,
      guard: { kind: 'always' },
      priority: 5,
      program: {
        instructions: [
          {
            id: 'room',
            kind: 'move-instance',
            subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
            location: { kind: 'room', room: { kind: 'room', room: roomReference('start') } },
          },
          {
            id: 'unlock-rule-dialogue',
            kind: 'call-dialogue',
            dialogue: dialogueReference('intro'),
          },
        ],
        completion: { kind: 'return' },
        outcome: 'handled',
      },
    },
    {
      id: 'predicate-context',
      verb: verbReference('combine'),
      slots: [
        {
          slotId: 'first',
          selectors: [
            {
              kind: 'exact',
              subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
            },
          ],
        },
        {
          slotId: 'second',
          selectors: [
            {
              kind: 'exact',
              subject: {
                kind: 'interactable',
                interactable: interactableInstanceReference('coin'),
              },
            },
          ],
        },
      ],
      offer: null,
      guard: {
        kind: 'variable-comparison',
        variable: variableReference('count'),
        operator: 'greater',
        value: 0,
      },
      priority: 0,
      program: {
        instructions: [
          {
            id: 'lua-effect',
            kind: 'run-lua',
            source: 'combine_items()',
          },
        ],
        completion: { kind: 'return' },
        outcome: 'handled',
      },
    },
  ];
  project.interactions.actions = {
    id: 'actions',
    label: 'Actions',
    data: interaction,
  };
  return project;
}

export function canonicalVocabularyGoldenProject(): AuthoringProject {
  const project = interactionProgramGoldenProject();
  renameProject(project, 'golden-canonical-vocabulary', 'Golden Canonical Vocabulary');

  const hero = project.characters.hero!.data;
  const profile = hero.profiles[0]!;
  if (profile.kind === 'model-3d') throw new Error('Expected layered golden profile.');
  profile.animationClips.push({
    id: 'nod-clip',
    label: 'Nod',
    clock: 'gameplay',
    frames: [{ durationMs: 100, layers: [] }],
  });
  hero.gestures.push({
    id: 'nod',
    label: 'Nod',
    profiles: [
      {
        profileId: 'stage',
        clipId: 'nod-clip',
        cues: [
          {
            kind: 'presentation',
            id: 'nod-presentation',
            atMs: 25,
            event: 'impact',
          },
          {
            kind: 'audio',
            id: 'nod-audio',
            atMs: 50,
            asset: characterAssetRef('audio-voice'),
            gain: 0.5,
            pan: 0,
          },
        ],
      },
    ],
  });

  project.archetypes['room-template'] = {
    id: 'room-template',
    label: 'Room Template',
    data: defaultArchetypeData('room'),
  };
  project.archetypes['character-template'] = {
    id: 'character-template',
    label: 'Character Template',
    data: defaultArchetypeData('character'),
  };
  project.archetypes['interactable-template'] = {
    id: 'interactable-template',
    label: 'Interactable Template',
    data: defaultArchetypeData('interactable'),
  };

  project.interactableInstances['wallet-spare'] = defaultInteractableInstanceData(
    'wallet-spare',
    'credits',
    {
      kind: 'inventory',
      inventory: { owner: { kind: 'project' }, inventoryId: 'inventory' },
    },
  );
  project.interactableInstances['wallet-spare'].editorLabel = 'Spare credits';

  const selectorVerb = defaultVerbData('Selector Vocabulary');
  const selectorText = {
    source: { kind: 'inline' as const, text: 'subject' },
    markup: 'plain' as const,
  };
  selectorVerb.slots = [
    {
      id: 'subject',
      label: selectorText,
      prompt: selectorText,
      selectors: [
        { kind: 'any-subject' },
        { kind: 'family', family: 'feature' },
        { kind: 'trait', trait: { $ref: { collection: 'traits', id: 'feature-enabled' } } },
        { kind: 'qualified-pattern', family: 'interactable', pattern: 'key*' },
        {
          kind: 'exact',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
        },
      ],
    },
  ];
  selectorVerb.bindingOrder = ['subject'];
  project.verbs['selector-vocabulary'] = {
    id: 'selector-vocabulary',
    label: 'Selector Vocabulary',
    data: selectorVerb,
  };

  const statefulLayout = goldenDocumentLayoutData('Stateful Overlay');
  statefulLayout.target = 'room-overlay';
  statefulLayout.contract = {
    inputs: {},
    signals: {
      confirm: {
        fields: { accepted: { type: 'boolean', nullable: false, required: true } },
      },
    },
    state: {
      type: 'object',
      nullable: false,
      fields: {
        page: {
          required: true,
          shape: { type: 'integer', nullable: false, defaultValue: 0 },
        },
      },
      defaultValue: { page: 0 },
    },
  };
  project.layouts['stateful-overlay'] = {
    id: 'stateful-overlay',
    label: 'Stateful Overlay',
    data: statefulLayout,
  };

  const decoratorMaterial = defaultMaterialData('Layout Decorator Material', 'rmlui-decorator');
  project.materials['layout-decorator-material'] = {
    id: 'layout-decorator-material',
    label: 'Layout Decorator Material',
    data: decoratorMaterial,
  };

  const backgroundSafe = defaultSceneData('Background Safe');
  backgroundSafe.stage = { kind: 'inherited' };
  backgroundSafe.events = [
    {
      ...defaultSceneStep('set-variable'),
      id: 'background-safe-effect',
      variable: sceneVariableRef('flag'),
      value: true,
    },
  ];
  backgroundSafe.terminal = { kind: 'return', outcome: null };
  project.scenes['background-safe'] = {
    id: 'background-safe',
    label: 'Background Safe',
    data: backgroundSafe,
  };

  const vocabulary = defaultSceneData('Canonical Vocabulary');
  vocabulary.stage = { kind: 'staged-room', room: sceneRoomRef('hall') };
  vocabulary.events = [
    {
      ...defaultSceneStep('call-scene'),
      id: 'call-scene',
      scene: sceneSceneRef('background-safe'),
      inputs: [],
    },
    {
      ...defaultSceneStep('start-detached-scene'),
      id: 'start-detached-scene',
      scene: sceneSceneRef('background-safe'),
      inputs: [],
      owner: 'runtime-session',
    },
    { ...defaultSceneStep('resume-dialogue'), id: 'resume-dialogue' },
    {
      ...defaultSceneStep('gameplay-effect-batch'),
      id: 'gameplay-effects',
      operations: [
        {
          id: 'set-flag',
          kind: 'set-global-property',
          variable: sceneVariableRef('flag'),
          value: true,
        },
        {
          id: 'set-room-mood',
          kind: 'set-property',
          owner: { kind: 'room', room: sceneRoomRef('start') },
          propertyId: 'mood',
          value: 'tense',
        },
        {
          id: 'unset-room-mood',
          kind: 'unset-property',
          owner: { kind: 'room', room: sceneRoomRef('start') },
          propertyId: 'mood',
        },
        {
          id: 'move-hero',
          kind: 'move-instance',
          subject: { kind: 'character', character: sceneCharacterRef('hero') },
          location: { kind: 'room', room: { kind: 'room', room: roomReference('hall') } },
        },
        {
          id: 'enable-hero',
          kind: 'set-enabled',
          subject: { kind: 'character', character: sceneCharacterRef('hero') },
          enabled: true,
        },
        {
          id: 'hide-hero',
          kind: 'set-visible',
          subject: { kind: 'character', character: sceneCharacterRef('hero') },
          visible: false,
        },
        {
          id: 'move-key',
          kind: 'move-instance',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
          location: { kind: 'room', room: { kind: 'room', room: roomReference('hall') } },
        },
        {
          id: 'enable-key',
          kind: 'set-enabled',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
          enabled: true,
        },
        {
          id: 'hide-key',
          kind: 'set-visible',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
          visible: false,
        },
      ],
    },
    {
      ...defaultSceneStep('runtime-world-transaction'),
      id: 'runtime-world',
      operations: [
        {
          kind: 'create-room',
          source: {
            kind: 'archetype',
            archetype: { $ref: { collection: 'archetypes', id: 'room-template' } },
          },
        },
        {
          kind: 'create-character',
          source: {
            kind: 'compiled-instance',
            instance: { kind: 'character', character: sceneCharacterRef('hero') },
          },
          location: { kind: 'room', room: roomReference('start') },
          enabled: true,
          visible: true,
        },
        {
          kind: 'create-interactable',
          definition: interactableReference('key'),
          quantity: 1,
          location: { kind: 'room', room: roomReference('start') },
          enabled: true,
          visible: true,
          roomPresentation: 'resolve',
        },
        {
          kind: 'replace-configuration',
          instance: { kind: 'room', room: sceneRoomRef('hall') },
          source: {
            kind: 'effective-instance',
            instance: { kind: 'room', room: sceneRoomRef('hall') },
          },
        },
        {
          kind: 'clear-configuration',
          instance: { kind: 'character', character: sceneCharacterRef('hero') },
        },
        {
          kind: 'retarget-room-exit',
          room: sceneRoomRef('hall'),
          exitId: 'east-exit',
          target: sceneRoomRef('start'),
        },
        {
          kind: 'destroy-instance',
          instance: { kind: 'interactable', interactable: interactableReference('dust') },
        },
      ],
    },
    {
      ...defaultSceneStep('directed-room-change'),
      id: 'directed-room-change',
      room: sceneRoomRef('hall'),
    },
    {
      ...defaultSceneStep('navigation-attempt'),
      id: 'navigation-attempt',
      room: sceneRoomRef('start'),
      exitId: 'north-exit',
    },
    {
      ...defaultSceneStep('call-interaction'),
      id: 'call-interaction',
      verb: verbReference('inspect'),
      bindings: [
        {
          slotId: 'target',
          subject: {
            kind: 'feature',
            feature: { ownerKind: 'room', room: roomReference('start'), featureId: 'door' },
          },
        },
      ],
    },
    {
      ...defaultSceneStep('set-background'),
      id: 'background',
      owner: 'runtime-session',
      asset: sceneAssetRef('image-main'),
      materialApplication: emptyMaterialApplication('sprite-material'),
      transition: 'fade',
      durationMs: 100,
      waitForCompletion: false,
    },
    {
      ...defaultSceneStep('audio-cue'),
      id: 'audio',
      owner: 'active-room',
      asset: sceneAssetRef('audio-voice'),
      waitForCompletion: false,
    },
    {
      ...defaultSceneStep('set-layout'),
      id: 'layout-signal-source',
      owner: 'invocation',
      layout: sceneLayoutRef('stateful-overlay'),
      slot: 'custom',
      action: 'show',
    },
    {
      ...defaultSceneStep('actor-cue'),
      id: 'actor-slot-source',
      slotId: 'hero-stage',
      character: sceneCharacterRef('hero'),
      action: 'show',
      profileId: 'stage',
      poseId: 'default',
      expressionId: 'neutral',
      position: 'center',
    },
    {
      ...defaultSceneStep('set-background'),
      id: 'actor-material',
      materialApplication: emptyMaterialApplication('sprite-material'),
    },
    {
      ...defaultSceneStep('set-background'),
      id: 'layout-material',
      materialApplication: emptyMaterialApplication('sprite-material'),
    },
    {
      ...defaultSceneStep('transition-group'),
      id: 'transition-children',
      transitionKind: 'cut',
      durationMs: 0,
      waitForCompletion: false,
      children: [
        {
          id: 'transition-background',
          type: 'set-background',
          asset: sceneAssetRef('image-main'),
          materialApplication: emptyMaterialApplication('sprite-material'),
          color: null,
          fit: 'cover',
        },
        { id: 'transition-clear-background', type: 'clear-background' },
        {
          id: 'transition-actor',
          type: 'actor-cue',
          slotId: 'hero-stage',
          character: sceneCharacterRef('hero'),
          action: 'show',
          profileId: 'stage',
          poseId: 'default',
          expressionId: 'neutral',
          appearanceId: null,
          position: 'center',
          offset: { x: 0, y: 0 },
          scale: 1,
        },
        {
          id: 'transition-layout',
          type: 'set-layout',
          layout: sceneLayoutRef('stateful-overlay'),
          action: 'show',
          slot: 'custom',
        },
      ],
    },
    {
      id: 'wait-condition',
      label: 'Wait Condition',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'condition',
      waitCondition: {
        kind: 'variable-comparison',
        variable: variableReference('flag'),
        operator: 'truthy',
      },
      skippable: true,
    },
    {
      id: 'wait-operation',
      label: 'Wait Operation',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'operation',
      eventId: 'background',
      skippable: true,
    },
    {
      id: 'wait-audio',
      label: 'Wait Audio',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'audio',
      eventId: 'audio',
      skippable: true,
    },
    {
      id: 'wait-layout-signal',
      label: 'Wait Layout Signal',
      enabled: true,
      type: 'wait',
      timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
      completionDependencies: [],
      waitKind: 'layout-signal',
      owner: 'invocation',
      slot: 'custom',
      signalId: 'confirm',
      skippable: false,
    },
  ];
  vocabulary.terminal = { kind: 'release-to-exploration' };
  project.scenes.vocabulary = { id: 'vocabulary', label: 'Canonical Vocabulary', data: vocabulary };

  const inherited = defaultSceneData('Inherited Stage');
  inherited.stage = { kind: 'inherited' };
  inherited.events = [
    {
      ...defaultSceneStep('show-text'),
      id: 'inherited-text',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Inherited.' } },
      wait: 'immediate',
    },
  ];
  inherited.outcomes = [{ id: 'done', label: 'Done' }];
  inherited.terminal = { kind: 'return', outcome: 'done' };
  project.scenes['inherited-return'] = {
    id: 'inherited-return',
    label: 'Inherited Stage',
    data: inherited,
  };

  const dialogue = defaultDialogueData('Cue Vocabulary');
  dialogue.defaultSpeaker = characterReference('hero');
  dialogue.stageSlots = [
    {
      id: 'hero-stage',
      label: 'Hero Stage',
      speakerSync: true,
      initial: {
        character: characterReference('hero'),
        profileId: 'stage',
        poseId: 'default',
        expressionId: 'neutral',
        appearanceId: null,
        position: 'left',
        offset: { x: 0, y: 0 },
        scale: 1,
        visible: true,
      },
    },
  ];
  dialogue.mediaSlots = [
    {
      id: 'portrait',
      label: 'Portrait',
      initial: { kind: 'image', asset: assetReference('image-main') },
      visible: true,
    },
    {
      id: 'character-media',
      label: 'Character Media',
      initial: {
        kind: 'character',
        character: characterReference('hero'),
        profileId: 'stage',
        poseId: 'default',
        expressionId: 'neutral',
        appearanceId: null,
      },
      visible: false,
    },
  ];
  dialogue.blocks[0] = {
    ...dialogue.blocks[0]!,
    type: 'sequence',
    defaultSpeaker: characterReference('hero'),
    segments: [
      {
        ...defaultDialogueSegment('line', 'cue-line'),
        speaker: characterReference('hero'),
        text: { markup: 'plain', source: { kind: 'inline', text: 'ABCDE' } },
        cues: [
          {
            id: 'expression',
            kind: 'speaker-expression',
            position: { offset: 0, order: 0 },
            expressionId: 'neutral',
          },
          {
            id: 'stage',
            kind: 'stage',
            position: { offset: 1, order: 0 },
            mutation: { slotId: 'hero-stage', action: 'hide' },
          },
          {
            id: 'media',
            kind: 'media',
            position: { offset: 2, order: 0 },
            mutation: { slotId: 'portrait', action: 'show' },
          },
          {
            id: 'voice',
            kind: 'voice',
            position: { offset: 3, order: 0 },
            asset: assetReference('audio-voice'),
            pausePolicy: 'gameplay',
            gain: 1,
            pan: 0,
            waitForCompletion: false,
            skipBehavior: 'stop',
          },
          {
            id: 'gesture',
            kind: 'gesture',
            position: { offset: 3, order: 1 },
            slotId: 'hero-stage',
            gestureId: 'nod',
            waitForCompletion: false,
            skippable: true,
          },
          {
            id: 'sound',
            kind: 'sound-effect',
            position: { offset: 4, order: 0 },
            asset: assetReference('audio-voice'),
            pausePolicy: 'owner',
            gain: 0.5,
            pan: 0.25,
            waitForCompletion: false,
            causality: 'disposable',
            synchronized: false,
            skipBehavior: 'suppress',
          },
          {
            id: 'camera-shake',
            kind: 'camera',
            position: { offset: 5, order: 0 },
            emphasis: {
              kind: 'shake',
              amplitude: { x: 2, y: 3 },
              frequencyHz: 12,
              durationMs: 100,
              skippable: true,
              waitForCompletion: false,
            },
          },
          {
            id: 'camera-punch',
            kind: 'camera',
            position: { offset: 5, order: 1 },
            emphasis: {
              kind: 'punch',
              translation: { x: 4, y: -2 },
              zoomDelta: 0.1,
              rotationDegrees: 2,
              durationMs: 80,
              skippable: true,
              waitForCompletion: false,
            },
          },
          {
            id: 'camera-flash',
            kind: 'camera',
            position: { offset: 5, order: 2 },
            emphasis: {
              kind: 'flash',
              color: '#ffffff',
              opacity: 0.75,
              durationMs: 60,
              skippable: true,
              waitForCompletion: false,
            },
          },
        ],
      },
      {
        ...defaultDialogueSegment('call-scene', 'call-flashback'),
        scene: sceneSceneRef('inherited-return'),
        uiPolicy: 'preserve',
      },
      { ...defaultDialogueSegment('handoff', 'handoff'), payload: 'resume-me' },
    ],
  };
  dialogue.completion = { kind: 'return' };
  project.dialogues['cue-vocabulary'] = {
    id: 'cue-vocabulary',
    label: 'Cue Vocabulary',
    data: dialogue,
  };

  const roomFeatureRule = project.interactions.actions!.data.rules.find(
    (rule) => rule.id === 'room-feature',
  );
  if (roomFeatureRule) {
    roomFeatureRule.program.instructions = [
      {
        id: 'call-scene',
        kind: 'call-scene',
        scene: sceneSceneRef('background-safe'),
      },
    ];
  }

  return project;
}

export function canonicalExplorationGoldenProject(): AuthoringProject {
  const project = canonicalVocabularyGoldenProject();
  renameProject(project, 'golden-canonical-exploration', 'Golden Canonical Exploration');

  const credits = project.interactables.credits?.data;
  if (credits) {
    credits.stackable = true;
    credits.stackLimit = 10;
  }
  if (project.interactableInstances.wallet) project.interactableInstances.wallet.quantity = 4;

  delete project.scenes.vocabulary;
  delete project.dialogues['cue-vocabulary'];
  delete project.materials['layout-decorator-material'];
  const coinPresentation = project.interactables.coin?.data.presentation;
  if (coinPresentation)
    coinPresentation.inputRegions = coinPresentation.inputRegions.map((hotspot) => ({
      ...hotspot,
      highlight: hotspot.highlight.kind === 'material' ? { kind: 'default' } : hotspot.highlight,
    }));
  delete project.materials['hotspot-overlay'];

  project.scripts.bootstrap!.data = {
    kind: 'script-module',
    source: {
      kind: 'inline-lua',
      source:
        "local ready = false\nreturn { on_ready = function() ready = true end, before_enter_start = function(...) local ok, err = Game.set_prop('flag', ready); assert(ok, err); if type(before_enter_start) == 'function' then before_enter_start(...) end end, after_enter_start = function(...) if type(after_enter_start) == 'function' then after_enter_start(...) end end, before_leave_start = function(...) if type(before_leave_start) == 'function' then before_leave_start(...) end end, after_leave_start = function(...) local ok, err = Game.set_prop('count', 3); assert(ok, err); if type(after_leave_start) == 'function' then after_leave_start(...) end end }\n",
    },
  };

  const start = project.rooms.start!.data;
  const mount = start.stages?.[0];
  if (!mount || !('inline' in mount)) throw new Error('Expected the inline starting Stage.');
  const keySlot = mount.inline.nodes.find((node) => node.id === 'key-placement');
  const dropSurface = {
    kind: 'canvas-region' as const,
    bounds: { x: 191, y: 107, width: 2, height: 2 },
  };
  if (keySlot) keySlot.dropSurface = dropSurface;
  else
    mount.inline.nodes.push({
      id: 'key-placement',
      transform: { position: [192, 216, 0] },
      bounds: { x: 0, y: 0, width: 384, height: 216 },
      dropSurface,
    });
  start.dropSurfaces = [
    {
      slotId: mount.inline.id,
      node: { compositionInstances: [], terminal: ['key-placement'] },
    },
  ];

  const mutation = defaultSceneData('Exploration Mutation');
  mutation.stage = { kind: 'inherited' };
  mutation.events = [
    {
      ...defaultSceneStep('runtime-world-transaction'),
      id: 'create-runtime-world',
      operations: [
        {
          kind: 'create-room',
          source: {
            kind: 'archetype',
            archetype: { $ref: { collection: 'archetypes', id: 'room-template' } },
          },
        },
        {
          kind: 'create-interactable',
          definition: interactableReference('dust'),
          quantity: 1,
          location: { kind: 'room', room: roomReference('start') },
          enabled: true,
          visible: true,
          roomPresentation: 'resolve',
        },
      ],
    },
    {
      ...defaultSceneStep('gameplay-effect-batch'),
      id: 'mutate-gameplay',
      operations: [
        {
          id: 'set-flag',
          kind: 'set-global-property',
          variable: sceneVariableRef('flag'),
          value: true,
        },
        {
          id: 'move-key',
          kind: 'move-instance',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
          location: {
            kind: 'inventory',
            inventory: {
              kind: 'inventory',
              inventory: { owner: { kind: 'project' }, inventoryId: 'inventory' },
            },
          },
        },
        {
          id: 'enable-key',
          kind: 'set-enabled',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
          enabled: true,
        },
        {
          id: 'hide-key',
          kind: 'set-visible',
          subject: { kind: 'interactable', interactable: interactableInstanceReference('key') },
          visible: false,
        },
        {
          id: 'set-key-note',
          kind: 'set-property',
          owner: {
            kind: 'interactable',
            interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
          },
          propertyId: 'note',
          value: 'mutated',
        },
        {
          id: 'consume-wallet-credit',
          kind: 'consume-quantity',
          mode: 'exact',
          source: {
            kind: 'interactable',
            interactable: interactableInstanceReference('wallet'),
          },
          quantity: 1,
        },
      ],
    },
    {
      ...defaultSceneStep('set-layout'),
      id: 'mount-stateful-layout',
      owner: 'runtime-session',
      layout: sceneLayoutRef('stateful-overlay'),
      action: 'show',
      slot: 'custom',
      waitForCompletion: false,
    },
    {
      ...defaultSceneStep('show-text'),
      id: 'mutation-complete',
      text: { markup: 'plain', source: { kind: 'inline', text: 'Mutation complete.' } },
      wait: 'input',
      autosaveSafePoint: true,
    },
  ];
  mutation.terminal = { kind: 'release-to-exploration' };
  project.scenes['exploration-mutation'] = {
    id: 'exploration-mutation',
    label: 'Exploration Mutation',
    data: mutation,
  };

  const interaction = project.interactions.actions!.data.rules.find(
    (rule) => rule.id === 'any-context',
  );
  if (interaction)
    interaction.program.instructions = [
      {
        id: 'exploration-scene',
        kind: 'call-scene',
        scene: sceneSceneRef('exploration-mutation'),
      },
    ];

  project.entrypoint = { kind: 'room', id: 'start' };
  return project;
}
