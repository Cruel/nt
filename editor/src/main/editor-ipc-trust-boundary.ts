import { nativeFocusedWorkingRequestSchema } from './services/native-authoring-worker-contract';
import { z } from 'zod';
import {
  modelStageImportRequestSchema,
  modelTextureExtractionRequestSchema,
} from '../shared/model-asset-inspection';
import { EDITOR_IPC_FAILURE, EditorIpcBoundaryError } from '../shared/editor-ipc-boundary';
import {
  imageThumbnailPrewarmRequestSchema,
  imageThumbnailRequestSchema,
  cancelImageThumbnailPrewarmRequestSchema,
} from '../shared/image-thumbnails';
import {
  COMFYUI_IPC_LIMITS,
  comfyUiConfigSchema,
  comfyUiSharedUserConfigSchema,
  comfyUiPromptSchema,
  comfyUiServerUrlSchema,
  comfyUiWorkflowIdSchema,
  comfyUiWorkflowLabelSchema,
  utf8ByteLength,
} from '../shared/comfyui';
import {
  parseComfyUiWorkflowDefinition,
  type ComfyUiWorkflowKey,
} from '../shared/comfyui-workflows';
import {
  assetAttachmentPurposeValues,
  isSafeProjectAssetPath,
  isSafeProjectAttachmentPath,
} from '../shared/project-schema/authoring-assets';
import { authoringCollectionKeys } from '../shared/project-schema/authoring-collections';
import { entityIdSchema } from '../shared/project-schema/authoring-common';
import { nativeTextReconciliationOwner } from '../shared/native-external-source-owners';
import {
  editorPendingRawInputSchema,
  editorProjectStateSchema,
} from '../shared/project-schema/editor-project-state';
import { compiledProjectWireSchema } from '../shared/project-schema/compiled-project';
import { preparedRuntimeArtifactSchema } from '../shared/project-schema/prepared-runtime-artifact';
import {
  PLAYER_RUNTIME_API_VERSION,
  assetMemoryPolicyDefinitionSchema,
  exportCapabilityValues,
  normalizedPlatformDisplayMetadataSchema,
  platformExportProfileSchema,
  playerAccessibilityMetadataSchema,
  playerDisplayMetadataSchema,
  templateCompatibilityRequirementsSchema,
  templateDownloadRequestSchema,
} from '../shared/project-schema/platform-export-contracts';
import {
  shaderMaterialProjectWireSchema,
  shaderSourceProgramsSchema,
} from '../shared/project-schema/shader-material-project';
import { PROJECT_TEXT_SOURCE_LIMITS } from '../shared/project-text-sources';
import { userExportConfigSchema } from '../shared/project-schema/platform-export-contracts';
import { novelTeaUserPreferencesSchema } from '../shared/user-config';
import { completeDesktopProjectImportRequestSchema } from '../shared/project-import-handoff';
import { TERMINAL_LIMITS } from '../shared/terminal';
import { REPAIR_HARNESSES, validRepairModelId } from '../shared/repair-harness';
import { shaderVariantSchema } from '../shared/shader-variants';
import {
  opaqueVideoPreparationRequestSchema,
  videoSourceTimingRequestSchema,
} from '../shared/prepared-media';
import type { ToolingActivityRecord } from '../shared/tooling-activity';

const PACKAGED_EDITOR_DOCUMENT = 'noveltea-editor://app/index.html';
const MAX_DIALOG_TITLE_LENGTH = 512;
const MAX_DIALOG_PATH_LENGTH = 32_768;
const MAX_EXTERNAL_URL_LENGTH = 2_048;
const MAX_PROJECT_SESSION_ID_LENGTH = 256;
const MAX_PROJECT_NAME_LENGTH = 512;
const MAX_TEXT_SOURCE_READ_KEY_LENGTH = 1_024;
const MAX_PROJECT_PATH_LENGTH = 32_768;
const MAX_ASSET_OPERATION_PATHS = 10_000;
const MAX_SAVE_SOURCE_PATHS = 10_000;
const MAX_SAVE_UNITS = 10_000;
const MAX_SAVE_LABEL_LENGTH = 1_024;
const MAX_SOURCE_RESTORATION_CHARACTERS = 64 * 1024 * 1024;
const MAX_PLAYBACK_TEST_ID_LENGTH = 1_024;
const MAX_PLAYBACK_STEPS = 100_000;
const MAX_SHADER_VARIANTS = 256;
const MAX_SHADER_VARIANT_LENGTH = 256;
const MAX_EXPORT_IDENTIFIER_LENGTH = 512;
const MAX_EXPORT_COLLECTION_ENTRIES = 10_000;
const MAX_EXPORT_ARGUMENTS = 1_024;
const MAX_EXPORT_ARGUMENT_LENGTH = 32_768;
export interface EditorFrame {
  detached: boolean;
  url: string;
}

export interface EditorWebContents {
  mainFrame: EditorFrame;
  isDestroyed(): boolean;
}

export interface EditorWindow {
  webContents: EditorWebContents;
  isDestroyed(): boolean;
}

export interface EditorIpcEvent {
  sender: EditorWebContents;
  senderFrame: EditorFrame | null;
}

export interface EditorIpcMain {
  handle(
    channel: string,
    handler: (event: EditorIpcEvent, ...arguments_: unknown[]) => unknown,
  ): void;
}

interface EditorOrigin {
  protocol: string;
  hostname: string;
  port: string;
}

export interface EditorDocumentPolicy {
  documentUrl: string;
  origin: EditorOrigin;
}

export interface EditorNavigationPolicyTarget {
  onWillNavigate(listener: (event: EditorNavigationEvent) => void): void;
  onWillRedirect(listener: (event: EditorNavigationEvent) => void): void;
  setWindowOpenHandler(handler: () => { action: 'deny' }): void;
}

interface EditorNavigationEvent {
  isMainFrame: boolean;
  url: string;
  preventDefault(): void;
}

function parseEditorUrl(value: string): URL | null {
  try {
    return new URL(value);
  } catch {
    return null;
  }
}

function editorOrigin(url: URL): EditorOrigin {
  return {
    protocol: url.protocol,
    hostname: url.hostname,
    port: url.port,
  };
}

function hasEditorOrigin(value: string, expected: EditorOrigin): boolean {
  const url = parseEditorUrl(value);
  return (
    !!url &&
    url.username === '' &&
    url.password === '' &&
    url.protocol === expected.protocol &&
    url.hostname === expected.hostname &&
    url.port === expected.port
  );
}

function isLoopbackHostname(hostname: string): boolean {
  const unbracketed = hostname.startsWith('[') ? hostname.slice(1, -1) : hostname;
  if (unbracketed === 'localhost' || unbracketed === '::1') return true;
  const octets = unbracketed.split('.');
  return (
    octets.length === 4 &&
    octets.every((octet) => /^\d+$/.test(octet) && Number(octet) <= 255) &&
    Number(octets[0]) === 127
  );
}

