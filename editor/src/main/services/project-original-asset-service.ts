import { createHash } from 'node:crypto';
import { constants as fsConstants, promises as fs } from 'node:fs';
import type { FileHandle } from 'node:fs/promises';
import path from 'node:path';
import { Readable } from 'node:stream';
import sharp from 'sharp';
import type { ActiveProjectSessionService } from './active-project-session-service';
import {
  isSafeProjectAssetPath,
  type AssetKind,
} from '../../shared/project-schema/authoring-assets';
import {
  PROJECT_ORIGINAL_ASSET_MAX_BYTES,
  projectOriginalAssetBoundaryCode,
  projectOriginalAssetUrl,
  type ProjectOriginalAssetUrlResponse,
  type ProjectOriginalAssetFailureCode,
  type ProjectMaskRaster,
} from '../../shared/project-original-asset';

export const PROJECT_ORIGINAL_ASSET_SCHEME = 'noveltea-asset';

const verifiedRevisions = new WeakMap<
  ActiveProjectSessionService,
  Map<string, { fingerprint: string; hash: string }>
>();

const readOnlyNoFollowFlags = fsConstants.O_RDONLY | (fsConstants.O_NOFOLLOW ?? 0);

export interface ResolvedOriginalAsset {
  handle: FileHandle;
  size: number;
  mimeType: string;
  contentHash: string;
}

interface ResolveContainedOriginalAssetOptions {
  maxBytes?: number;
  requireKind?: 'image' | 'audio' | 'video';
  allowDerivedMetadata?: boolean;
}

function isContained(parent: string, candidate: string) {
  const relative = path.relative(parent, candidate);
  return relative === '' || (!relative.startsWith('..') && !path.isAbsolute(relative));
}

function failure(code: ProjectOriginalAssetFailureCode): ProjectOriginalAssetUrlResponse {
  return { ok: false, code, boundaryCode: projectOriginalAssetBoundaryCode(code) };
}

function authoritativeMime(kind: AssetKind, sourcePath: string): string {
  const extension = path.extname(sourcePath).toLowerCase();
  const image: Record<string, string> = {
    '.apng': 'image/apng',
    '.avif': 'image/avif',
    '.bmp': 'image/bmp',
    '.gif': 'image/gif',
    '.jpg': 'image/jpeg',
    '.jpeg': 'image/jpeg',
    '.png': 'image/png',
    '.svg': 'image/svg+xml',
    '.webp': 'image/webp',
  };
  const audio: Record<string, string> = {
    '.flac': 'audio/flac',
    '.m4a': 'audio/mp4',
    '.mp3': 'audio/mpeg',
    '.oga': 'audio/ogg',
    '.ogg': 'audio/ogg',
    '.wav': 'audio/wav',
    '.weba': 'audio/webm',
  };
  if (kind === 'image') return image[extension] ?? 'application/octet-stream';
  if (kind === 'audio') return audio[extension] ?? 'application/octet-stream';
  if (kind === 'font') {
    if (extension === '.ttf') return 'font/ttf';
    if (extension === '.otf') return 'font/otf';
    if (extension === '.woff') return 'font/woff';
    if (extension === '.woff2') return 'font/woff2';
  }
  if (kind === 'video') {
    if (extension === '.mp4' || extension === '.m4v') return 'video/mp4';
    if (extension === '.webm') return 'video/webm';
    if (extension === '.mov') return 'video/quicktime';
  }
  if (kind === 'data' && extension === '.json') return 'application/json';
  if (kind === 'text') return 'text/plain; charset=utf-8';
  return 'application/octet-stream';
}

async function hashHandle(handle: FileHandle, expectedBytes: number): Promise<string | null> {
  const hash = createHash('sha256');
  let observedBytes = 0;
  const stream = handle.createReadStream({
    autoClose: false,
    start: 0,
    end: expectedBytes,
  });
  for await (const chunk of stream) {
    observedBytes += chunk.byteLength;
    if (observedBytes > expectedBytes) return null;
    hash.update(chunk);
  }
  if (observedBytes !== expectedBytes) return null;
  return `sha256:${hash.digest('hex')}`;
}

