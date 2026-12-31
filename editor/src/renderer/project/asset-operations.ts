import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import type { ImportedAnimation, ImportedAssetMetadata } from '../../shared/asset-import';
import {
  assetDataFromImportMetadata,
  defaultAssetIdFromFilename,
  parseAssetData,
  validateAssetAlias,
  type ModelBinding,
} from '../../shared/project-schema/authoring-assets';
import {
  buildAssetAliasIndex,
  findAssetAliasUsages,
  findAssetRecordByAlias,
} from '../../shared/project-schema/authoring-asset-references';
import { findUsages, type ReferenceIndex } from '../../shared/project-schema/authoring-references';
import { type AuthoringProject } from '../../shared/project-schema/authoring-project';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import type { JsonPatchOperation } from './json-patch';
import { modelBindingPatch } from './model-binding-operations';

export interface AssetOperationDiagnostic {
  severity: 'error' | 'warning' | 'info';
  message: string;
  path?: string;
}

export interface AssetOperationResult {
  patches: JsonPatchOperation[];
  diagnostics?: AssetOperationDiagnostic[];
  affectedPaths?: string[];
}

export interface AssetImportPayload {
  assets: ImportedAssetMetadata[];
  animation?: ImportedAnimation;
  fileOrigin?: 'copied-by-import' | 'existing-project-file' | 'generated-project-file';
}

export interface ModelTextureImportPayload {
  asset: ImportedAssetMetadata;
  modelAssetId: string;
  binding: Extract<ModelBinding, { kind: 'material' }>;
  fileOrigin: 'copied-by-import';
}

export interface AssetAliasPayload {
  assetId: string;
  alias: string;
}

export interface AssetRenameAliasPayload {
  fromAlias: string;
  toAlias: string;
}

export interface AssetReimportPayload {
  assetId: string;
  asset: ImportedAssetMetadata;
  sourceRevisions?: Record<string, string>;
  fileOrigin?: 'copied-by-import';
}

export interface AssetDeletePayload {
  assetId: string;
  force?: boolean;
}

function error(message: string, path?: string): AssetOperationDiagnostic {
  return { severity: 'error', message, path };
}

function validateProject(document: unknown): AuthoringProject | AssetOperationDiagnostic {
  if (isAuthoringProjectView(document)) return document;
  return error('Current document is not a NovelTea project.');
}

function assetPath(assetId: string): string {
  return buildJsonPointer(['assets', assetId]);
}

function assetDataPath(assetId: string): string {
  return buildJsonPointer(['assets', assetId, 'data']);
}

function assetAliasesPath(assetId: string): string {
  return buildJsonPointer(['assets', assetId, 'data', 'aliases']);
}

function uniqueAssetId(project: AuthoringProject, filename: string): string {
  const base = defaultAssetIdFromFilename(filename);
  if (!project.assets[base]) return base;
  let index = 2;
  while (project.assets[`${base}-${index}`]) index += 1;
  return `${base}-${index}`;
}

function aliasConflict(
  project: AuthoringProject,
  alias: string,
  allowedAssetId?: string,
): string | null {
  const owner = findAssetRecordByAlias(project, alias);
  if (!owner) return null;
  return owner.entityId === allowedAssetId ? null : owner.entityId;
}

export function importAssetRecordsPatches(
  document: unknown,
  payload: AssetImportPayload,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  if (!payload.assets.length)
    return { patches: [], diagnostics: [error('No imported assets were provided.')] };
  const patches: JsonPatchOperation[] = [];
  const affectedPaths: string[] = [];
  const pendingIds = new Set<string>();
  const ids: string[] = [];
  if (
    payload.animation &&
    (payload.animation.frames.some((frame) => payload.assets[frame.assetIndex]?.kind !== 'image') ||
      payload.animation.sourceAssetIndices.some((index) => !payload.assets[index]))
  )
    return {
      patches: [],
      diagnostics: [error('Animation import references an invalid frame or source.')],
    };
  for (const metadata of payload.assets) {
    let id = uniqueAssetId(project, metadata.originalName);
    while (pendingIds.has(id)) id = `${id}-copy`;
    pendingIds.add(id);
    ids.push(id);
    const path = assetPath(id);
    patches.push({
      op: 'add',
      path,
      value: toJsonValue({
        id,
        label: metadata.originalName.replace(/\.[^.]*$/, ''),
        data: assetDataFromImportMetadata(metadata),
      }),
    });
    affectedPaths.push(path);
  }
  if (payload.animation) {
    const imported = payload.animation;
    const base = defaultAssetIdFromFilename(imported.label);
    let id = base;
    let suffix = 2;
    while (project.animations[id]) id = `${base}-${suffix++}`;
    const path = buildJsonPointer(['animations', id]);
    patches.push({
      op: 'add',
      path,
      value: toJsonValue({
        id,
        label: imported.label,
        import: {
          format: imported.format,
          frameDurationMs: imported.frameDurationMs,
          importedAt: payload.assets[imported.sourceAssetIndices[0]!]!.importedAt,
          sources: imported.sourceAssetIndices.map((index) => {
            const source = payload.assets[index]!;
            return {
              path: source.projectRelativePath,
              contentHash: source.contentHash,
              originalName: source.originalName,
            };
          }),
        },
        data: {
          kind: 'animation',
          canvas: imported.canvas,
          defaultMotionId: 'default',
          motions: [
            {
              id: 'default',
              kind: 'sprite-sequence',
              markers: [],
              frames: imported.frames.map((frame) => ({
                image: { $ref: { collection: 'assets', id: ids[frame.assetIndex]! } },
                durationMs: frame.durationMs,
              })),
            },
          ],
        },
      }),
    });
    affectedPaths.push(path);
  }
  return { patches, affectedPaths };
}