function isTrustedEditorEvent(
  event: EditorIpcEvent,
  owner: EditorWindow | null,
  documentPolicy: EditorDocumentPolicy,
): boolean {
  try {
    if (!owner || owner.isDestroyed() || owner.webContents.isDestroyed()) return false;
    if (event.sender !== owner.webContents) return false;
    if (!event.senderFrame || event.senderFrame !== owner.webContents.mainFrame) return false;
    if (event.senderFrame.detached) return false;
    return hasEditorOrigin(event.senderFrame.url, documentPolicy.origin);
  } catch {
    return false;
  }
}

export function createEditorDocumentPolicy(developmentUrl?: string): EditorDocumentPolicy {
  const configuredUrl = developmentUrl ?? PACKAGED_EDITOR_DOCUMENT;
  const url = parseEditorUrl(configuredUrl);
  if (!url) throw new Error('Invalid configured editor document URL');
  if (developmentUrl && (url.protocol !== 'http:' || !isLoopbackHostname(url.hostname))) {
    throw new Error('Invalid configured editor development URL');
  }
  if (url.username || url.password || !url.hostname) {
    throw new Error('Invalid configured editor document URL');
  }
  return { documentUrl: url.href, origin: editorOrigin(url) };
}

let ipcInvocationSequence = 0;

export function createGuardedIpcRegistrar(options: {
  ipcMain: EditorIpcMain;
  getOwner(): EditorWindow | null;
  documentPolicy: EditorDocumentPolicy;
  onInvocation?: (record: ToolingActivityRecord) => void;
  beforeInvocation?: (channel: string) => void;
}) {
  return {
    handle<Arguments extends unknown[], Result>(
      channel: string,
      parseArguments: (arguments_: unknown[]) => Arguments,
      handler: (...arguments_: Arguments) => Result,
    ) {
      options.ipcMain.handle(channel, async (event, ...rawArguments) => {
        if (!isTrustedEditorEvent(event, options.getOwner(), options.documentPolicy)) {
          throw new EditorIpcBoundaryError(EDITOR_IPC_FAILURE.UNTRUSTED_SENDER);
        }

        let parsedArguments: Arguments;
        try {
          parsedArguments = parseArguments(rawArguments);
        } catch {
          throw new EditorIpcBoundaryError(EDITOR_IPC_FAILURE.INVALID_REQUEST);
        }
        const id = `ipc-${++ipcInvocationSequence}`;
        const startedAt = Date.now();
        try {
          options.beforeInvocation?.(channel);
          const result = await handler(...parsedArguments);
          options.onInvocation?.({
            id,
            layer: 'ipc',
            operation: channel,
            status: 'success',
            startedAt,
            durationMs: Math.max(0, Date.now() - startedAt),
            detail: parsedArguments.length > 0 ? `arguments=${parsedArguments.length}` : undefined,
          });
          return result;
        } catch (error) {
          options.onInvocation?.({
            id,
            layer: 'ipc',
            operation: channel,
            status: 'error',
            startedAt,
            durationMs: Math.max(0, Date.now() - startedAt),
            detail: error instanceof Error ? error.message : String(error),
          });
          throw error;
        }
      });
    },
  };
}

export function installEditorNavigationPolicy(
  target: EditorNavigationPolicyTarget,
  documentPolicy: EditorDocumentPolicy,
) {
  const preventUnexpectedDocument = (event: EditorNavigationEvent) => {
    if (!event.isMainFrame) return;
    const targetUrl = parseEditorUrl(event.url);
    if (!targetUrl || targetUrl.href !== documentPolicy.documentUrl) event.preventDefault();
  };
  target.onWillNavigate(preventUnexpectedDocument);
  target.onWillRedirect(preventUnexpectedDocument);
  target.setWindowOpenHandler(() => ({ action: 'deny' }));
}

export const selectDirectoryArgumentsSchema = z.tuple([
  z
    .object({
      title: z.string().min(1).max(MAX_DIALOG_TITLE_LENGTH).optional(),
      defaultPath: z.string().min(1).max(MAX_DIALOG_PATH_LENGTH).nullable().optional(),
    })
    .strict(),
]);
export const validateDirectoryArgumentsSchema = z.tuple([
  z.string().min(1).max(MAX_DIALOG_PATH_LENGTH),
]);

export const noArgumentsSchema = z.tuple([]);
export const saveUserExportConfigArgumentsSchema = z.tuple([userExportConfigSchema]);
export const saveUserPreferencesArgumentsSchema = z.tuple([novelTeaUserPreferencesSchema]);

export const selectPackageOutputPathArgumentsSchema = z.tuple([
  z.string().min(1).max(MAX_DIALOG_PATH_LENGTH).nullable(),
]);

export const showItemInFolderArgumentsSchema = z.tuple([
  z.string().min(1).max(MAX_DIALOG_PATH_LENGTH),
]);

