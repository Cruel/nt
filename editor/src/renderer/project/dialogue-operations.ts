import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { parseDialogueData } from '../../shared/project-schema/authoring-dialogues';
import { dialogueMessageCueUsages } from '../../shared/authoring-structured-messages';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import type { EntityOperationDiagnostic, EntityOperationResult } from './entity-operations';
import type { JsonPatchOperation } from './json-patch';
import { renameSpeechTracksPatches } from './speech-operations';
import {
  preserveStructuredMessageIdentityPatches,
  type StructuredMessageOwnerMove,
} from './structured-message-operations';

export interface ReplaceDialogueDataPayload {
  dialogueId: string;
  data: unknown;
  semanticOwnerMoves?: StructuredMessageOwnerMove[];
}

function error(message: string, path?: string): EntityOperationDiagnostic {
  return { severity: 'error', message, path };
}

function pathForDialogue(dialogueId: string) {
  return buildJsonPointer(['dialogues', dialogueId]);
}

function pathForDialogueData(dialogueId: string) {
  return buildJsonPointer(['dialogues', dialogueId, 'data']);
}

export function replaceDialogueDataPatches(
  document: unknown,
  payload: ReplaceDialogueDataPayload,
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return { patches: [], diagnostics: [error('Current document is not a NovelTea project.')] };
  const record = document.dialogues[payload.dialogueId];
  if (!record)
    return {
      patches: [],
      diagnostics: [error('Dialogue record does not exist.', pathForDialogue(payload.dialogueId))],
    };
  const data = parseDialogueData(payload.data);
  if (!data)
    return {
      patches: [],
      diagnostics: [error('Dialogue data is invalid.', pathForDialogueData(payload.dialogueId))],
    };
  const messageIdentity = preserveStructuredMessageIdentityPatches(
    document,
    payload.semanticOwnerMoves ?? [],
  );
  if (messageIdentity.conflict)
    return {
      patches: [],
      diagnostics: [error(messageIdentity.conflict.message, messageIdentity.conflict.path)],
    };
  const patch: JsonPatchOperation = {
    op: 'replace',
    path: pathForDialogueData(payload.dialogueId),
    value: toJsonValue(data),
  };
  return {
    patches: [patch, ...messageIdentity.patches],
    affectedPaths: [patch.path, ...messageIdentity.affectedPaths],
  };
}

export interface RenameDialogueSegmentPayload {
  dialogueId: string;
  segmentId: string;
  nextId: string;
}

export interface RenameDialogueCuePayload extends RenameDialogueSegmentPayload {
  cueId: string;
}

/** Find a segment, which is unique in its Dialogue, and rename it or one of its cues. */
function renameDialogueIdentity(
  document: unknown,
  payload: RenameDialogueSegmentPayload,
  cueId?: string,
): EntityOperationResult {
  const { dialogueId, segmentId, nextId } = payload;
  const failed = (message: string, path = pathForDialogueData(dialogueId)) => ({
    patches: [],
    diagnostics: [error(message, path)],
  });
  if (!isAuthoringProjectView(document))
    return { patches: [], diagnostics: [error('Current document is not a NovelTea project.')] };
  const data = parseDialogueData(document.dialogues[dialogueId]?.data);
  if (!data) return failed('Dialogue record does not exist.', pathForDialogue(dialogueId));
  const sequences = data.blocks.flatMap((block) => (block.type === 'sequence' ? [block] : []));
  const block = sequences.find((entry) => entry.segments.some(({ id }) => id === segmentId));
  const segment = block?.segments.find(({ id }) => id === segmentId);
  if (!block || !segment) return failed(`Dialogue segment '${segmentId}' does not exist.`);
  if (nextId === (cueId ?? segmentId)) return failed('New ID must be different.');

  const line = segment.type === 'line' ? segment : null;
  const cue = cueId === undefined ? null : line?.cues.find(({ id }) => id === cueId);
  if (cueId !== undefined && !cue) return failed(`Dialogue cue '${cueId}' does not exist.`);
  const taken = cue
    ? line!.cues.some(({ id }) => id === nextId)
    : sequences.some((entry) => entry.segments.some(({ id }) => id === nextId));
  if (taken) return failed(`ID '${nextId}' already exists.`);

  const renamed = cue
    ? {
        ...line!,
        cues: line!.cues.map((entry) => (entry.id === cueId ? { ...entry, id: nextId } : entry)),
      }
    : { ...segment, id: nextId };
  const segmentsPath = `${pathForDialogueData(dialogueId)}/blocks/@${block.id}/segments`;
  const result = replaceDialogueDataPatches(document, {
    dialogueId,
    data: {
      ...data,
      blocks: data.blocks.map((entry) =>
        entry === block
          ? {
              ...block,
              segments: block.segments.map((entry) => (entry === segment ? renamed : entry)),
            }
          : entry,
      ),
    },
    semanticOwnerMoves: cue
      ? []
      : [{ fromPrefix: `${segmentsPath}/@${segmentId}`, toPrefix: `${segmentsPath}/@${nextId}` }],
  });
  if (result.diagnostics?.length) return result;

  const speech =
    line && (!cue || cue.kind === 'voice')
      ? renameSpeechTracksPatches(
          document,
          { dialogue: dialogueId, line: segmentId, ...(cueId ? { voiceCue: cueId } : {}) },
          cueId
            ? { dialogue: dialogueId, line: segmentId, voiceCue: nextId }
            : { dialogue: dialogueId, line: nextId },
        )
      : { patches: [], diagnostics: [] };
  if (speech.diagnostics.length) return speech;
  const patches = [...result.patches, ...speech.patches];

  if (cueId) {
    const usages = dialogueMessageCueUsages(document);
    const own = usages.find(({ path }) => path === `${segmentsPath}/@${segmentId}/text`);
    const shared = usages.find(
      (usage) =>
        usage !== own &&
        usage.messageId === own?.messageId &&
        usage.cues.some(({ id }) => id === cueId),
    );
    if (shared)
      return failed(
        `Another Line uses the same text and cue '${cueId}'. Give one of them its own text before renaming the cue.`,
        shared.path,
      );
    for (const [locale, messages] of Object.entries(document.localization.translations)) {
      const placements = own && messages[own.messageId]?.dialogueCues;
      if (!placements?.some(({ id }) => id === cueId)) continue;
      const path = buildJsonPointer([
        'localization',
        'translations',
        locale,
        own!.messageId,
        'dialogueCues',
      ]);
      if (placements.some(({ id }) => id === nextId))
        return failed(`The '${locale}' translation already places a cue '${nextId}'.`, path);
      patches.push({
        op: 'replace',
        path,
        value: toJsonValue(
          placements.map((entry) => (entry.id === cueId ? { ...entry, id: nextId } : entry)),
        ),
      });
    }
  }
  return { patches, affectedPaths: [...new Set(patches.map(({ path }) => path))] };
}

export function renameDialogueSegmentPatches(
  document: unknown,
  payload: RenameDialogueSegmentPayload,
): EntityOperationResult {
  return renameDialogueIdentity(document, payload);
}

/** Speech timing and translated placements name a cue, so they move with it. */
export function renameDialogueCuePatches(
  document: unknown,
  payload: RenameDialogueCuePayload,
): EntityOperationResult {
  return renameDialogueIdentity(document, payload, payload.cueId);
}