export function importModelTexturePatches(
  document: unknown,
  payload: ModelTextureImportPayload,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  const data = parseAssetData(project.assets[payload.modelAssetId]?.data);
  if (!data || data.kind !== 'model' || payload.asset.kind !== 'image')
    return {
      patches: [],
      diagnostics: [error('Texture extraction requires a Model and an Image Asset.')],
    };
  const id = uniqueAssetId(project, payload.asset.originalName);
  const imported = importAssetRecordsPatches(project, { assets: [payload.asset] });
  if (imported.diagnostics?.length) return imported;
  try {
    const binding = {
      ...payload.binding,
      textureOverrides: {
        ...payload.binding.textureOverrides,
        baseColor: { $ref: { collection: 'assets' as const, id } },
      },
    };
    const bindings = modelBindingPatch(payload.modelAssetId, data, binding.bindingKey, binding);
    return {
      patches: [...imported.patches, ...bindings],
      affectedPaths: [...(imported.affectedPaths ?? []), ...bindings.map((patch) => patch.path)],
    };
  } catch (failure) {
    return {
      patches: [],
      diagnostics: [error(failure instanceof Error ? failure.message : String(failure))],
    };
  }
}

export function assignAssetAliasPatches(
  document: unknown,
  payload: AssetAliasPayload,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  const record = project.assets[payload.assetId];
  if (!record)
    return {
      patches: [],
      diagnostics: [error('Asset does not exist.', assetPath(payload.assetId))],
    };
  const aliasError = validateAssetAlias(payload.alias);
  if (aliasError)
    return { patches: [], diagnostics: [error(aliasError, assetAliasesPath(payload.assetId))] };
  const conflict = aliasConflict(project, payload.alias, payload.assetId);
  if (conflict)
    return {
      patches: [],
      diagnostics: [
        error(
          `Alias is already assigned to assets/${conflict}.`,
          assetAliasesPath(payload.assetId),
        ),
      ],
    };
  const data = parseAssetData(record.data);
  if (!data)
    return {
      patches: [],
      diagnostics: [error('Asset record has invalid asset data.', assetDataPath(payload.assetId))],
    };
  if (data.aliases.includes(payload.alias)) return { patches: [], affectedPaths: [] };
  const path = assetAliasesPath(payload.assetId);
  return {
    patches: [{ op: 'replace', path, value: toJsonValue([...data.aliases, payload.alias]) }],
    affectedPaths: [path],
  };
}

export function removeAssetAliasPatches(
  document: unknown,
  payload: AssetAliasPayload,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  const record = project.assets[payload.assetId];
  if (!record)
    return {
      patches: [],
      diagnostics: [error('Asset does not exist.', assetPath(payload.assetId))],
    };
  const data = parseAssetData(record.data);
  if (!data)
    return {
      patches: [],
      diagnostics: [error('Asset record has invalid asset data.', assetDataPath(payload.assetId))],
    };
  const usages = findAssetAliasUsages(buildAssetAliasIndex(project), payload.alias);
  if (usages.length > 0) {
    return {
      patches: [],
      diagnostics: [
        error(
          `Alias is referenced by ${usages.length} usage${usages.length === 1 ? '' : 's'}.`,
          assetAliasesPath(payload.assetId),
        ),
      ],
    };
  }
  const path = assetAliasesPath(payload.assetId);
  return {
    patches: [
      {
        op: 'replace',
        path,
        value: toJsonValue(data.aliases.filter((alias) => alias !== payload.alias)),
      },
    ],
    affectedPaths: [path],
  };
}