export const openExternalArgumentsSchema = z.tuple([
  z
    .string()
    .min(1)
    .max(MAX_EXTERNAL_URL_LENGTH)
    .refine((value) => {
      if (value !== value.trim() || !/^https?:\/\//u.test(value)) return false;
      const url = parseEditorUrl(value);
      return !!url && (url.protocol === 'http:' || url.protocol === 'https:') && !!url.hostname;
    }),
]);

export const setNativeWindowFrameArgumentsSchema = z.tuple([z.boolean()]);

export const openProjectArgumentsSchema = z.tuple([
  z.union([
    z.string().min(1).max(MAX_PROJECT_PATH_LENGTH),
    z
      .object({
        repairCandidateId: z.string().uuid(),
        readyRevision: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
      })
      .strict(),
  ]),
]);

const repairCandidateIdSchema = z.string().uuid();
export const readRepairCandidateArgumentsSchema = z.tuple([repairCandidateIdSchema]);
export const observeRepairCandidateArgumentsSchema = readRepairCandidateArgumentsSchema;
export const closeRepairCandidateArgumentsSchema = readRepairCandidateArgumentsSchema;
export const saveRepairCandidateArgumentsSchema = z.tuple([
  repairCandidateIdSchema,
  z.union([z.literal('absent'), z.string().regex(/^sha256:[0-9a-f]{64}$/u)]),
  z.string().max(4 * 1024 * 1024),
]);

export const completeProjectImportArgumentsSchema = z.tuple([
  completeDesktopProjectImportRequestSchema,
]);

export const createProjectArgumentsSchema = z.tuple([
  z
    .object({
      projectName: z.string().min(1).max(MAX_PROJECT_NAME_LENGTH),
      projectDirectory: z.string().min(1).max(MAX_PROJECT_PATH_LENGTH),
    })
    .strict(),
]);

export const listProjectSourceFilesArgumentsSchema = z.tuple([
  z
    .object({
      projectSessionId: z.string().min(1).max(MAX_PROJECT_SESSION_ID_LENGTH),
    })
    .strict(),
]);

const sourcePathSchema = z.string().min(1).max(MAX_PROJECT_PATH_LENGTH);
const attachmentPathSchema = z.string().min(1).max(2048).refine(isSafeProjectAttachmentPath);
const xxh3DigestSchema = z.custom<`xxh3-128:${string}`>(
  (value) => typeof value === 'string' && /^xxh3-128:[0-9a-f]{32}$/u.test(value),
);
const sourceDigestSchema = xxh3DigestSchema;
const sourceRevisionSchema = z.union([sourceDigestSchema, z.literal('absent')]);

export const projectSourceUsagesArgumentsSchema = z.tuple([
  z
    .object({
      projectSessionId: z.string().min(1).max(MAX_PROJECT_SESSION_ID_LENGTH),
      path: sourcePathSchema,
    })
    .strict(),
]);

export const mutateProjectSourcesArgumentsSchema = z.tuple([
  z
    .object({
      projectSessionId: z.string().min(1).max(MAX_PROJECT_SESSION_ID_LENGTH),
      operation: z.discriminatedUnion('kind', [
        z
          .object({
            kind: z.literal('move-attachment'),
            fromPath: attachmentPathSchema,
            toPath: attachmentPathSchema,
          })
          .strict(),
        z
          .object({
            kind: z.literal('create-file'),
            path: sourcePathSchema,
            fileKind: z.enum(['lua', 'shader']),
          })
          .strict(),
        z.object({ kind: z.literal('create-folder'), path: sourcePathSchema }).strict(),
        z
          .object({
            kind: z.literal('material-shader-copy'),
            materialId: z.string().min(1).max(256),
            stage: z.enum(['vertex', 'fragment', 'varying']),
            sourceIdentity: sourcePathSchema,
          })
          .strict(),
        z
          .object({ kind: z.literal('move'), fromPath: sourcePathSchema, toPath: sourcePathSchema })
          .strict(),
        z.object({ kind: z.literal('delete'), path: sourcePathSchema }).strict(),
      ]),
      expectedRevisions: z.record(sourcePathSchema, sourceRevisionSchema).optional(),
    })
    .strict(),
]);

export const writeProjectSourceArgumentsSchema = z.tuple([
  z
    .object({
      projectSessionId: z.string().min(1).max(MAX_PROJECT_SESSION_ID_LENGTH),
      sourceId: sourcePathSchema,
      expectedRevision: sourceRevisionSchema,
      text: z.string().max(PROJECT_TEXT_SOURCE_LIMITS.maxSourceBytes),
    })
    .strict(),
]);

export const readProjectTextSourcesArgumentsSchema = z.tuple([
  z
    .object({
      projectSessionId: z.string().min(1).max(MAX_PROJECT_SESSION_ID_LENGTH),
      entries: z
        .array(
          z
            .object({
              readKey: z.string().min(1).max(MAX_TEXT_SOURCE_READ_KEY_LENGTH),
              projectRelativePath: z.string().min(1).max(MAX_PROJECT_PATH_LENGTH),
              expectedContentHash: sourceDigestSchema.nullable(),
            })
            .strict(),
        )
        .max(PROJECT_TEXT_SOURCE_LIMITS.maxEntries),
    })
    .strict(),
]);

export const readEngineShaderSourceArgumentsSchema = z.tuple([
  z
    .string()
    .regex(/^engine:\/[A-Za-z0-9_.-]+\.sc$/u)
    .max(MAX_PROJECT_PATH_LENGTH),
]);

const projectSessionIdSchema = z.string().uuid().max(MAX_PROJECT_SESSION_ID_LENGTH);
const projectRelativePathSchema = z
  .string()
  .min(1)
  .max(MAX_PROJECT_PATH_LENGTH)
  .refine(isSafeProjectAssetPath);

export const importAssetsArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z
    .object({
      allowMultiple: z.boolean().optional(),
      animation: z
        .object({ frameDurationMs: z.number().int().positive().max(3_600_000) })
        .strict()
        .optional(),
    })
    .strict(),
]);

export const reimportAssetArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  projectRelativePathSchema,
]);

export const auditProjectAssetsArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  // The renderer may still send a display projection for API compatibility;
  // only the main-owned native session supplies authoritative Project data.
  z.unknown(),
]);

export const projectAssetPathsArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.array(projectRelativePathSchema).max(MAX_ASSET_OPERATION_PATHS),
]);

export const organizeUntrackedProjectAssetArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.unknown(),
  projectRelativePathSchema,
  z.enum(['support', 'correct-folder']),
]);

export const listProjectAttachmentFilesArgumentsSchema = z.tuple([projectSessionIdSchema]);
export const importProjectAttachmentFilesArgumentsSchema = z.tuple([
  z
    .object({
      projectSessionId: projectSessionIdSchema,
      purpose: z.enum(assetAttachmentPurposeValues),
      destinationDirectory: attachmentPathSchema.optional(),
    })
    .strict(),
]);
export const inspectProjectAttachmentFileArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  attachmentPathSchema,
]);
export const openProjectAttachmentFileArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  attachmentPathSchema,
  z.enum(['open', 'reveal']),
]);

export const restoreProjectAssetFilesArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z
    .array(
      z
        .object({
          projectRelativePath: projectRelativePathSchema,
          trashRelativePath: projectRelativePathSchema,
        })
        .strict(),
    )
    .max(MAX_ASSET_OPERATION_PATHS),
]);

const scriptSourcePathsSchema = z
  .record(z.string().min(1).max(512), projectRelativePathSchema)
  .refine((value) => Object.keys(value).length <= MAX_SAVE_SOURCE_PATHS);
const mutationPathSchema = z.string().min(1).max(MAX_PROJECT_PATH_LENGTH).startsWith('/');
const projectMutationPathValueSchema = z.union([
  z.object({ exists: z.literal(false) }).strict(),
  z.object({ exists: z.literal(true), value: z.json() }).strict(),
]);
const recoveryFileOwnershipHintsSchema = z
  .record(
    z.string().min(1).max(1_024),
    z.array(projectRelativePathSchema).max(MAX_SAVE_SOURCE_PATHS),
  )
  .refine((value) => Object.keys(value).length <= MAX_SAVE_UNITS);