export async function resolveContainedOriginalAsset(
  sessions: ActiveProjectSessionService,
  projectSessionId: string,
  assetId: string,
  options: ResolveContainedOriginalAssetOptions = {},
): Promise<ResolvedOriginalAsset | ProjectOriginalAssetFailureCode> {
  if (!sessions.isCurrent(projectSessionId)) return 'stale-or-unknown';
  let authorized;
  try {
    authorized = sessions.requireActiveAsset(projectSessionId, assetId);
  } catch {
    return 'unknown-asset';
  }
  const { kind, sourcePath, byteSize, contentHash } = authorized.asset;
  if (options.requireKind && kind !== options.requireKind) return 'unsupported-kind';
  const maxBytes =
    options.maxBytes ?? (kind === 'video' ? 512 * 1024 * 1024 : PROJECT_ORIGINAL_ASSET_MAX_BYTES);
  if (!isSafeProjectAssetPath(sourcePath) || !sourcePath.startsWith('assets/')) {
    return 'invalid-source';
  }
  if (
    !options.allowDerivedMetadata &&
    (byteSize === undefined ||
      !Number.isSafeInteger(byteSize) ||
      byteSize < 0 ||
      typeof contentHash !== 'string' ||
      !/^sha256:[0-9a-f]{64}$/.test(contentHash))
  ) {
    return 'invalid-metadata';
  }
  if (!options.allowDerivedMetadata && byteSize! > maxBytes) return 'too-large';
  const mimeType = authoritativeMime(kind, sourcePath);

  let handle: FileHandle | null = null;
  let keepHandle = false;
  try {
    const rootRealPath = await fs.realpath(authorized.root);
    if (path.relative(authorized.root, rootRealPath) !== '') return 'symlink-escape';
    const candidate = path.resolve(rootRealPath, sourcePath);
    if (!isContained(rootRealPath, candidate)) return 'invalid-source';
    const targetRealPath = await fs.realpath(candidate);
    if (!isContained(rootRealPath, targetRealPath)) return 'symlink-escape';
    handle = await fs.open(targetRealPath, readOnlyNoFollowFlags);
    const stat = await handle.stat();
    if (!stat.isFile()) return 'not-regular-file';
    if (stat.size > maxBytes) return 'too-large';
    if (!options.allowDerivedMetadata && stat.size !== byteSize) return 'size-mismatch';
    const fingerprint = [stat.dev, stat.ino, stat.size, stat.mtimeMs, stat.ctimeMs].join(':');
    let revisions = verifiedRevisions.get(sessions);
    if (!revisions) {
      revisions = new Map();
      verifiedRevisions.set(sessions, revisions);
    }
    const key = JSON.stringify([projectSessionId, assetId, sourcePath]);
    const cached = revisions.get(key);
    const revision =
      cached?.fingerprint === fingerprint ? cached.hash : await hashHandle(handle, stat.size);
    if (!revision) return 'size-mismatch';
    const after = await handle.stat();
    if ([after.dev, after.ino, after.size, after.mtimeMs, after.ctimeMs].join(':') !== fingerprint)
      return 'revision-mismatch';
    revisions.set(key, { fingerprint, hash: revision });
    if (revisions.size > 1024) revisions.delete(revisions.keys().next().value!);
    if (!sessions.isCurrent(projectSessionId)) return 'stale-or-unknown';
    if (sessions.requireActiveAsset(projectSessionId, assetId).asset.sourcePath !== sourcePath)
      return 'revision-mismatch';
    if (!options.allowDerivedMetadata && revision !== contentHash) return 'revision-mismatch';
    keepHandle = true;
    return { handle, size: stat.size, mimeType, contentHash: revision };
  } catch {
    return 'not-found';
  } finally {
    if (handle && !keepHandle) await handle.close().catch(() => undefined);
  }
}

