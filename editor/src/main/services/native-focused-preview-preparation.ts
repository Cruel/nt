import { randomUUID } from 'node:crypto';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { z } from 'zod';
import {
  focusedEditorDocumentRequestEnvelopeSchema,
  type FocusedEditorDocumentRequestEnvelope,
} from '../../shared/focused-preview-contracts';
import type { ShaderVariant } from '../../shared/shader-variants';
import type { EnginePreviewServer, FocusedAssetRegistration } from '../engine-preview-server';
import {
  nativeAuthoringDiagnosticSchema,
  nativeFocusedWorkingPreparationSchema,
  nativeFocusedWorkingRequestSchema,
  type NativeFocusedWorkingPreparation,
  type NativeFocusedWorkingRequest,
} from './native-authoring-worker-contract';
import { prepareFocusedWorkingArtifact } from './native-runtime-tool-service';

export type DemandFocusedVideo = (
  assetId: string,
) => import('../../shared/prepared-media-contracts').VideoPreparationStatus['state'];

/** Resolves once already-converted videos have had a chance to be confirmed. */
export type SettleFocusedVideos = (assetIds: string[]) => Promise<void>;

export interface FocusedHostPreparationRequest {
  videoPlaceholders: Record<string, 'pending' | 'failed'>;
  expectedWorkingRevision: number;
  snapshot: NativeFocusedWorkingPreparation;
  request: NativeFocusedWorkingRequest;
  projectRoot: string;
  privateRoot: string;
  requestId: string;
  shaderVariant: ShaderVariant;
}

const hostResultSchema = z.discriminatedUnion('ok', [
  z
    .object({
      ok: z.literal(false),
      diagnostics: z.array(nativeAuthoringDiagnosticSchema).min(1),
    })
    .strict(),
  z
    .object({
      ok: z.literal(true),
      workingRevision: z.number().int().nonnegative().safe(),
      admissionSourceRevision: z.string().regex(/^xxh3-128:[0-9a-f]{32}$/),
      sourceRevision: z.string().regex(/^sha256:[0-9a-f]{64}$/),
      document: focusedEditorDocumentRequestEnvelopeSchema,
      diagnostics: z.array(nativeAuthoringDiagnosticSchema),
    })
    .strict(),
]);

type Diagnostics = z.infer<typeof nativeAuthoringDiagnosticSchema>[];

export type PreparedFocusedWorking =
  | { status: 'superseded'; workingRevision: number; diagnostics: Diagnostics }
  | { status: 'blocked'; workingRevision: number; diagnostics: Diagnostics }
  | {
      status: 'prepared';
      pendingVideos: string[];
      failedVideos: string[];
      workingRevision: number;
      document: FocusedEditorDocumentRequestEnvelope;
      resourceRevision: string;
      fetchPaths: Readonly<Record<string, string>>;
      diagnostics: Diagnostics;
    };

interface Options {
  demandVideo?: DemandFocusedVideo;
  settleVideos?: SettleFocusedVideos;
  projectSessionId: string;
  projectRoot: string;
  expectedWorkingRevision: number;
  request: NativeFocusedWorkingRequest;
  shaderVariant: ShaderVariant;
  previewServer: Pick<EnginePreviewServer, 'captureFocusedGeneration' | 'registerFocusedAssets'>;
  captureSnapshot(): Promise<NativeFocusedWorkingPreparation>;
  isCurrent(): boolean;
  isSupersededByEdit?(): boolean;
  signal?: AbortSignal;
  invoke?: (
    payload: FocusedHostPreparationRequest,
    options?: { signal?: AbortSignal },
  ) => Promise<unknown>;
}

function focusedVideos(snapshot: NativeFocusedWorkingPreparation, options: Options) {
  const placeholders = new Map<string, 'pending' | 'failed'>();
  const pending = new Set<string>();
  if (options.request.subject === 'stage' || options.request.subject === 'composition') {
    const motion = z.object({
      kind: z.string(),
      video: z.object({ $ref: z.object({ id: z.string() }) }).nullish(),
    });
    const animations = z
      .record(z.string(), z.object({ data: z.object({ motions: z.array(motion) }) }))
      .parse(snapshot.project?.animations ?? {});
    const logicalIds = new Set<string>();
    for (const animation of Object.values(animations)) {
      for (const item of animation.data.motions) {
        if (item.kind === 'video' && item.video) logicalIds.add(item.video.$ref.id);
      }
    }
    // The native working snapshot already contains the focused dependency closure.
    const collectNodes = (value: unknown): void => {
      if (!Array.isArray(value)) return;
      for (const node of value) {
        if (!node || typeof node !== 'object') continue;
        if (node.visual?.kind === 'video') {
          const visual = motion.parse(node.visual);
          if (visual.video) logicalIds.add(visual.video.$ref.id);
        }
        collectNodes(node.children);
      }
    };
    for (const family of ['stages', 'compositions'] as const) {
      const records = z
        .record(z.string(), z.object({ data: z.object({ nodes: z.unknown() }).optional() }))
        .parse(snapshot.project?.[family] ?? {});
      for (const record of Object.values(records)) collectNodes(record.data?.nodes);
    }
    for (const id of logicalIds) {
      const physical = snapshot.localizedAssets[id] ?? id;
      const state = options.demandVideo?.(physical);
      if (!state || state === 'ready') continue;
      const failed = state === 'failed' || state === 'idle' || state === 'cancelled';
      placeholders.set(id, failed ? 'failed' : 'pending');
      if (!failed) pending.add(physical);
    }
  }
  return { videoPlaceholders: Object.fromEntries(placeholders), pendingVideos: [...pending] };
}

/** Main-owned admission, not an editor renderer or CLI image render. The
 * native worker owns the snapshot; the host owns lowering and staging; the
 * existing loopback server owns the lifetime of registered bytes. */