const projectContentSaveRequestSchema = z
  .object({
    saveUnitIds: z.array(z.string().min(1).max(1_024)).max(MAX_SAVE_UNITS),
    affectedPaths: z.array(mutationPathSchema).max(MAX_SAVE_UNITS),
    baseValueByPath: z.record(mutationPathSchema, projectMutationPathValueSchema),
    localValueByPath: z.record(mutationPathSchema, projectMutationPathValueSchema),
    operationLabel: z.string().min(1).max(MAX_SAVE_LABEL_LENGTH),
    commentConfirmation: z
      .object({
        token: z.string().regex(/^[a-f0-9]{64}$/u),
        decision: z.enum(['keep', 'remove', 'delete']),
      })
      .strict()
      .optional(),
    recoveryFileOwnershipHints: recoveryFileOwnershipHintsSchema.optional(),
    sourceRestorations: z
      .record(projectRelativePathSchema, z.string().max(MAX_SOURCE_RESTORATION_CHARACTERS))
      .refine(
        (value) =>
          Object.keys(value).length <= MAX_SAVE_SOURCE_PATHS &&
          Object.values(value).reduce((total, text) => total + text.length, 0) <=
            MAX_SOURCE_RESTORATION_CHARACTERS,
      )
      .optional(),
    identityRemap: z
      .array(z.object({ fromPath: mutationPathSchema, toPath: mutationPathSchema }).strict())
      .max(MAX_SAVE_UNITS)
      .optional(),
    structural: z.boolean().optional(),
    assetTransition: z
      .union([
        z
          .object({
            kind: z.literal('trash'),
            projectRelativePaths: z.array(projectRelativePathSchema).max(MAX_ASSET_OPERATION_PATHS),
          })
          .strict(),
        z
          .object({
            kind: z.literal('restore'),
            moves: z
              .array(
                z
                  .object({
                    projectRelativePath: projectRelativePathSchema,
                    trashRelativePath: projectRelativePathSchema,
                  })
                  .strict(),
              )
              .max(MAX_ASSET_OPERATION_PATHS),
          })
          .strict(),
      ])
      .optional(),
  })
  .strict();

export const saveProjectContentArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  projectContentSaveRequestSchema,
  editorProjectStateSchema,
]);
export const saveProjectEditorMetadataArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  editorProjectStateSchema,
  recoveryFileOwnershipHintsSchema,
]);
export const saveProjectCopyAsArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  // Only editor-local state is extracted by Save Copy; Project files are
  // copied from verified native saved sources, never serialized from here.
  z.unknown(),
  z.array(projectRelativePathSchema).max(MAX_ASSET_OPERATION_PATHS),
  scriptSourcePathsSchema,
]);
export const projectSessionArgumentsSchema = z.tuple([projectSessionIdSchema]);

/** Native cutover command IPC: edits are JSON-only, bounded and required to
 * carry the working revision that the renderer based its command intent on.
 * The worker still independently checks every pointer, owner and revision. */
const nativeProjectPointerSchema = z
  .string()
  .min(2)
  .max(2048)
  .startsWith('/')
  .refine(
    (value) =>
      value
        .slice(1)
        .split('/')
        .every((segment) => /^(?:[^~]|~0|~1)*$/u.test(segment)),
    'Native Project mutation paths must be canonical JSON Pointers.',
  );
const nativeProjectPatchSchema = z.discriminatedUnion('op', [
  z.object({ op: z.literal('add'), path: nativeProjectPointerSchema, value: z.json() }).strict(),
  z
    .object({ op: z.literal('replace'), path: nativeProjectPointerSchema, value: z.json() })
    .strict(),
  z.object({ op: z.literal('remove'), path: nativeProjectPointerSchema }).strict(),
]);
export const nativeProjectPatchArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z.array(nativeProjectPatchSchema).min(1).max(2100),
  z
    .record(
      z.string().regex(/^layouts\/[a-z][a-z0-9-]*$/u),
      z.string().regex(/^layouts\/[a-z][a-z0-9-]*$/u),
    )
    .optional(),
]);
/** Scoped native authoring Save; no renderer-supplied root or disk content. */
export const nativeProjectSaveUnitArgumentsSchema = z
  .tuple([
    projectSessionIdSchema,
    z.number().int().nonnegative(),
    z.union([
      z
        .string()
        .min(3)
        .max(256)
        .regex(/^[a-z][a-z0-9-]*(?::[a-z][a-z0-9-]*){1,2}$/u),
      z
        .array(
          z
            .string()
            .min(3)
            .max(256)
            .regex(/^[a-z][a-z0-9-]*(?::[a-z][a-z0-9-]*){1,2}$/u),
        )
        .max(128),
    ]),
    z
      .object({
        keepMine: z.boolean().optional(),
        comments: z.enum(['keep', 'remove', 'cancel', 'perEdit']).optional(),
        saveMode: z.enum(['journaled', 'explicit-single-file']).optional(),
        structuralPathsByOwner: z
          .record(
            z
              .string()
              .regex(
                /^(?:project|editor|traits|i18n\/(?:[a-z][a-z0-9-]*|(?:locales|assets)\/[a-zA-Z0-9-]+)\.yaml|[a-z]+\/[a-z][a-z0-9-]*)$/u,
              ),
            z.array(z.string().startsWith('/').max(512)).min(1).max(128),
          )
          .refine((owners) => Object.keys(owners).length <= 2100, 'Too many native Save owners.')
          .optional(),
        assetTransition: z
          .discriminatedUnion('kind', [
            z
              .object({
                kind: z.literal('publish'),
                projectRelativePaths: z
                  .array(
                    projectRelativePathSchema.refine(
                      (value) => value.startsWith('assets/') && isSafeProjectAssetPath(value),
                    ),
                  )
                  .min(1)
                  .max(2000),
              })
              .strict(),
            z
              .object({
                kind: z.literal('trash'),
                projectRelativePaths: z
                  .array(
                    projectRelativePathSchema.refine(
                      (value) => value.startsWith('assets/') && isSafeProjectAssetPath(value),
                    ),
                  )
                  .min(1)
                  .max(2000),
              })
              .strict(),
            z
              .object({
                kind: z.literal('restore'),
                moves: z
                  .array(
                    z
                      .object({
                        projectRelativePath: projectRelativePathSchema.refine(
                          (value) => value.startsWith('assets/') && isSafeProjectAssetPath(value),
                        ),
                        trashRelativePath: projectRelativePathSchema,
                      })
                      .strict()
                      .refine((move) => {
                        const prefix = '.noveltea/trash/assets/';
                        const suffix = `/${move.projectRelativePath}`;
                        if (
                          !move.trashRelativePath.startsWith(prefix) ||
                          !move.trashRelativePath.endsWith(suffix)
                        )
                          return false;
                        const id = move.trashRelativePath.slice(prefix.length, -suffix.length);
                        return id.length > 0 && !id.includes('/');
                      }),
                  )
                  .min(1)
                  .max(2000),
              })
              .strict(),
          ])
          .optional(),
        textPaths: z
          .array(
            projectRelativePathSchema.refine(
              (value) =>
                /^(?:scripts|assets)\/(?:[a-zA-Z0-9_.-]+\/)*[a-zA-Z0-9_.-]+\.(?:lua|rml|rcss)$/u.test(
                  value,
                ) || /^records\/layouts\/[a-z][a-z0-9-]*\/layout\.(?:lua|rml|rcss)$/u.test(value),
              'Native mixed Save must target an admitted Lua/RML/RCSS source.',
            ),
          )
          .min(1)
          .max(128)
          .optional(),
        textContents: z
          .record(
            z.string(),
            z.string().refine((value) => utf8ByteLength(value) <= 4 * 1024 * 1024),
          )
          .optional(),
      })
      .strict(),
  ])
  .refine(
    ([, , owners, options]) =>
      typeof owners === 'string' ||
      owners.length > 0 ||
      Boolean(options.textPaths?.length) ||
      Boolean(options.structuralPathsByOwner && Object.keys(options.structuralPathsByOwner).length),
    'Native Save must include a logical Save unit or staged text source.',
  )
  .refine(
    ([, , owners, options]) =>
      !options.structuralPathsByOwner ||
      (Array.isArray(owners) && owners.length === 0 && !options.textPaths),
    'Structural native Save uses an exclusive explicit owner selection.',
  )
  .refine(([, , , options]) => {
    if (!options.textPaths?.length) return !options.textContents;
    if (!options.textContents) return false;
    const paths = Object.keys(options.textContents);
    return (
      paths.length === options.textPaths.length &&
      paths.every((path) => options.textPaths!.includes(path)) &&
      paths.reduce((count, path) => count + utf8ByteLength(options.textContents![path]!), 0) <=
        16 * 1024 * 1024
    );
  }, 'Native mixed Save requires matching bounded staged source contents');
