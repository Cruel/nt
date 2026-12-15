import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import {
  characterAssetRef,
  defaultCharacterData,
  parseCharacterData,
  type CharacterData,
  type CharacterPresentationProfileData,
} from '../../shared/project-schema/authoring-characters';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import { overridesForGameplayInstanceEdit } from './archetype-operations';
import type { EntityOperationDiagnostic, EntityOperationResult } from './entity-operations';
import type { JsonPatchOperation } from './json-patch';

export interface ReplaceCharacterDataPayload {
  characterId: string;
  data: unknown;
}

export function createCharacterProfile(
  id: string,
  label: string,
  kind: 'layered-2d' | 'model-3d',
  assetId?: string,
): CharacterPresentationProfileData {
  if (kind === 'layered-2d') return { ...defaultCharacterData().profiles[0]!, id, label };
  if (!assetId) throw new Error('A Model Asset is required.');
  return {
    id,
    label,
    kind,
    asset: characterAssetRef(assetId),
    defaultPoseId: 'default',
    poses: [{ id: 'default', label: 'Default' }],
    automaticAnimations: { blink: null, speaking: null },
  };
}

// Type conversion is one record transaction, not independent edits to the
// profile and the semantic mappings that depend on its representation.
export function switchCharacterProfileKind(
  data: CharacterData,
  profileId: string,
  kind: 'layered-2d' | 'model-3d',
  assetId?: string,
): CharacterData {
  const profile = data.profiles.find((item) => item.id === profileId);
  if (!profile || (profile.kind ?? 'layered-2d') === kind) return data;
  const replacement = createCharacterProfile(profile.id, profile.label, kind, assetId);
  return {
    ...data,
    profiles: data.profiles.map((item) => (item.id === profileId ? replacement : item)),
    expressions: data.expressions.map((item) => ({
      ...item,
      profiles: item.profiles.filter((mapping) => mapping.profileId !== profileId),
    })),
    appearances: data.appearances.map((item) => ({
      ...item,
      profiles: item.profiles.filter((mapping) => mapping.profileId !== profileId),
    })),
    gestures: data.gestures.map((item) => ({
      ...item,
      profiles: item.profiles.filter((mapping) => mapping.profileId !== profileId),
    })),
    idles: data.idles.map((item) => ({
      ...item,
      ...(item.profiles
        ? { profiles: item.profiles.filter((mapping) => mapping.profileId !== profileId) }
        : {}),
    })),
  };
}

function error(message: string, path?: string): EntityOperationDiagnostic {
  return { severity: 'error', message, path };
}

function pathForCharacter(characterId: string) {
  return buildJsonPointer(['characters', characterId]);
}

function pathForCharacterData(characterId: string) {
  return buildJsonPointer(['characters', characterId, 'data']);
}

export function replaceCharacterDataPatches(
  document: unknown,
  payload: ReplaceCharacterDataPayload,
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return { patches: [], diagnostics: [error('Current document is not a NovelTea project.')] };
  const record = document.characters[payload.characterId];
  if (!record)
    return {
      patches: [],
      diagnostics: [
        error('Character record does not exist.', pathForCharacter(payload.characterId)),
      ],
    };
  const data = parseCharacterData(payload.data);
  if (!data)
    return {
      patches: [],
      diagnostics: [error('Character data is invalid.', pathForCharacterData(payload.characterId))],
    };
  const overrides = overridesForGameplayInstanceEdit(document, 'characters', payload.characterId, {
    ...record,
    data,
  });
  if (overrides === null)
    return {
      patches: [],
      diagnostics: [error('Character Archetype configuration cannot be resolved.')],
    };
  const patches: JsonPatchOperation[] = [
    {
      op: 'replace',
      path: pathForCharacterData(payload.characterId),
      value: toJsonValue(data),
    },
  ];
  if (record.archetype)
    patches.push({
      op: Object.prototype.hasOwnProperty.call(record, 'archetypeOverrides') ? 'replace' : 'add',
      path: buildJsonPointer(['characters', payload.characterId, 'archetypeOverrides']),
      value: toJsonValue(overrides),
    });
  return { patches, affectedPaths: patches.map((patch) => patch.path) };
}