export async function prepareNativeFocusedWorking(
  options: Options,
): Promise<PreparedFocusedWorking> {
  const request = nativeFocusedWorkingRequestSchema.parse(options.request);
  if (request.subject === 'character' && request.previewInputs.characterId !== request.recordId)
    throw new Error('Character preview identity does not match its owning record.');
  const { projectSessionId, expectedWorkingRevision, previewServer } = options;
  const generation = previewServer.captureFocusedGeneration(projectSessionId);
  const superseded = Symbol();
  const assertCurrent = () => {
    if (
      !options.isCurrent() ||
      previewServer.captureFocusedGeneration(projectSessionId) !== generation
    ) {
      if (
        previewServer.captureFocusedGeneration(projectSessionId) === generation &&
        options.isSupersededByEdit?.()
      )
        throw superseded;
      throw new Error('Focused preparation was superseded by another edit or Project.');
    }
  };
  const capture = async () => {
    assertCurrent();
    const raw = await options.captureSnapshot().catch((error: unknown) => {
      assertCurrent();
      throw error;
    });
    const snapshot = nativeFocusedWorkingPreparationSchema.parse(raw);
    assertCurrent();
    if (snapshot.workingRevision !== expectedWorkingRevision)
      throw new Error('Focused preparation returned a stale working revision.');
    return snapshot;
  };
  try {
    const snapshot = await capture();
    if (!snapshot.accepted) {
      return {
        status: 'blocked',
        workingRevision: expectedWorkingRevision,
        diagnostics: snapshot.diagnostics.length
          ? snapshot.diagnostics
          : [
              {
                code: 'focused.preparation.rejected',
                path: '/',
                severity: 'error',
                message: snapshot.error,
              },
            ],
      };
    }
    const privateRoot = await mkdtemp(path.join(tmpdir(), 'noveltea-focused-working-'));
    let registration: FocusedAssetRegistration | undefined;
    let published = false;
    try {
      assertCurrent();
      const requestId = randomUUID();
      let videos = focusedVideos(snapshot, options);
      if (videos.pendingVideos.length && options.settleVideos) {
        await options.settleVideos(videos.pendingVideos);
        assertCurrent();
        videos = focusedVideos(snapshot, options);
      }
      const { videoPlaceholders, pendingVideos } = videos;
      const abortController = new AbortController();
      const onExternalAbort = () => abortController.abort();
      if (options.signal) {
        if (options.signal.aborted) abortController.abort();
        else options.signal.addEventListener('abort', onExternalAbort, { once: true });
      }
      // Propagate supersession or project switch into the active native host
      // operation so an in-flight FFmpeg encode stops promptly.
      const watchCurrent = setInterval(() => {
        if (
          !options.isCurrent() ||
          previewServer.captureFocusedGeneration(projectSessionId) !== generation
        ) {
          abortController.abort();
        }
      }, 100);
      let rawReply: unknown;
      try {
        rawReply = await (options.invoke ?? prepareFocusedWorkingArtifact)(
          {
            videoPlaceholders,
            expectedWorkingRevision,
            snapshot,
            request,
            projectRoot: options.projectRoot,
            privateRoot,
            requestId,
            shaderVariant: options.shaderVariant,
          },
          { signal: abortController.signal },
        );
      } catch (invokeError) {
        assertCurrent();
        throw invokeError;
      } finally {
        clearInterval(watchCurrent);
        options.signal?.removeEventListener('abort', onExternalAbort);
      }
      const reply = hostResultSchema.parse(rawReply);
      assertCurrent();
      if (!reply.ok)
        return {
          status: 'blocked',
          workingRevision: expectedWorkingRevision,
          diagnostics: reply.diagnostics,
        };
      const document = reply.document;
      if (
        reply.workingRevision !== expectedWorkingRevision ||
        reply.admissionSourceRevision !== snapshot.sourceRevision ||
        document.projectInstanceId !== reply.sourceRevision ||
        document.requestId !== requestId ||
        document.recordId !== request.recordId ||
        document.kind !== `${request.subject}-preview` ||
        document.applySequence !== 1 ||
        document.resourceStageGeneration !== 1 ||
        document.resources.some(
          (entry) =>
            entry.sourceKind === 'shader-compiled-output' &&
            entry.shaderVariant !== options.shaderVariant,
        )
      )
        throw new Error('Focused host preparation identity mismatch.');
      // Both physical sources and dirty overlays can change while the host is
      // preparing. Re-admit the same exact source evidence after registration.
      registration = await previewServer.registerFocusedAssets({
        projectSessionId,
        expectedGeneration: generation,
        privateRoot,
        resources: document.resources,
      });
      assertCurrent();
      const latest = await capture();
      if (
        !latest.accepted ||
        latest.sourceRevision !== snapshot.sourceRevision ||
        latest.graphGeneration !== snapshot.graphGeneration
      )
        throw new Error('Focused working source evidence changed during preparation.');
      assertCurrent();
      published = true;
      return {
        status: 'prepared',
        pendingVideos,
        failedVideos: Object.keys(videoPlaceholders).filter(
          (id) => videoPlaceholders[id] === 'failed',
        ),
        workingRevision: expectedWorkingRevision,
        document,
        resourceRevision: document.resourceRevision,
        fetchPaths: registration.fetchPaths,
        diagnostics: reply.diagnostics,
      };
    } finally {
      if (!published) {
        if (registration) await registration.release();
        else await rm(privateRoot, { recursive: true, force: true });
      }
    }
  } catch (error) {
    if (error === superseded)
      return { status: 'superseded', workingRevision: expectedWorkingRevision, diagnostics: [] };
    throw error;
  }
}
