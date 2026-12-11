import type { JsonPatchOperation } from '@/project/json-patch';
import type { EntityOperationResult } from './entity-operations';
import { resolveGameplayInstanceRecord } from '../../shared/project-schema/authoring-archetypes';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import { imageNormalizedRectSchema } from '../../shared/project-schema/authoring-hotspots';
import {
  parseInteractableData,
  type InteractableData,
} from '../../shared/project-schema/authoring-interactables';
import { replaceInteractableDataPatches } from './interactable-operations';

const error = (message: string, path?: string) => ({ severity: 'error' as const, message, path });

function resolvedInteractableData(
  document: Parameters<typeof resolveGameplayInstanceRecord>[0],
  interactableId: string,
) {
  const record = document.interactables[interactableId];
  return record
    ? parseInteractableData(resolveGameplayInstanceRecord(document, 'interactable', record)?.data)
    : null;
}

export function updateInteractableHotspots(
  document: unknown,
  interactableId: string,
  update: (data: InteractableData) => InteractableData | null,
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return { patches: [], diagnostics: [error('Current document is not a NovelTea project.')] };
  const data = resolvedInteractableData(document, interactableId);
  if (!data)
    return {
      patches: [],
      diagnostics: [error('Interactable record does not exist or is invalid.')],
    };
  const next = update(data);
  if (!next) return { patches: [], diagnostics: [error('Hotspot operation was refused.')] };
  return replaceInteractableDataPatches(document, { interactableId, data: next });
}

export function deleteInteractableHotspot(
  document: unknown,
  interactableId: string,
  hotspotId: string,
): EntityOperationResult {
  return updateInteractableHotspots(document, interactableId, (data) =>
    data.presentation.inputRegions.some((item) => item.id === hotspotId)
      ? {
          ...data,
          presentation: {
            ...data.presentation,
            inputRegions: data.presentation.inputRegions.filter((item) => item.id !== hotspotId),
          },
        }
      : null,
  );
}

export function renameHotspot(
  document: unknown,
  kind: 'interactable',
  ownerId: string,
  hotspotId: string,
  nextId: string,
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return { patches: [], diagnostics: [error('Current document is not a NovelTea project.')] };
  const patches: JsonPatchOperation[] = [];
  if (kind === 'interactable') {
    const data = resolvedInteractableData(document, ownerId);
    if (!data) return { patches: [], diagnostics: [error('Interactable record is invalid.')] };
    const items = data.presentation.inputRegions;
    if (!items.some((item) => item.id === hotspotId))
      return { patches: [], diagnostics: [error('Hotspot does not exist.')] };
    if (hotspotId !== nextId && items.some((item) => item.id === nextId))
      return { patches: [], diagnostics: [error('Hotspot ID is invalid or already exists.')] };
    const replacement = replaceInteractableDataPatches(document, {
      interactableId: ownerId,
      data: {
        ...data,
        presentation: {
          ...data.presentation,
          inputRegions: items.map((item) =>
            item.id === hotspotId ? { ...item, id: nextId } : item,
          ),
        },
      },
    });
    if (replacement.diagnostics?.some((item) => item.severity === 'error')) return replacement;
    patches.push(...replacement.patches);
  }
  return { patches, affectedPaths: patches.map((patch) => patch.path) };
}

export function validBounds(value: unknown) {
  return imageNormalizedRectSchema.safeParse(value).success;
}