export function renameAssetAliasPatches(
  document: unknown,
  payload: AssetRenameAliasPayload,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  const aliasError = validateAssetAlias(payload.toAlias);
  if (aliasError) return { patches: [], diagnostics: [error(aliasError)] };
  if (payload.fromAlias === payload.toAlias)
    return { patches: [], diagnostics: [error('New alias must be different.')] };
  const owner = findAssetRecordByAlias(project, payload.fromAlias);
  if (!owner) return { patches: [], diagnostics: [error('Source alias does not exist.')] };
  const conflict = aliasConflict(project, payload.toAlias, owner.entityId);
  if (conflict)
    return {
      patches: [],
      diagnostics: [error(`Alias is already assigned to assets/${conflict}.`)],
    };
  const record = project.assets[owner.entityId]!;
  const data = parseAssetData(record.data)!;
  const patches: JsonPatchOperation[] = [
    {
      op: 'replace',
      path: assetAliasesPath(owner.entityId),
      value: toJsonValue(
        data.aliases.map((alias) => (alias === payload.fromAlias ? payload.toAlias : alias)),
      ),
    },
  ];
  const affectedPaths = [assetAliasesPath(owner.entityId)];
  for (const usage of findAssetAliasUsages(buildAssetAliasIndex(project), payload.fromAlias)) {
    patches.push({ op: 'replace', path: usage.path, value: toJsonValue(payload.toAlias) });
    affectedPaths.push(usage.path);
  }
  return { patches, affectedPaths };
}

export function reimportAssetPatches(
  document: unknown,
  payload: AssetReimportPayload,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  const record = project.assets[payload.assetId];
  if (!record)
    return {
      patches: [],
      diagnostics: [error('Asset does not exist.', assetPath(payload.assetId))],
    };
  const current = parseAssetData(record.data);
  if (!current)
    return {
      patches: [],
      diagnostics: [error('Asset record has invalid asset data.', assetDataPath(payload.assetId))],
    };
  if (current.kind === 'video' && payload.asset.kind !== 'video')
    return {
      patches: [],
      diagnostics: [
        error(
          `Replacement for Video Asset '${payload.assetId}' must be a video file.`,
          assetDataPath(payload.assetId),
        ),
      ],
    };
  const next = {
    ...assetDataFromImportMetadata(payload.asset),
    aliases: current.aliases,
    attachments: current.attachments.map((attachment) =>
      attachment.purpose === 'authoring-source' && payload.sourceRevisions?.[attachment.path]
        ? {
            ...attachment,
            sourceBaselineHash: payload.sourceRevisions[attachment.path],
            assetBaselineHash: payload.asset.contentHash,
          }
        : attachment,
    ),
    ...(current.kind === 'image' ? { sampling: current.sampling ?? 'linear' } : {}),
    ...(current.kind === 'audio' && payload.asset.kind === 'audio' && current.audioLoop
      ? { audioLoop: current.audioLoop }
      : {}),
    // Timing made for the old recording stays editable and is reported as stale.
    ...(current.kind === 'audio' && payload.asset.kind === 'audio' && current.speechSidecar
      ? { speechSidecar: current.speechSidecar }
      : {}),
    ...(current.kind === 'video' && payload.asset.kind === 'video'
      ? {
          ...(current.videoEncoding ? { videoEncoding: current.videoEncoding } : {}),
          ...(current.videoSubtitles ? { videoSubtitles: current.videoSubtitles } : {}),
          ...(current.videoMarkers ? { videoMarkers: current.videoMarkers } : {}),
          ...(current.videoMarkerOverrides
            ? { videoMarkerOverrides: current.videoMarkerOverrides }
            : {}),
        }
      : {}),
  };
  return {
    patches: [{ op: 'replace', path: assetDataPath(payload.assetId), value: toJsonValue(next) }],
    affectedPaths: [assetDataPath(payload.assetId)],
  };
}

export function deleteAssetPatches(
  document: unknown,
  payload: AssetDeletePayload,
  referenceIndex: ReferenceIndex,
): AssetOperationResult {
  const project = validateProject(document);
  if (!isAuthoringProjectView(project)) return { patches: [], diagnostics: [project] };
  const record = project.assets[payload.assetId];
  if (!record)
    return {
      patches: [],
      diagnostics: [error('Asset does not exist.', assetPath(payload.assetId))],
    };
  const stableUsages = findUsages(referenceIndex, {
    collection: 'assets',
    id: payload.assetId,
  }).filter(
    (usage) => !(usage.sourceCollection === 'assets' && usage.sourceId === payload.assetId),
  );
  const data = parseAssetData(record.data);
  const aliasUsages = data
    ? data.aliases.flatMap((alias) => findAssetAliasUsages(buildAssetAliasIndex(project), alias))
    : [];
  const usageCount = stableUsages.length + aliasUsages.length;
  if (!payload.force && usageCount > 0) {
    return {
      patches: [],
      diagnostics: [
        error(
          `Asset is referenced by ${usageCount} usage${usageCount === 1 ? '' : 's'}.`,
          assetPath(payload.assetId),
        ),
      ],
    };
  }
  return {
    patches: [{ op: 'remove', path: assetPath(payload.assetId) }],
    affectedPaths: [assetPath(payload.assetId)],
  };
}
