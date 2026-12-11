export { AUTHORING_PROJECT_SCHEMA } from '../schema-static-contracts';

export const authoringCollectionKeys = [
  'assets',
  'animations',
  'variables',
  'materials',
  'layouts',
  'archetypes',
  'characters',
  'rooms',
  'stages',
  'compositions',
  'motion-tracks',
  'interactables',
  'verbs',
  'interactions',
  'dialogues',
  'scenes',
  'maps',
  'scripts',
  'tests',
] as const;

export type AuthoringCollectionKey = (typeof authoringCollectionKeys)[number];

export interface AuthoringCollectionMetadata {
  key: AuthoringCollectionKey;
  label: string;
  singularLabel: string;
  nodeType:
    | 'asset'
    | 'animation'
    | 'variable'
    | 'material'
    | 'layout'
    | 'archetype'
    | 'character'
    | 'room'
    | 'stage'
    | 'composition'
    | 'motion-track'
    | 'interactable'
    | 'verb'
    | 'interaction'
    | 'dialogue'
    | 'scene'
    | 'map'
    | 'script'
    | 'test';
}

export const authoringCollectionMetadata: Record<
  AuthoringCollectionKey,
  AuthoringCollectionMetadata
> = {
  assets: { key: 'assets', label: 'Assets', singularLabel: 'Asset', nodeType: 'asset' },
  animations: {
    key: 'animations',
    label: 'Animations',
    singularLabel: 'Animation',
    nodeType: 'animation',
  },
  variables: {
    key: 'variables',
    label: 'Variables',
    singularLabel: 'Variable',
    nodeType: 'variable',
  },
  materials: {
    key: 'materials',
    label: 'Materials',
    singularLabel: 'Material',
    nodeType: 'material',
  },
  layouts: { key: 'layouts', label: 'Layouts', singularLabel: 'Layout', nodeType: 'layout' },
  archetypes: {
    key: 'archetypes',
    label: 'Archetypes',
    singularLabel: 'Archetype',
    nodeType: 'archetype',
  },
  characters: {
    key: 'characters',
    label: 'Characters',
    singularLabel: 'Character',
    nodeType: 'character',
  },
  rooms: { key: 'rooms', label: 'Rooms', singularLabel: 'Room', nodeType: 'room' },
  stages: { key: 'stages', label: 'Stages', singularLabel: 'Stage', nodeType: 'stage' },
  compositions: {
    key: 'compositions',
    label: 'Compositions',
    singularLabel: 'Composition',
    nodeType: 'composition',
  },
  'motion-tracks': {
    key: 'motion-tracks',
    label: 'Motion Tracks',
    singularLabel: 'Motion Track',
    nodeType: 'motion-track',
  },
  interactables: {
    key: 'interactables',
    label: 'Interactables',
    singularLabel: 'Interactable',
    nodeType: 'interactable',
  },
  verbs: { key: 'verbs', label: 'Verbs', singularLabel: 'Verb', nodeType: 'verb' },
  interactions: {
    key: 'interactions',
    label: 'Interactions',
    singularLabel: 'Interaction',
    nodeType: 'interaction',
  },
  dialogues: {
    key: 'dialogues',
    label: 'Dialogues',
    singularLabel: 'Dialogue',
    nodeType: 'dialogue',
  },
  scenes: { key: 'scenes', label: 'Scenes', singularLabel: 'Scene', nodeType: 'scene' },
  maps: { key: 'maps', label: 'Maps', singularLabel: 'Map', nodeType: 'map' },
  scripts: { key: 'scripts', label: 'Scripts', singularLabel: 'Script', nodeType: 'script' },
  tests: { key: 'tests', label: 'Tests', singularLabel: 'Test', nodeType: 'test' },
};

export function isAuthoringCollectionKey(value: unknown): value is AuthoringCollectionKey {
  return (
    typeof value === 'string' && authoringCollectionKeys.includes(value as AuthoringCollectionKey)
  );
}