const nativeProjectTextArguments = [
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  projectRelativePathSchema.refine(
    (value) => nativeTextReconciliationOwner(value) !== null,
    'Native text Save must target an admitted Lua/RML/RCSS/shader source.',
  ),
  sourceRevisionSchema,
  z.string().refine((value) => utf8ByteLength(value) <= 4 * 1024 * 1024),
] as const;
export const nativeProjectStageTextArgumentsSchema = z.tuple(nativeProjectTextArguments);
export const nativeProjectSaveTextArgumentsSchema = z.tuple([
  ...nativeProjectTextArguments,
  z.boolean().default(false), // explicit Keep Mine, never inferred from ordinary Save
]);
export const nativeProjectValidateArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
]);
export const nativeProjectSemanticGraphArgumentsSchema = z
  .tuple([
    projectSessionIdSchema,
    z.number().int().nonnegative(),
    z.number().int().nonnegative().optional(),
  ])
  .transform(([session, revision, known]): [string, number, number | undefined] => [
    session,
    revision,
    known,
  ]);
export const nativeProjectFullValidateArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z.boolean(),
  z.number().int().nonnegative().optional(),
  z.string().min(1).max(64).optional(),
  z.boolean().optional(),
]);
export const nativeProjectReconcileArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z.union([
    z.literal('project'),
    z.literal('editor'),
    z.literal('traits'),
    z.literal('typography'),
    z
      .string()
      .refine(
        (owner) =>
          owner.startsWith('source:') &&
          projectRelativePathSchema.safeParse(owner.slice(7)).success &&
          nativeTextReconciliationOwner(owner.slice(7)) === owner,
      ),
    z.enum([
      'i18n/project.yaml',
      'i18n/messages.yaml',
      'i18n/usage-notes.yaml',
      'i18n/tracking.yaml',
      'i18n/orphans.yaml',
    ]),
    z
      .string()
      .max(128)
      .regex(/^i18n\/(?:locales|assets)\/[a-z][a-zA-Z0-9-]*\.yaml$/u),
    z
      .string()
      .max(128)
      .regex(
        new RegExp(`^(?:${[...authoringCollectionKeys, 'i18n'].join('|')})/[a-z][a-z0-9-]*$`, 'u'),
      ),
  ]),
]);
export const nativeProjectWorkingSourceImportArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
]);
export const nativeProjectUseDiskUnitArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z
    .string()
    .min(3)
    .max(256)
    .regex(/^[a-z][a-z0-9-]*(?::[a-z][a-z0-9-]*){1,2}$/u),
  z.enum(['conflicts', 'discard']).optional(),
]);
export const nativeProjectPrepareFocusedWorkingArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative().safe(),
  nativeFocusedWorkingRequestSchema,
  shaderVariantSchema,
]);
export const nativeProjectPlanModelStageImportArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative().safe(),
  modelStageImportRequestSchema,
]);
export const nativeProjectExtractModelTextureArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative().safe(),
  modelTextureExtractionRequestSchema,
]);
export const nativeProjectDiscardModelTextureArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.string().refine(isSafeProjectAssetPath),
]);
export const nativeProjectInspectModelAssetArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative().safe(),
  entityIdSchema.max(256),
]);
export const nativeProjectPrepareRuntimeArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  shaderVariantSchema,
  z.string().max(128).nullable(),
]);
export const nativeProjectRunTestArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z
    .string()
    .min(1)
    .max(MAX_PLAYBACK_TEST_ID_LENGTH)
    .regex(/^[a-z][a-z0-9-]*$/u),
]);
export const nativeProjectRunSuiteArgumentsSchema = nativeProjectValidateArgumentsSchema;
export const nativeProjectPrepareExportArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z.enum(['runtime', 'platform']),
  z.union([z.string().min(1).max(MAX_EXPORT_IDENTIFIER_LENGTH), z.undefined()]),
]);
export const nativeProjectExportPackageArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.number().int().nonnegative(),
  z.string().min(1).max(MAX_EXPORT_ARGUMENT_LENGTH),
]);
export const projectAssetIdentityArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.string().min(1).max(512),
]);
export const projectAudioWaveformBytesArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.string().min(1).max(512),
  z.string().regex(/^sha256:[0-9a-f]{64}$/),
  z.number().int().min(8000).max(192000),
]);
export const imageThumbnailArgumentsSchema = z.tuple([imageThumbnailRequestSchema]);
export const imageThumbnailPrewarmArgumentsSchema = z.tuple([imageThumbnailPrewarmRequestSchema]);
export const cancelImageThumbnailPrewarmArgumentsSchema = z.tuple([
  cancelImageThumbnailPrewarmRequestSchema,
]);

