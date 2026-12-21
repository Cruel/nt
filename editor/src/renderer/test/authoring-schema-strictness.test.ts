import { describe, expect, it } from 'vite-plus/test';
import { assetDataSchema } from '../../shared/project-schema/authoring-assets';
import {
  defaultCharacterData,
  characterDataSchema,
} from '../../shared/project-schema/authoring-characters';
import {
  defaultDialogueData,
  dialogueDataSchema,
} from '../../shared/project-schema/authoring-dialogues';
import {
  defaultInteractableData,
  interactableDataSchema,
} from '../../shared/project-schema/authoring-interactables';
import {
  defaultInteractionData,
  interactionDataSchema,
} from '../../shared/project-schema/authoring-interactions';
import { defaultLayoutData, layoutDataSchema } from '../../shared/project-schema/authoring-layouts';
import { defaultMapData, mapDataSchema } from '../../shared/project-schema/authoring-maps';
import {
  defaultMaterialData,
  materialDataSchema,
} from '../../shared/project-schema/authoring-materials';
import { defaultRoomData, roomDataSchema } from '../../shared/project-schema/authoring-rooms';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneDataSchema,
} from '../../shared/project-schema/authoring-scenes';
import {
  defaultScriptModuleData,
  scriptModuleDataSchema,
} from '../../shared/project-schema/authoring-script-modules';
import { defaultTestData, testDataSchema } from '../../shared/project-schema/authoring-tests';
import {
  defaultVariableData,
  variableDataSchema,
} from '../../shared/project-schema/authoring-variables';
import { defaultVerbData, verbDataSchema } from '../../shared/project-schema/authoring-verbs';
import {
  authoringProjectSchema,
  createAuthoringProject,
} from '../../shared/project-schema/authoring-project';

describe('authoring schema strictness', () => {
  it('rejects retired Item collections and definition-owned Interactable state', () => {
    const project = createAuthoringProject();
    expect(authoringProjectSchema.safeParse({ ...project, itemDefinitions: {} }).success).toBe(
      false,
    );
    expect(authoringProjectSchema.safeParse({ ...project, itemStacks: {} }).success).toBe(false);
    expect(
      interactableDataSchema.safeParse({
        ...defaultInteractableData(),
        initialState: { enabled: true, visible: true },
      }).success,
    ).toBe(false);
  });

  it('rejects the retired Room Environment asset compatibility shape', () => {
    const room = defaultRoomData();
    expect(
      roomDataSchema.safeParse({
        ...room,
        environments: [
          {
            id: 'fog',
            condition: { kind: 'always' },
            asset: null,
            visual: null,
            materialApplication: null,
            bounds: { x: 0, y: 0, width: 1, height: 1 },
            plane: 'world-background',
            order: 0,
            clock: 'gameplay',
            scrollPerSecond: { x: 0, y: 0 },
            opacity: 1,
            visible: true,
          },
        ],
      }).success,
    ).toBe(false);
  });

  it('rejects unknown fields at representative nested data in every collection family', () => {
    const character = defaultCharacterData();
    const dialogue = defaultDialogueData();
    const interactable = defaultInteractableData();
    const layout = defaultLayoutData();
    const room = defaultRoomData();
    const scene = defaultSceneData();
    const test = defaultTestData();

    const cases: Array<{ name: string; accepted: boolean }> = [
      {
        name: 'assets',
        accepted: assetDataSchema.safeParse({
          kind: 'binary',
          source: { type: 'project-file', path: 'assets/file.bin', unexpected: true },
          aliases: [],
        }).success,
      },
      {
        name: 'variables',
        accepted: variableDataSchema.safeParse({ ...defaultVariableData(), unexpected: true })
          .success,
      },
      {
        name: 'materials',
        accepted: materialDataSchema.safeParse({
          ...defaultMaterialData(),
          preview: { geometry: 'quad', background: 'checker', unexpected: true },
        }).success,
      },
      {
        name: 'layouts',
        accepted: layoutDataSchema.safeParse({
          ...layout,
          rml: { ...layout.rml, unexpected: true },
        }).success,
      },
      {
        name: 'characters',
        accepted: characterDataSchema.safeParse({
          ...character,
          profiles: [
            {
              ...character.profiles[0],
              poses: [{ ...character.profiles[0]!.poses[0], unexpected: true }],
            },
          ],
        }).success,
      },
      {
        name: 'rooms',
        accepted: roomDataSchema.safeParse({
          ...room,
          stages: [{ inline: { id: 'default', nodes: [{ id: 'background', unexpected: true }] } }],
        }).success,
      },
      {
        name: 'interactables',
        accepted: interactableDataSchema.safeParse({
          ...interactable,
          presentation: { ...interactable.presentation, unexpected: true },
        }).success,
      },
      {
        name: 'verbs',
        accepted: verbDataSchema.safeParse({
          ...defaultVerbData(),
          defaultProgram: {
            instructions: [],
            completion: { kind: 'return' },
            outcome: 'handled',
            unexpected: true,
          },
        }).success,
      },
      {
        name: 'interactions',
        accepted: interactionDataSchema.safeParse({ ...defaultInteractionData(), unexpected: true })
          .success,
      },
      {
        name: 'dialogues',
        accepted: dialogueDataSchema.safeParse({
          ...dialogue,
          blocks: [{ ...dialogue.blocks[0], unexpected: true }],
        }).success,
      },
      {
        name: 'scenes',
        accepted: sceneDataSchema.safeParse({
          ...scene,
          steps: [{ ...defaultSceneStep('wait'), unexpected: true }],
        }).success,
      },
      {
        name: 'maps',
        accepted: mapDataSchema.safeParse({
          ...defaultMapData(),
          presentation: { ...defaultMapData().presentation, unexpected: true },
        }).success,
      },
      {
        name: 'scripts',
        accepted: scriptModuleDataSchema.safeParse({
          ...defaultScriptModuleData('module'),
          source: { kind: 'project-file', path: 'scripts/module.lua', unexpected: true },
        }).success,
      },
      {
        name: 'tests',
        accepted: testDataSchema.safeParse({
          ...test,
          steps: [{ ...test.steps[0], tick: { ...test.steps[0]!.tick, unexpected: true } }],
        }).success,
      },
    ];

    expect(cases.filter((item) => item.accepted)).toEqual([]);
  });

  it('rejects retired positional Verb and Interaction fields', () => {
    expect(
      verbDataSchema.safeParse({ ...defaultVerbData(), arity: 1, operandRoles: ['target'] })
        .success,
    ).toBe(false);
    expect(
      interactionDataSchema.safeParse({
        kind: 'interaction',
        rules: [
          {
            id: 'legacy-rule',
            verb: { $ref: { collection: 'verbs', id: 'use' } },
            operands: [{ kind: 'any-subject' }],
            context: { kind: 'any' },
            program: {
              instructions: [],
              completion: { kind: 'return' },
              outcome: 'handled',
            },
          },
        ],
      }).success,
    ).toBe(false);
  });
});