export async function resolveProjectOriginalAssetUrl(
  sessions: ActiveProjectSessionService,
  projectSessionId: string,
  assetId: string,
): Promise<ProjectOriginalAssetUrlResponse> {
  const resolved = await resolveContainedOriginalAsset(sessions, projectSessionId, assetId, {
    allowDerivedMetadata: true,
  });
  if (typeof resolved === 'string') return failure(resolved);
  await resolved.handle.close();
  return {
    ok: true,
    url: projectOriginalAssetUrl(projectSessionId, assetId),
    contentHash: resolved.contentHash as `sha256:${string}`,
    byteSize: resolved.size,
  };
}

export async function readProjectMaskRaster(
  sessions: ActiveProjectSessionService,
  projectSessionId: string,
  assetId: string,
): Promise<ProjectMaskRaster | null> {
  const resolved = await resolveContainedOriginalAsset(sessions, projectSessionId, assetId, {
    requireKind: 'image',
    allowDerivedMetadata: true,
    maxBytes: 128 * 1024 * 1024,
  });
  if (typeof resolved === 'string') return null;
  try {
    const bytes = Buffer.alloc(resolved.size);
    let offset = 0;
    while (offset < bytes.length) {
      const { bytesRead } = await resolved.handle.read(
        bytes,
        offset,
        bytes.length - offset,
        offset,
      );
      if (!bytesRead) return null;
      offset += bytesRead;
    }
    if (`sha256:${createHash('sha256').update(bytes).digest('hex')}` !== resolved.contentHash)
      return null;
    const { data, info } = await sharp(bytes, {
      limitInputPixels: 16_777_216,
      failOn: 'error',
      ignoreIcc: true,
    })
      .toColourspace('srgb')
      .ensureAlpha()
      .raw()
      .toBuffer({ resolveWithObject: true });
    if (
      !sessions.isCurrent(projectSessionId) ||
      info.channels !== 4 ||
      info.width * info.height > 16_777_216
    )
      return null;
    return { width: info.width, height: info.height, pixels: new Uint8Array(data) };
  } catch {
    return null;
  } finally {
    await resolved.handle.close().catch(() => undefined);
  }
}

function errorResponse(status: number, code: ProjectOriginalAssetFailureCode): Response {
  const boundaryCode = projectOriginalAssetBoundaryCode(code);
  return new Response(boundaryCode, {
    status,
    headers: {
      'Cache-Control': 'no-store',
      'X-Content-Type-Options': 'nosniff',
      'Cross-Origin-Resource-Policy': 'cross-origin',
      'Access-Control-Allow-Origin': '*',
      'X-NovelTea-Failure-Code': boundaryCode,
    },
  });
}

export function projectPreparedVideoUrl(projectSessionId: string, contentHash: string): string {
  return `${PROJECT_ORIGINAL_ASSET_SCHEME}://prepared-video/${encodeURIComponent(projectSessionId)}/${encodeURIComponent(contentHash)}`;
}

async function resolvePreparedVideoFile(
  sessions: ActiveProjectSessionService,
  projectSessionId: string,
  contentHash: string,
): Promise<
  { handle: fs.FileHandle; size: number; mimeType: string } | ProjectOriginalAssetFailureCode
> {
  if (!/^[a-f0-9]{64}$/u.test(contentHash)) return 'invalid-request';
  let root: string;
  try {
    root = sessions.requireActiveProjectRoot(projectSessionId);
  } catch {
    return 'stale-or-unknown';
  }
  const filePath = path.join(
    root,
    '.noveltea',
    'build',
    'prepared-media',
    contentHash,
    'opaque.webm',
  );
  let handle: fs.FileHandle;
  try {
    handle = await fs.open(filePath, readOnlyNoFollowFlags);
  } catch {
    return 'not-found';
  }
  try {
    const stat = await handle.stat();
    if (!stat.isFile()) {
      await handle.close();
      return 'not-found';
    }
    return { handle, size: stat.size, mimeType: 'video/webm' };
  } catch {
    await handle.close().catch(() => undefined);
    return 'not-found';
  }
}