const terminalSessionIdSchema = z.string().uuid().max(TERMINAL_LIMITS.sessionIdLength);
export const terminalSessionArgumentsSchema = z.tuple([terminalSessionIdSchema]);
export const terminalRepairHarnessArgumentsSchema = z.tuple([z.enum(REPAIR_HARNESSES)]);
export const terminalRepairModelCatalogArgumentsSchema = z.tuple([
  z.enum(REPAIR_HARNESSES),
  z.boolean().optional(),
]);
export const repairHarnessLaunchArgumentsSchema = z.tuple([
  z
    .object({
      kind: z.enum(['active', 'candidate']),
      id: z.string().min(1).max(128),
      candidateRevision: z
        .union([z.literal('absent'), z.string().regex(/^sha256:[0-9a-f]{64}$/u)])
        .optional(),
      harness: z.enum(REPAIR_HARNESSES),
      intent: z.enum(['fix', 'explain']).optional(),
      model: z.string().refine(validRepairModelId).optional(),
      prompt: z
        .string()
        .min(1)
        .refine((value) => utf8ByteLength(value) <= 128 * 1024 && !value.includes('\0')),
      authorizeWeak: z.boolean(),
      authorizeOlder: z.boolean(),
      authorizeNewer: z.boolean(),
    })
    .strict(),
]);
export const terminalCloseArgumentsSchema = z.tuple([
  z.object({ sessionId: terminalSessionIdSchema, force: z.boolean() }).strict(),
]);
export const terminalWriteArgumentsSchema = z.tuple([
  terminalSessionIdSchema,
  z.string().refine((value) => utf8ByteLength(value) <= TERMINAL_LIMITS.writeBytes),
]);
export const terminalResizeArgumentsSchema = z.tuple([
  z
    .object({
      sessionId: terminalSessionIdSchema,
      columns: z.number().int().min(1).max(TERMINAL_LIMITS.columns),
      rows: z.number().int().min(1).max(TERMINAL_LIMITS.rows),
    })
    .strict(),
]);
export const terminalNotificationArgumentsSchema = z.tuple([
  z
    .object({
      sessionId: terminalSessionIdSchema,
      kind: z.enum(['command-completed', 'bell']),
    })
    .strict(),
]);

const playbackSubjectSchema = z.discriminatedUnion('kind', [
  z
    .object({
      kind: z.literal('character'),
      id: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
    })
    .strict(),
  z
    .object({
      kind: z.literal('interactable'),
      id: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
    })
    .strict(),
  z
    .object({
      kind: z.literal('feature'),
      ownerKind: z.enum(['room', 'interactable']),
      ownerId: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
      featureId: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
    })
    .strict(),
]);
const playbackInputSchema = z.discriminatedUnion('type', [
  z
    .object({
      type: z.literal('advance-time'),
      microseconds: z.number().int().nonnegative().max(Number.MAX_SAFE_INTEGER),
    })
    .strict(),
  z.object({ type: z.literal('continue') }).strict(),
  z
    .object({
      type: z.literal('select-subjects'),
      subjects: z.array(playbackSubjectSchema).max(10_000),
    })
    .strict(),
  z.object({ type: z.literal('clear-selection') }).strict(),
  z
    .object({
      type: z.literal('invoke-interaction'),
      verb: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
      bindings: z
        .array(
          z
            .object({
              slotId: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
              subject: playbackSubjectSchema,
            })
            .strict(),
        )
        .max(64),
    })
    .strict(),
  z
    .object({
      type: z.literal('load'),
      slot: z.discriminatedUnion('kind', [
        z.object({ kind: z.literal('autosave') }).strict(),
        z
          .object({
            kind: z.literal('manual'),
            number: z.number().int().nonnegative().max(0xffff_ffff),
          })
          .strict(),
      ]),
    })
    .strict(),
]);
const playbackSpecSchema = z
  .object({
    schema: z.literal('noveltea.editor.playback'),
    version: z.literal(1),
    id: z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
    steps: z
      .array(
        z.object({ index: z.number().int().nonnegative(), input: playbackInputSchema }).strict(),
      )
      .max(MAX_PLAYBACK_STEPS),
  })
  .strict();

export const validateProjectArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.unknown(),
  z.enum(['disk-authoritative', 'session-local']),
]);
export const listPlaybackTestsArgumentsSchema = z.tuple([z.unknown()]);
const runtimeRecoveryFingerprintSchema = z.record(
  z.string().min(1).max(MAX_SAVE_LABEL_LENGTH),
  z.record(z.string().min(1).max(MAX_PROJECT_PATH_LENGTH), editorPendingRawInputSchema),
);
export const prepareEditorRuntimeArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.unknown(),
  runtimeRecoveryFingerprintSchema,
  shaderVariantSchema,
]);
export const runPlaybackTestArgumentsSchema = z.tuple([
  projectSessionIdSchema.nullable(),
  z.unknown(),
  z.string().min(1).max(MAX_PLAYBACK_TEST_ID_LENGTH),
  runtimeRecoveryFingerprintSchema.default({}),
]);
export const runPlaybackSuiteArgumentsSchema = z.tuple([
  projectSessionIdSchema.nullable(),
  z.unknown(),
  runtimeRecoveryFingerprintSchema.default({}),
]);
export const runPlaybackSpecArgumentsSchema = z.tuple([
  compiledProjectWireSchema,
  playbackSpecSchema,
]);
export const runUiPlaybackSpecArgumentsSchema = z.tuple([
  projectSessionIdSchema.nullable(),
  compiledProjectWireSchema,
  playbackSpecSchema,
  shaderMaterialProjectWireSchema.nullable(),
]);
export const previewSessionArgumentsSchema = z.tuple([projectSessionIdSchema]);
export const builtinPreviewSessionArgumentsSchema = z.tuple([z.literal('viewport-demo')]);
export const previewExportedPackageArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  z.string().min(1).max(MAX_PROJECT_PATH_LENGTH),
]);
const shaderSourceOverlayPathSchema = projectRelativePathSchema.refine((value) =>
  value.startsWith('shaders/'),
);
const shaderSourceOverlaysSchema = z
  .record(shaderSourceOverlayPathSchema, z.string().max(PROJECT_TEXT_SOURCE_LIMITS.maxSourceBytes))
  .refine((value) => Object.keys(value).length <= PROJECT_TEXT_SOURCE_LIMITS.maxEntries)
  .refine(
    (value) =>
      Object.values(value).reduce((bytes, text) => bytes + Buffer.byteLength(text, 'utf8'), 0) <=
      PROJECT_TEXT_SOURCE_LIMITS.maxAggregateBytes,
  );

export const compileShadersArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  shaderSourceProgramsSchema,
  z
    .object({
      forceRebuild: z.boolean().optional(),
      shaderVariants: z
        .array(z.string().min(1).max(MAX_SHADER_VARIANT_LENGTH))
        .max(MAX_SHADER_VARIANTS)
        .optional(),
      sourceOverlays: shaderSourceOverlaysSchema.optional(),
    })
    .strict(),
]);

export const probeVideoTimelineArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  videoSourceTimingRequestSchema.refine((request) => isSafeProjectAssetPath(request.sourcePath), {
    message: 'Video source path must be a safe project-relative Asset path.',
    path: ['sourcePath'],
  }),
]);

export const prepareOpaqueVideoArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  opaqueVideoPreparationRequestSchema.refine(
    (request) => isSafeProjectAssetPath(request.sourcePath),
    {
      message: 'Video source path must be a safe project-relative Asset path.',
      path: ['sourcePath'],
    },
  ),
]);

