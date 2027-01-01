import type { z } from 'zod';
import {
  compositionPreviewInputsSchema,
  layoutPreviewInputsSchema,
  roomPreviewInputsSchema,
  stagePreviewInputsSchema,
  modelPreviewInputsSchema,
  characterPreviewInputsSchema,
  materialPreviewInputsSchema,
  textStylePreviewInputsSchema,
  dialogueSpeechPreviewInputsSchema,
  transportPinnedFocusedDocument,
  type FocusedPreviewDocumentKind,
  type FocusedPreviewHostCapabilities,
  type FocusedRecordPreviewDocument,
  type PreviewRootKey,
} from '../../shared/focused-preview-contracts';
import { nativeFocusedWorkingRequestSchema } from '../../main/services/native-authoring-worker-contract';
import { effectivePreviewLocale } from '../../shared/preview-locale';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import { sha256PrefixedUtf8 } from '../../shared/web-crypto';

export interface FocusedPreviewBuildContext {
  onVideos?(pending: string[], failed: string[]): void;
  project: AuthoringProject;
  projectSessionId: string | null;
  nativeWorkingRevision: number | null | undefined;
  projectInstanceId: string;
  projectRevision: number;
  root: PreviewRootKey;
  inputs: unknown;
  inputRevision: `sha256:${string}`;
  hostCapabilities: FocusedPreviewHostCapabilities;
}

interface FocusedPreviewAdapter {
  inputSchema: z.ZodType;
  topologyDependent: boolean;
  owningPath(root: PreviewRootKey): string;
  build(context: FocusedPreviewBuildContext): Promise<FocusedRecordPreviewDocument | null>;
}

function canonicalize(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(canonicalize);
  if (!value || typeof value !== 'object') return value;
  return Object.fromEntries(
    Object.entries(value as Record<string, unknown>)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([key, child]) => [key, canonicalize(child)]),
  );
}

export async function canonicalFocusedPreviewInputRevision(
  value: unknown,
): Promise<`sha256:${string}`> {
  return sha256PrefixedUtf8(JSON.stringify(canonicalize(value)));
}

async function prepareNativeDocument(
  context: FocusedPreviewBuildContext,
): Promise<FocusedRecordPreviewDocument | null> {
  const { projectSessionId, nativeWorkingRevision, root } = context;
  if (!projectSessionId || nativeWorkingRevision == null)
    throw new Error('Native focused preview requires an acknowledged Project revision.');
  const { displayPreference, locale, ...previewInputs } = context.inputs as Record<string, unknown>;
  if (root.kind === 'character-preview' && previewInputs.characterId !== root.recordId)
    throw new Error('Character preview must match its owning record.');
  const request = nativeFocusedWorkingRequestSchema.parse({
    subject:
      root.kind === 'character-preview'
        ? 'character'
        : root.kind === 'model-preview'
          ? 'model'
          : root.kind === 'material-preview'
            ? 'material'
            : root.kind === 'stage-preview'
              ? 'stage'
              : root.kind === 'composition-preview'
                ? 'composition'
                : root.kind === 'room-preview'
                  ? 'room'
                  : root.kind === 'text-style-preview'
                    ? 'text-style'
                    : root.kind === 'dialogue-speech-preview'
                      ? 'dialogue-speech'
                      : 'layout',
    recordId: root.recordId,
    locale:
      (root.kind === 'text-style-preview' || root.kind === 'dialogue-speech-preview') &&
      typeof locale === 'string'
        ? locale
        : effectivePreviewLocale(context.project),
    displayPreference,
    previewInputs,
  });
  const result = await window.noveltea.nativeProjectPrepareFocusedWorking(
    projectSessionId,
    nativeWorkingRevision,
    request,
    context.hostCapabilities.activeShaderVariant,
  );
  if (result.workingRevision !== nativeWorkingRevision)
    throw new Error('Native focused preview returned a stale working revision.');
  if (result.status === 'superseded') return null;
  if (result.status === 'blocked')
    throw new Error(
      result.diagnostics.map((item) => item.message).join('\n') ||
        'Native focused preparation was blocked.',
    );
  if (
    result.document.kind !== root.kind ||
    result.document.recordId !== root.recordId ||
    result.document.resourceRevision !== result.resourceRevision
  )
    throw new Error('Native focused preview returned a mismatched document.');
  context.onVideos?.(result.pendingVideos, result.failedVideos);
  return transportPinnedFocusedDocument(result.document, result.fetchPaths, {
    projectInstanceId: context.projectInstanceId,
    projectRevision: context.projectRevision,
    inputRevision: context.inputRevision,
  });
}

const adapters = new Map<FocusedPreviewDocumentKind, FocusedPreviewAdapter>();
for (const [kind, collection, inputSchema, topologyDependent] of [
  ['stage-preview', 'stages', stagePreviewInputsSchema, true],
  ['model-preview', 'assets', modelPreviewInputsSchema, true],
  ['character-preview', 'characters', characterPreviewInputsSchema, true],
  ['material-preview', 'materials', materialPreviewInputsSchema, false],
  ['composition-preview', 'compositions', compositionPreviewInputsSchema, true],
  ['room-preview', 'rooms', roomPreviewInputsSchema, true],
  ['layout-preview', 'layouts', layoutPreviewInputsSchema, false],
  ['text-style-preview', 'typography/styles', textStylePreviewInputsSchema, false],
  ['dialogue-speech-preview', 'dialogues', dialogueSpeechPreviewInputsSchema, false],
] as const) {
  adapters.set(kind, {
    inputSchema,
    topologyDependent,
    owningPath: (root) =>
      kind === 'stage-preview' && root.recordId.startsWith('room:')
        ? `/rooms/${root.recordId.split(':')[1]}`
        : `/${collection}/${root.recordId}`,
    build: prepareNativeDocument,
  });
}

export function focusedPreviewAdapterFor(kind: FocusedPreviewDocumentKind): FocusedPreviewAdapter {
  const adapter = adapters.get(kind);
  if (!adapter)
    throw new Error(`No production focused preview adapter is registered for '${kind}'.`);
  return adapter;
}

export function validateFocusedPreviewInputs(kind: FocusedPreviewDocumentKind, inputs: unknown) {
  return focusedPreviewAdapterFor(kind).inputSchema.parse(inputs);
}