export function createProjectOriginalAssetProtocolHandler(sessions: ActiveProjectSessionService) {
  return async (request: Request): Promise<Response> => {
    if (request.method !== 'GET' && request.method !== 'HEAD')
      return errorResponse(405, 'invalid-request');
    let url: URL;
    try {
      url = new URL(request.url);
    } catch {
      return errorResponse(400, 'invalid-request');
    }
    if (
      url.protocol !== `${PROJECT_ORIGINAL_ASSET_SCHEME}:` ||
      (url.hostname !== 'source' && url.hostname !== 'prepared-video') ||
      url.search ||
      url.hash ||
      url.username ||
      url.password ||
      url.port
    ) {
      return errorResponse(400, 'invalid-request');
    }
    const parts = url.pathname.split('/').filter(Boolean);
    if (parts.length !== 2) return errorResponse(400, 'invalid-request');
    let projectSessionId: string;
    let identifier: string;
    try {
      projectSessionId = decodeURIComponent(parts[0]!);
      identifier = decodeURIComponent(parts[1]!);
    } catch {
      return errorResponse(400, 'invalid-request');
    }
    const resolved =
      url.hostname === 'prepared-video'
        ? await resolvePreparedVideoFile(sessions, projectSessionId, identifier)
        : await resolveContainedOriginalAsset(sessions, projectSessionId, identifier, {
            allowDerivedMetadata: true,
          });
    if (typeof resolved === 'string') {
      const status =
        resolved === 'invalid-request'
          ? 400
          : resolved === 'stale-or-unknown'
            ? 410
            : resolved === 'too-large'
              ? 413
              : 404;
      return errorResponse(status, resolved);
    }
    let start = 0;
    let end = resolved.size - 1;
    let status = 200;
    const range = request.headers.get('range');
    if (range !== null && request.method === 'GET') {
      const match = range.length <= 64 && /^bytes=(\d*)-(\d*)$/iu.exec(range);
      if (!match || (!match[1] && !match[2]) || resolved.size === 0) {
        await resolved.handle.close();
        return new Response(null, {
          status: 416,
          headers: { 'Content-Range': `bytes */${resolved.size}` },
        });
      }
      if (!match[1]) {
        const suffix = Number(match[2]);
        start = Math.max(0, resolved.size - suffix);
      } else {
        start = Number(match[1]);
        if (match[2]) end = Math.min(Number(match[2]), end);
      }
      if (!Number.isSafeInteger(start) || !Number.isSafeInteger(end) || start > end) {
        await resolved.handle.close();
        return new Response(null, {
          status: 416,
          headers: { 'Content-Range': `bytes */${resolved.size}` },
        });
      }
      status = 206;
    }
    const headers: Record<string, string> = {
      'Accept-Ranges': 'bytes',
      'Content-Type': resolved.mimeType,
      'Content-Length': String(status === 206 ? end - start + 1 : resolved.size),
      'Cache-Control': 'no-store',
      'X-Content-Type-Options': 'nosniff',
      'Cross-Origin-Resource-Policy': 'cross-origin',
      'Access-Control-Allow-Origin': '*',
    };
    if (status === 206) headers['Content-Range'] = `bytes ${start}-${end}/${resolved.size}`;
    if (request.method === 'HEAD') {
      await resolved.handle.close();
      return new Response(null, { status: 200, headers });
    }
    if (resolved.size === 0) {
      await resolved.handle.close();
      return new Response(new Uint8Array(0), { status: 200, headers });
    }
    const nodeStream = resolved.handle.createReadStream({
      autoClose: true,
      start,
      end,
    });
    const body = Readable.toWeb(nodeStream) as ReadableStream<Uint8Array>;
    request.signal.addEventListener('abort', () => nodeStream.destroy(), { once: true });
    return new Response(body, { status, headers });
  };
}