const boundedExportStringSchema = z.string().min(1).max(MAX_EXPORT_ARGUMENT_LENGTH);
const boundedExportIdentifierSchema = z.string().min(1).max(MAX_EXPORT_IDENTIFIER_LENGTH);
const boundedExportArgumentsSchema = z
  .array(z.string().max(MAX_EXPORT_ARGUMENT_LENGTH))
  .max(MAX_EXPORT_ARGUMENTS);

export const exportPackageArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  compiledProjectWireSchema,
  boundedExportStringSchema,
  preparedRuntimeArtifactSchema.shape.packageOptions,
]);

const platformStageRequestSchema = z
  .object({
    operationId: boundedExportIdentifierSchema,
    profile: platformExportProfileSchema,
    assetMemoryPolicies: z
      .array(assetMemoryPolicyDefinitionSchema)
      .max(MAX_EXPORT_COLLECTION_ENTRIES)
      .optional(),
    templateToken: boundedExportStringSchema,
    outputDirectory: boundedExportStringSchema,
    packagePath: boundedExportStringSchema,
    iconSourcePath: boundedExportStringSchema.optional(),
    systemAssetsRoot: boundedExportStringSchema.optional(),
    runtimePackageEvidence: z
      .object({
        sourceFingerprint: boundedExportIdentifierSchema,
        packageSha256: z.string().regex(/^[0-9a-f]{64}$/u),
      })
      .strict(),
    identity: z
      .object({
        displayName: boundedExportIdentifierSchema,
        shortName: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
        applicationId: boundedExportIdentifierSchema,
        saveNamespace: boundedExportIdentifierSchema,
        versionName: boundedExportIdentifierSchema,
        defaultLocale: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
        themeColor: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
        backgroundColor: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
        webManifestId: z.string().max(MAX_EXPORT_ARGUMENT_LENGTH).optional(),
        linuxDesktopId: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
        macosCategory: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
        macosMicrophoneUsageDescription: z.string().max(MAX_EXPORT_ARGUMENT_LENGTH).optional(),
        androidVersionCode: z.number().int().positive().optional(),
        androidAllowBackup: z.boolean().optional(),
        androidIsGame: z.boolean().optional(),
        localized: z
          .record(
            z.string().min(1).max(MAX_EXPORT_IDENTIFIER_LENGTH),
            z
              .object({
                displayName: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
                shortName: z.string().max(MAX_EXPORT_IDENTIFIER_LENGTH).optional(),
                description: z.string().max(MAX_EXPORT_ARGUMENT_LENGTH).optional(),
              })
              .strict(),
          )
          .optional(),
      })
      .strict(),
    display: normalizedPlatformDisplayMetadataSchema,
    runtimeDisplay: playerDisplayMetadataSchema,
    accessibility: playerAccessibilityMetadataSchema,
    capabilities: z
      .array(z.enum(exportCapabilityValues))
      .max(MAX_EXPORT_COLLECTION_ENTRIES)
      .optional(),
    playerRuntimeApiVersion: z.literal(PLAYER_RUNTIME_API_VERSION),
    host: z
      .object({
        platform: z.enum(['windows', 'linux', 'macos']),
        availableTools: z.array(boundedExportStringSchema).max(MAX_EXPORT_ARGUMENTS),
      })
      .strict()
      .optional(),
    windowsSigning: z
      .object({
        command: boundedExportStringSchema,
        args: boundedExportArgumentsSchema,
        verifyCommand: boundedExportStringSchema.optional(),
        verifyArgs: boundedExportArgumentsSchema.optional(),
      })
      .strict()
      .optional(),
    linuxAppImageTool: boundedExportStringSchema.optional(),
    macosSigning: z
      .object({
        identity: boundedExportStringSchema,
        entitlementsPath: boundedExportStringSchema.optional(),
      })
      .strict()
      .optional(),
    macosNotarization: z
      .object({ command: boundedExportStringSchema, args: boundedExportArgumentsSchema })
      .strict()
      .optional(),
    macosDmg: z
      .object({ command: boundedExportStringSchema, args: boundedExportArgumentsSchema })
      .strict()
      .optional(),
    androidToolchain: z
      .object({
        androidSdk: boundedExportStringSchema.optional(),
        androidNdk: boundedExportStringSchema.optional(),
        javaHome: boundedExportStringSchema.optional(),
        cmake: boundedExportStringSchema.optional(),
      })
      .strict()
      .optional(),
    androidSigning: z
      .object({
        keystorePath: boundedExportStringSchema,
        keyAlias: boundedExportIdentifierSchema,
        storePassword: z.string().max(MAX_EXPORT_ARGUMENT_LENGTH),
        keyPassword: z.string().max(MAX_EXPORT_ARGUMENT_LENGTH),
      })
      .strict()
      .optional(),
  })
  .strict();

export const stagePlatformExportArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  platformStageRequestSchema,
]);

const projectPlatformExportIpcRequestSchema = z
  .object({
    project: z.unknown(),
    profileId: boundedExportIdentifierSchema,
    outputDirectory: boundedExportStringSchema,
    operationId: boundedExportIdentifierSchema.optional(),
    templateToken: boundedExportStringSchema.optional(),
    checkOnly: z.boolean().optional(),
    force: z.boolean().optional(),
    allowUntrustedTemplate: z.boolean().optional(),
    allowIdentityChange: z.boolean().optional(),
    allowLocalizationWarnings: z.boolean().optional(),
    sign: z.boolean().optional(),
    preparedRuntimeArtifact: preparedRuntimeArtifactSchema.optional(),
    localState: z
      .object({
        androidSdk: boundedExportStringSchema.optional(),
        androidNdk: boundedExportStringSchema.optional(),
        javaHome: boundedExportStringSchema.optional(),
        cmake: boundedExportStringSchema.optional(),
        signing: z
          .object({
            windows: z
              .object({
                command: boundedExportStringSchema,
                args: boundedExportArgumentsSchema,
                verifyCommand: boundedExportStringSchema,
                verifyArgs: boundedExportArgumentsSchema,
              })
              .strict()
              .optional(),
            macos: z
              .object({
                identity: boundedExportStringSchema,
                entitlementsPath: boundedExportStringSchema.optional(),
                notarizationCommand: boundedExportStringSchema.optional(),
                notarizationArgs: boundedExportArgumentsSchema.optional(),
              })
              .strict()
              .optional(),
            android: z
              .object({
                keystorePath: boundedExportStringSchema,
                keyAlias: boundedExportIdentifierSchema,
                storePasswordReference: boundedExportIdentifierSchema,
                keyPasswordReference: boundedExportIdentifierSchema,
              })
              .strict()
              .optional(),
          })
          .strict()
          .optional(),
      })
      .strict()
      .optional(),
  })
  .strict();

export const exportProjectToPlatformArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  projectPlatformExportIpcRequestSchema,
]);
export const cancelPlatformExportArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  boundedExportIdentifierSchema,
]);

export const listPlayerTemplatesArgumentsSchema = z.tuple([
  z
    .object({
      platform: z.enum(['windows', 'linux', 'macos', 'web', 'android']).optional(),
      architecture: boundedExportIdentifierSchema.optional(),
      buildFlavor: z.enum(['debug', 'release']).optional(),
    })
    .strict(),
]);
export const inspectPlayerTemplateArgumentsSchema = z.tuple([
  boundedExportIdentifierSchema,
  boundedExportIdentifierSchema,
]);
export const installPlayerTemplateArgumentsSchema = z.tuple([
  z
    .object({
      archivePath: boundedExportStringSchema,
      force: z.boolean().optional(),
      archiveSha256: z
        .string()
        .regex(/^[0-9a-f]{64}$/u)
        .optional(),
      origin: z.string().max(MAX_EXPORT_ARGUMENT_LENGTH).optional(),
      officialProvenance: z
        .object({
          archiveSha256: z.string().regex(/^[0-9a-f]{64}$/u),
          descriptorSha256: z.string().regex(/^[0-9a-f]{64}$/u),
          source: boundedExportStringSchema,
        })
        .strict()
        .optional(),
    })
    .strict(),
]);
export const downloadPlayerTemplateArgumentsSchema = z.tuple([templateDownloadRequestSchema]);
export const removePlayerTemplateArgumentsSchema = inspectPlayerTemplateArgumentsSchema;
export const resolvePlayerTemplateArgumentsSchema = z.tuple([
  z.object({ requirements: templateCompatibilityRequirementsSchema }).strict(),
]);

const comfyUiSessionSchema = projectSessionIdSchema.nullable();
const comfyUiWorkflowKeySchema = z.custom<ComfyUiWorkflowKey>(
  (value) =>
    typeof value === 'string' &&
    value.length > 0 &&
    utf8ByteLength(value) <= COMFYUI_IPC_LIMITS.workflowIdBytes &&
    /^(?:built-in|user|project):[^\\/]+$/u.test(value),
);
const comfyUiGenerationControlsSchema = {
  clientJobId: comfyUiWorkflowIdSchema.optional(),
  negativePrompt: comfyUiPromptSchema.optional(),
  seed: z.number().int().nonnegative().max(Number.MAX_SAFE_INTEGER).optional(),
  steps: z.number().int().positive().max(10_000).optional(),
  cfg: z.number().finite().min(0).max(1_000).optional(),
} as const;

const comfyUiWorkflowManifestSchema = z.unknown().superRefine((value, context) => {
  try {
    const serialized = JSON.stringify(value);
    if (
      serialized === undefined ||
      utf8ByteLength(serialized) > COMFYUI_IPC_LIMITS.workflowManifestBytes
    ) {
      context.addIssue({ code: 'custom', message: 'ComfyUI workflow manifest exceeds its limit.' });
      return;
    }
    const definition = parseComfyUiWorkflowDefinition(value);
    if (utf8ByteLength(definition.id) > COMFYUI_IPC_LIMITS.workflowIdBytes) {
      context.addIssue({ code: 'custom', message: 'ComfyUI workflow id exceeds its limit.' });
    }
    if (utf8ByteLength(definition.label) > COMFYUI_IPC_LIMITS.workflowLabelBytes) {
      context.addIssue({ code: 'custom', message: 'ComfyUI workflow label exceeds its limit.' });
    }
  } catch {
    context.addIssue({ code: 'custom', message: 'ComfyUI workflow manifest is invalid.' });
  }
});

export const comfyUiConfigArgumentsSchema = z.tuple([comfyUiConfigSchema]);
export const comfyUiUserConfigArgumentsSchema = z.tuple([comfyUiSharedUserConfigSchema]);
export const comfyUiListWorkflowLibraryArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z
    .object({
      includeOverridden: z.boolean().optional(),
      serverIdentity: comfyUiServerUrlSchema.optional(),
      comfyUiVersion: comfyUiWorkflowIdSchema.optional(),
    })
    .strict(),
]);
export const comfyUiCopyWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z
    .object({
      workflowKey: comfyUiWorkflowKeySchema,
      targetSource: z.enum(['user', 'project']),
      replace: z.boolean().optional(),
    })
    .strict(),
]);
export const comfyUiDeleteWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z.object({ workflowKey: comfyUiWorkflowKeySchema }).strict(),
]);
export const comfyUiRenameWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z
    .object({
      workflowKey: comfyUiWorkflowKeySchema,
      label: comfyUiWorkflowLabelSchema,
    })
    .strict(),
]);
export const comfyUiImportWorkflowArgumentsSchema = z.tuple([
  z
    .object({
      workflowFileName: comfyUiWorkflowLabelSchema,
      manifestFileName: comfyUiWorkflowLabelSchema,
      workflowJsonText: z.string().max(COMFYUI_IPC_LIMITS.workflowJsonLength),
      manifest: comfyUiWorkflowManifestSchema,
      overwrite: z.boolean(),
      config: comfyUiConfigSchema.optional(),
    })
    .strict(),
]);
export const comfyUiRepairWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z
    .object({
      workflowKey: comfyUiWorkflowKeySchema,
      manifest: comfyUiWorkflowManifestSchema,
      overwrite: z.literal(true),
    })
    .strict(),
]);
export const comfyUiRevealWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  comfyUiWorkflowKeySchema,
]);
export const comfyUiVerifyWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z
    .object({
      config: comfyUiConfigSchema,
      workflowId: comfyUiWorkflowIdSchema.optional(),
      force: z.boolean().optional(),
    })
    .strict(),
]);
export const comfyUiAnalyzeWorkflowArgumentsSchema = z.tuple([
  comfyUiSessionSchema,
  z
    .object({
      workflowJsonText: z.string().max(COMFYUI_IPC_LIMITS.workflowJsonLength),
      config: comfyUiConfigSchema.optional(),
    })
    .strict(),
]);
export const comfyUiGenerateImageArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  comfyUiConfigSchema,
  z
    .object({
      workflowId: comfyUiWorkflowIdSchema.optional(),
      workflowKey: comfyUiWorkflowKeySchema.optional(),
      prompt: comfyUiPromptSchema,
      width: z.number().int().positive().max(16_384).optional(),
      height: z.number().int().positive().max(16_384).optional(),
      ...comfyUiGenerationControlsSchema,
    })
    .strict(),
]);
export const comfyUiEditImageArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  comfyUiConfigSchema,
  z
    .object({
      workflowId: comfyUiWorkflowIdSchema.optional(),
      workflowKey: comfyUiWorkflowKeySchema.optional(),
      sourceAssetId: comfyUiWorkflowIdSchema,
      prompt: comfyUiPromptSchema,
      ...comfyUiGenerationControlsSchema,
    })
    .strict(),
]);
export const comfyUiCancelJobArgumentsSchema = z.tuple([
  projectSessionIdSchema,
  comfyUiConfigSchema,
]);
