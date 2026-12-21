import { classifyPreviewShortcutFrame } from '../shared/editor-hotkeys';
import { createServer, type Server, type ServerResponse } from 'node:http';
import { createHash, randomBytes } from 'node:crypto';
import { createReadStream, existsSync, realpathSync, statSync } from 'node:fs';
import { readFile, realpath, rm, stat } from 'node:fs/promises';
import path from 'node:path';
import { app } from 'electron';
import { z } from 'zod';
import type { WorkingRuntimeArtifactLease } from '../shared/working-validation-worker-contract';
import type { EnginePreviewSession } from '../shared/preview-protocol';
import {
  FOCUSED_EDITOR_DOCUMENT_LIMITS,
  FOCUSED_PREVIEW_RESOURCE_LIMITS,
  type NativePreviewResourceManifestEntry,
} from '../shared/focused-preview-contracts';

const MIME_TYPES: Record<string, string> = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.data': 'application/octet-stream',
  '.css': 'text/css; charset=utf-8',
  '.rcss': 'text/css; charset=utf-8',
  '.lua': 'text/plain; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.jpeg': 'image/jpeg',
  '.gif': 'image/gif',
  '.svg': 'image/svg+xml',
  '.ttf': 'font/ttf',
  '.woff': 'font/woff',
  '.woff2': 'font/woff2',
};

export class PreviewBuildMissingError extends Error {
  constructor(readonly previewRoot: string) {
    super(
      `Engine preview build not found at ${previewRoot}. Run pnpm engine:preview:build from editor/.`,
    );
  }
}

interface PinnedFocusedAsset {
  source: string;
  resource: NativePreviewResourceManifestEntry;
}

interface PinnedFocusedGeneration {
  privateRoot: string;
  assets: readonly PinnedFocusedAsset[];
  preparedMediaKeys: readonly string[];
}

const runtimeDigest = z.string().regex(/^sha256:[0-9a-f]{64}$/u);
const runtimeSize = z.number().int().nonnegative().safe();
const runtimeManifestSchema = z
  .object({
    gameplayPath: z.literal('gameplay.json'),
    gameplaySha256: runtimeDigest,
    gameplayByteSize: runtimeSize,
    shaderMetadataPath: z.literal('shader-materials.json').nullable(),
    shaderMetadataSha256: runtimeDigest.optional(),
    shaderMetadataByteSize: runtimeSize.optional(),
    files: z.array(
      z
        .object({
          runtimePath: z.string(),
          sha256: runtimeDigest,
          byteSize: runtimeSize,
        })
        .strict(),
    ),
  })
  .strict();

interface PinnedRuntimeGeneration {
  manifest: string;
  sources: readonly { source: string; byteSize: number }[];
  preparedMediaKeys: readonly string[];
  release: () => Promise<unknown>;
}

interface PinnedRuntimeVideo {
  manifest: string;
  sources: readonly { source: string | Buffer; byteSize: number }[];
  preparedMediaKeys: readonly string[];
}

const FOCUSED_PREPARED_MEDIA_KEY_PATTERN =
  /^project:\/\.noveltea\/build\/prepared-media\/([0-9a-f]{64})\//u;
const RUNTIME_PREPARED_MEDIA_KEY_PATTERN = /^assets\/\.prepared-media\/([0-9a-f]{64})\//u;

function extractPreparedMediaKey(value: string, pattern: RegExp): string | null {
  const match = pattern.exec(value);
  return match?.[1] ?? null;
}

export interface FocusedAssetRegistration {
  fetchPaths: Readonly<Record<string, string>>;
  release(): Promise<void>;
}

export class EnginePreviewServer {
  private server: Server | null = null;
  private session: EnginePreviewSession | null = null;
  private builtinSession: EnginePreviewSession | null = null;
  private startPromise: Promise<EnginePreviewSession> | null = null;
  private previewRoot: string | null = null;
  private editorAssetsRoot: string | null = null;
  private projectRoot: string | null = null;
  private projectSessionId: string | null = null;
  private projectGeneration = 0;
  private readonly runtimeAssets = new Map<string, PinnedRuntimeGeneration>();
  private readonly runtimeVideos = new Map<string, PinnedRuntimeVideo>();
  private readonly focusedAssets = new Map<string, PinnedFocusedGeneration>();
  private onPreparedMediaLeaseReleased:
    | ((projectRoot: string, remainingKeys: readonly string[]) => void)
    | null = null;

  setPreparedMediaLeaseReleaseHandler(
    handler: ((projectRoot: string, remainingKeys: readonly string[]) => void) | null,
  ): void {
    this.onPreparedMediaLeaseReleased = handler;
  }

  activePreparedMediaKeys(): string[] {
    const keys = new Set<string>();
    for (const batch of this.focusedAssets.values())
      for (const key of batch.preparedMediaKeys) keys.add(key);
    for (const batch of this.runtimeAssets.values())
      for (const key of batch.preparedMediaKeys) keys.add(key);
    for (const batch of this.runtimeVideos.values())
      for (const key of batch.preparedMediaKeys) keys.add(key);
    return Array.from(keys);
  }

  setProjectFilePath(
    projectFilePath: string | null | undefined,
    projectSessionId: string | null = null,
  ): void {
    const nextRoot = projectFilePath ? path.dirname(path.resolve(projectFilePath)) : null;
    if (nextRoot !== this.projectRoot || projectSessionId !== this.projectSessionId) {
      this.projectGeneration++;
      for (const token of this.runtimeAssets.keys())
        void this.releaseRuntimeArtifact(token).catch(() => undefined);
      this.runtimeVideos.clear();
      this.clearFocusedAssets();
      if (this.server && this.session) this.session = createSession(this.server);
    }
    this.projectRoot = nextRoot;
    this.projectSessionId = projectSessionId;
  }

  captureFocusedGeneration(projectSessionId: string): number {
    if (!this.projectRoot || this.projectSessionId !== projectSessionId)
      throw new Error('Focused preview Project is not active.');
    return this.projectGeneration;
  }

  /** Transfer an already-private, host-prepared resource tree to the existing
   * loopback server. Only admitted exact bytes can be fetched through its token.
   * The caller owns privateRoot until registration succeeds. */
  async registerFocusedAssets(options: {
    projectSessionId: string;
    expectedGeneration: number;
    privateRoot: string;
    resources: readonly NativePreviewResourceManifestEntry[];
  }): Promise<FocusedAssetRegistration> {
    const assertCurrent = () => {
      if (this.captureFocusedGeneration(options.projectSessionId) !== options.expectedGeneration)
        throw new Error('Focused preview Project changed during asset registration.');
    };
    assertCurrent();
    if (!path.isAbsolute(options.privateRoot))
      throw new Error('Focused resource staging root must be absolute.');
    const root = await realpath(options.privateRoot);
    const resourceRoot = path.join(root, 'resources');
    if ((await realpath(resourceRoot)) !== resourceRoot)
      throw new Error('Focused resource root escaped its private staging directory.');
    if (options.resources.length > FOCUSED_EDITOR_DOCUMENT_LIMITS.maxResources)
      throw new Error('Focused resource count exceeds its limit.');
    const assets: PinnedFocusedAsset[] = [];
    const ids = new Set<string>();
    const paths = new Set<string>();
    let total = 0;
    for (const resource of options.resources) {
      const relative = resource.logicalPath.slice('project:/'.length);
      total += resource.byteSize;
      if (
        !resource.logicalPath.startsWith('project:/') ||
        !safeRuntimeAssetPath(relative) ||
        ids.has(resource.resourceId) ||
        paths.has(relative) ||
        !Number.isSafeInteger(resource.byteSize) ||
        resource.byteSize < 0 ||
        resource.byteSize > FOCUSED_PREVIEW_RESOURCE_LIMITS.maxResourceBytes ||
        total > FOCUSED_PREVIEW_RESOURCE_LIMITS.maxTotalResourceBytes
      )
        throw new Error('Invalid focused resource manifest.');
      ids.add(resource.resourceId);
      paths.add(relative);
      const asset = { source: path.join(resourceRoot, relative), resource };
      await readPinnedFocusedAsset(asset);
      assertCurrent();
      assets.push(asset);
    }
    assertCurrent();
    const token = randomBytes(16).toString('hex');
    const preparedMediaKeySet = new Set<string>();
    for (const asset of assets) {
      if (asset.resource.sourceKind !== 'prepared-media') continue;
      const key = extractPreparedMediaKey(
        asset.resource.logicalPath,
        FOCUSED_PREPARED_MEDIA_KEY_PATTERN,
      );
      if (key) preparedMediaKeySet.add(key);
    }
    this.focusedAssets.set(token, {
      privateRoot: root,
      assets,
      preparedMediaKeys: Array.from(preparedMediaKeySet),
    });
    while (this.focusedAssets.size > 8)
      void this.releaseFocusedAssets(this.focusedAssets.keys().next().value!).catch(
        () => undefined,
      );
    return {
      fetchPaths: Object.fromEntries(
        assets.map((asset, index) => [
          asset.resource.resourceId,
          `__focused-prepared/${token}/${index}`,
        ]),
      ),
      release: () => this.releaseFocusedAssets(token),
    };
  }

  private async releaseFocusedAssets(token: string): Promise<void> {
    const batch = this.focusedAssets.get(token);
    if (!batch) return;
    const projectRoot = this.projectRoot;
    this.focusedAssets.delete(token);
    await rm(batch.privateRoot, { recursive: true, force: true });
    if (projectRoot && batch.preparedMediaKeys.length > 0)
      this.onPreparedMediaLeaseReleased?.(projectRoot, this.activePreparedMediaKeys());
  }

  private clearFocusedAssets(): void {
    for (const token of this.focusedAssets.keys())
      void this.releaseFocusedAssets(token).catch(() => undefined);
  }

  /** Register one newly prepared video for hot-installation into an active Play session. */
  async registerRuntimeVideo(options: {
    projectSessionId: string;
    preparedVideo: Record<string, unknown>;
    files: readonly {
      runtimePath: string;
      sourcePath?: string;
      text?: string;
      sha256: string;
      byteSize: number;
    }[];
  }): Promise<string> {
    const generation = this.captureFocusedGeneration(options.projectSessionId);
    const token = randomBytes(16).toString('hex');
    const sources: { source: string | Buffer; byteSize: number }[] = [];
    const preparedMediaKeys = new Set<string>();
    const manifestFiles: Array<{
      sourcePath: string;
      runtimePath: string;
      sha256: string;
      byteSize: number;
    }> = [];
    for (const file of options.files) {
      if (
        !safeRuntimeAssetPath(file.runtimePath) ||
        !file.runtimePath.startsWith('assets/.prepared-media/') ||
        !Number.isSafeInteger(file.byteSize) ||
        file.byteSize < 0 ||
        file.byteSize > 512 * 1024 * 1024 ||
        !/^sha256:[0-9a-f]{64}$/u.test(file.sha256)
      ) {
        throw new Error('Invalid prepared runtime video file entry.');
      }
      let resolvedSource: string | Buffer;
      if (typeof file.text === 'string' && file.runtimePath.endsWith('/subtitles.json')) {
        resolvedSource = Buffer.from(file.text, 'utf8');
        if (resolvedSource.length !== file.byteSize) throw new Error('Invalid subtitle size.');
      } else {
        if (!file.sourcePath) throw new Error('Missing runtime video source.');
        resolvedSource = await realpath(file.sourcePath);
        const metadata = await stat(resolvedSource);
        if (!metadata.isFile() || metadata.size !== file.byteSize)
          throw new Error('Prepared runtime video source file size mismatch.');
      }
      const key = extractPreparedMediaKey(file.runtimePath, RUNTIME_PREPARED_MEDIA_KEY_PATTERN);
      if (key) preparedMediaKeys.add(key);
      const sourcePath = `__runtime-video/${token}/${sources.length}`;
      sources.push({ source: resolvedSource, byteSize: file.byteSize });
      manifestFiles.push({
        sourcePath,
        runtimePath: file.runtimePath,
        sha256: file.sha256,
        byteSize: file.byteSize,
      });
    }
    if (this.captureFocusedGeneration(options.projectSessionId) !== generation)
      throw new Error('Project changed during video registration.');
    this.runtimeVideos.set(token, {
      manifest: JSON.stringify({
        preparedVideo: options.preparedVideo,
        files: manifestFiles,
      }),
      sources,
      preparedMediaKeys: Array.from(preparedMediaKeys),
    });
    while (this.runtimeVideos.size > 32) {
      const oldest = this.runtimeVideos.keys().next().value;
      if (oldest) this.runtimeVideos.delete(oldest);
      else break;
    }
    return token;
  }

  /** Only main-owned prepared artifacts can register physical sources. The widget
   * receives opaque relative fetch identities, never host/temporary file paths. */
  async registerRuntimeArtifact(options: {
    projectSessionId: string;
    expectedGeneration: number;
    lease: WorkingRuntimeArtifactLease;
    release: () => Promise<unknown>;
  }): Promise<string> {
    const assertCurrent = () => {
      if (this.captureFocusedGeneration(options.projectSessionId) !== options.expectedGeneration)
        throw new Error('Runtime preview Project changed during artifact registration.');
    };
    assertCurrent();
    const { lease } = options;
    if (
      !path.isAbsolute(lease.root) ||
      path.normalize(lease.manifestPath) !== path.join(lease.root, 'manifest.json')
    )
      throw new Error('Invalid native runtime artifact root.');
    const root = await realpath(lease.root);
    const manifestFile = path.join(root, 'manifest.json');
    if (
      (await realpath(manifestFile)) !== manifestFile ||
      (await stat(manifestFile)).size > 16 * 1024 * 1024
    )
      throw new Error('Invalid native runtime artifact manifest.');
    const manifest = runtimeManifestSchema.parse(JSON.parse(await readFile(manifestFile, 'utf8')));
    const token = randomBytes(16).toString('hex');
    const sources: { source: string; byteSize: number }[] = [];
    const paths = new Set<string>();
    const register = (relative: string, runtimePath: string, sha256: string, byteSize: number) => {
      if (
        !safeRuntimeAssetPath(relative) ||
        !safeRuntimeAssetPath(runtimePath) ||
        paths.has(runtimePath) ||
        byteSize > 512 * 1024 * 1024
      )
        throw new Error('Invalid native runtime asset path or size.');
      paths.add(runtimePath);
      const source = path.join(root, relative);
      const sourcePath = `__runtime-prepared/${token}/${sources.length}`;
      sources.push({ source, byteSize });
      return { sourcePath, runtimePath, sha256, byteSize };
    };
    const gameplay = register(
      manifest.gameplayPath,
      'editor-compiled-project.json',
      manifest.gameplaySha256,
      manifest.gameplayByteSize,
    );
    let shaderMetadata = null;
    if (manifest.shaderMetadataPath !== null) {
      if (
        manifest.shaderMetadataSha256 === undefined ||
        manifest.shaderMetadataByteSize === undefined
      )
        throw new Error('Incomplete native shader metadata proof.');
      shaderMetadata = register(
        manifest.shaderMetadataPath,
        'shader-materials.json',
        manifest.shaderMetadataSha256,
        manifest.shaderMetadataByteSize,
      );
    }
    const files = manifest.files.map((file) => {
      if (
        file.runtimePath === 'editor-compiled-project.json' ||
        file.runtimePath === 'shader-materials.json'
      )
        throw new Error('Reserved native runtime path.');
      return register(
        'resources/' + file.runtimePath,
        file.runtimePath,
        file.sha256,
        file.byteSize,
      );
    });
    const preparedMediaKeySet = new Set<string>();
    for (const file of manifest.files) {
      const key = extractPreparedMediaKey(file.runtimePath, RUNTIME_PREPARED_MEDIA_KEY_PATTERN);
      if (key) preparedMediaKeySet.add(key);
    }
    assertCurrent();
    this.runtimeAssets.set(token, {
      manifest: JSON.stringify({ gameplay, shaderMetadata, files }),
      sources,
      preparedMediaKeys: Array.from(preparedMediaKeySet),
      release: options.release,
    });
    return token;
  }

  async releaseRuntimeArtifact(token: string, projectSessionId?: string): Promise<boolean> {
    if (projectSessionId !== undefined && projectSessionId !== this.projectSessionId) return false;
    const generation = this.runtimeAssets.get(token);
    if (!generation) return false;
    const projectRoot = this.projectRoot;
    this.runtimeAssets.delete(token);
    await generation.release();
    if (projectRoot && generation.preparedMediaKeys.length > 0)
      this.onPreparedMediaLeaseReleased?.(projectRoot, this.activePreparedMediaKeys());
    return true;
  }

  async getSession(): Promise<EnginePreviewSession> {
    if (this.session) return this.session;
    return this.startPromise ?? this.start();
  }

  async getBuiltinSession(scene: 'viewport-demo'): Promise<EnginePreviewSession> {
    if (scene !== 'viewport-demo') throw new Error('Unknown built-in preview scene.');
    await this.getSession();
    if (!this.server) throw new Error('Engine preview server stopped.');
    return (this.builtinSession ??= createSession(this.server, scene));
  }

  shortcutFrameMode(url: string) {
    // The demonstration owns its input; never forward Project shortcuts from it.
    if (classifyPreviewShortcutFrame(url, this.builtinSession) !== 'unrelated')
      return 'interactive';
    return classifyPreviewShortcutFrame(url, this.session);
  }

  async reload(): Promise<EnginePreviewSession> {
    if (!this.server || !this.session) {
      return this.getSession();
    }
    // The loopback server and its session are shared by every preview iframe. Rotating the token
    // for one caller invalidates asset requests and future handshakes in every other tab group.
    // The requesting renderer remounts its own iframe with an incremented key, so no server-side
    // session rotation is required to reload that host.
    return this.session;
  }

  async start(): Promise<EnginePreviewSession> {
    if (this.session) return this.session;
    if (this.startPromise) return this.startPromise;

    this.startPromise = this.startServer();
    try {
      return await this.startPromise;
    } finally {
      this.startPromise = null;
    }
  }

  private async startServer(): Promise<EnginePreviewSession> {
    if (this.session) return this.session;

    this.previewRoot = resolvePreviewRoot();
    this.editorAssetsRoot = resolveEditorAssetsRoot();
    const index = path.join(this.previewRoot, 'index.html');
    if (!existsSync(index)) {
      throw new PreviewBuildMissingError(this.previewRoot);
    }

    this.server = createServer((request, response) => {
      response.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
      response.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');
      response.setHeader('Cross-Origin-Resource-Policy', 'cross-origin');
      if (!request.url || !this.previewRoot) {
        response.writeHead(404).end('Not found');
        return;
      }

      let url: URL;
      let pathname = '/';
      try {
        url = new URL(request.url, 'http://127.0.0.1');
        pathname = decodeURIComponent(url.pathname);
      } catch {
        response.writeHead(400).end('Bad request');
        return;
      }

      // Two browser origins on the same loopback listener. The application
      // fixture must not inherit the Project iframe's same-origin authority.
      const host = request.headers.host;
      const builtin = !!this.builtinSession && host === new URL(this.builtinSession.origin).host;
      const project = !!this.session && host === new URL(this.session.origin).host;
      if (!builtin && !project) {
        response.writeHead(403).end('Unknown preview origin');
        return;
      }
      if (builtin) {
        response.setHeader(
          'Content-Security-Policy',
          "default-src 'self'; script-src 'self' 'unsafe-inline' 'unsafe-eval' blob:; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; worker-src 'self' blob:; connect-src 'self'; frame-src 'none'; object-src 'none'; form-action 'none'; base-uri 'none'",
        );
        response.setHeader('Referrer-Policy', 'no-referrer');
        // The demo uses only the shared engine distribution. In particular,
        // it has no editor-asset or Project-asset root to resolve against.
        if (!['/', '/index.html', '/index.js', '/index.wasm', '/index.data'].includes(pathname)) {
          response.writeHead(403).end('Resource is not part of the built-in preview');
          return;
        }
      }
      if (pathname === '/' || pathname === '/index.html') {
        const session = builtin ? this.builtinSession : this.session;
        if (
          url.searchParams.get('sessionToken') !== session?.sessionToken ||
          (builtin && url.searchParams.get('builtin') !== 'viewport-demo')
        ) {
          response.writeHead(403).end('Invalid preview capability');
          return;
        }
      }

      const assetPrefix = '/editor-assets/';
      if (pathname.startsWith(assetPrefix)) {
        if (!this.editorAssetsRoot) {
          response
            .writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' })
            .end('Editor assets not found');
          return;
        }
        serveFileFromRoot(this.editorAssetsRoot, pathname.slice(assetPrefix.length), response);
        return;
      }

      const projectAssetPrefix = '/project-assets/';
      if (pathname.startsWith(projectAssetPrefix)) {
        response.setHeader('Cross-Origin-Resource-Policy', 'same-origin');
        if (!project || url.searchParams.get('sessionToken') !== this.session?.sessionToken) {
          response.writeHead(403).end('Invalid Project preview capability');
          return;
        }
        const focusedPrefix = `${projectAssetPrefix}__focused-prepared/`;
        if (pathname.startsWith(focusedPrefix)) {
          const match = /^([a-f0-9]{32})\/(0|[1-9]\d*)$/u.exec(
            pathname.slice(focusedPrefix.length),
          );
          const focused = match ? this.focusedAssets.get(match[1]!) : undefined;
          const pinned = match ? focused?.assets[Number(match[2])] : undefined;
          if (pinned && focused && match) {
            // A staging file that changes after registration must fail closed,
            // never return bytes different from the admitted manifest.
            void readPinnedFocusedAsset(pinned).then(
              (bytes) => {
                if (this.focusedAssets.get(match[1]!) !== focused) {
                  response.writeHead(404).end('Prepared focused asset expired');
                  return;
                }
                response
                  .writeHead(200, {
                    'Content-Type':
                      MIME_TYPES[path.extname(pinned.source).toLowerCase()] ??
                      'application/octet-stream',
                    'Cache-Control': 'no-store',
                    'Content-Length': bytes.byteLength,
                  })
                  .end(bytes);
              },
              () => response.writeHead(404).end('Prepared focused asset changed or expired'),
            );
            return;
          }
          response.writeHead(404).end('Prepared focused asset not found');
          return;
        }
        const videoPrefix = `${projectAssetPrefix}__runtime-video/`;
        if (pathname.startsWith(videoPrefix)) {
          const match = /^([a-f0-9]{32})\/(manifest|0|[1-9]\d*)$/u.exec(
            pathname.slice(videoPrefix.length),
          );
          const video = match ? this.runtimeVideos.get(match[1]!) : undefined;
          if (video && match?.[2] === 'manifest') {
            response
              .writeHead(200, {
                'Content-Type': 'application/json; charset=utf-8',
                'Cache-Control': 'no-store',
              })
              .end(video.manifest);
            return;
          }
          const source = video?.sources[Number(match?.[2])];
          if (!source || !match) {
            response.writeHead(404).end('Prepared runtime video not found');
          } else if (Buffer.isBuffer(source.source)) {
            response
              .writeHead(200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' })
              .end(source.source);
          } else {
            try {
              if (
                realpathSync(source.source) !== source.source ||
                statSync(source.source).size !== source.byteSize
              )
                throw new Error('Prepared runtime video changed.');
              serveFileFromRoot(
                path.dirname(source.source),
                path.basename(source.source),
                response,
              );
            } catch {
              if (!response.headersSent)
                response.writeHead(404).end('Prepared runtime video expired');
              else response.destroy();
            }
          }
          return;
        }
        const preparedPrefix = `${projectAssetPrefix}__runtime-prepared/`;
        if (pathname.startsWith(preparedPrefix)) {
          const match = /^([a-f0-9]{32})\/(manifest|0|[1-9]\d*)$/u.exec(
            pathname.slice(preparedPrefix.length),
          );
          const generation = match ? this.runtimeAssets.get(match[1]!) : undefined;
          if (generation && match?.[2] === 'manifest') {
            response
              .writeHead(200, {
                'Content-Type': 'application/json; charset=utf-8',
                'Cache-Control': 'no-store',
              })
              .end(generation.manifest);
            return;
          }
          const source = generation?.sources[Number(match?.[2])];
          if (!source || !match) {
            response.writeHead(404).end('Prepared runtime asset not found');
          } else {
            try {
              if (
                realpathSync(source.source) !== source.source ||
                statSync(source.source).size !== source.byteSize
              )
                throw new Error('Prepared runtime asset changed.');
              serveFileFromRoot(
                path.dirname(source.source),
                path.basename(source.source),
                response,
              );
            } catch {
              if (!response.headersSent)
                response.writeHead(404).end('Prepared runtime asset expired');
              else response.destroy();
            }
          }
          return;
        }
        if (!this.projectRoot) {
          response
            .writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' })
            .end('Project asset root not set');
          return;
        }
        serveFileFromRoot(this.projectRoot, pathname.slice(projectAssetPrefix.length), response);
        return;
      }

      const relative = pathname === '/' ? 'index.html' : pathname.replace(/^\/+/, '');
      serveFileFromRoot(this.previewRoot, relative, response);
    });

    await new Promise<void>((resolve, reject) => {
      this.server?.once('error', reject);
      this.server?.listen(0, '127.0.0.1', () => resolve());
    });

    this.session = createSession(this.server);
    return this.session;
  }

  async stop(): Promise<void> {
    const server = this.server;
    this.server = null;
    this.session = null;
    this.builtinSession = null;
    this.startPromise = null;
    this.editorAssetsRoot = null;
    await Promise.all(
      [...this.runtimeAssets.keys()].map((token) =>
        this.releaseRuntimeArtifact(token).catch(() => undefined),
      ),
    );
    this.runtimeVideos.clear();
    this.projectGeneration++;
    await Promise.all(
      [...this.focusedAssets.keys()].map((token) =>
        this.releaseFocusedAssets(token).catch(() => undefined),
      ),
    );
    if (!server) return;
    await new Promise<void>((resolve) => server.close(() => resolve()));
  }
}

async function readPinnedFocusedAsset(asset: PinnedFocusedAsset): Promise<Buffer> {
  if ((await realpath(asset.source)) !== asset.source)
    throw new Error('Focused resource escaped its private staging directory.');
  const metadata = await stat(asset.source);
  if (!metadata.isFile() || metadata.size !== asset.resource.byteSize)
    throw new Error('Focused resource size changed.');
  const bytes = await readFile(asset.source);
  if (
    bytes.byteLength !== asset.resource.byteSize ||
    `sha256:${createHash('sha256').update(bytes).digest('hex')}` !== asset.resource.contentHash
  )
    throw new Error('Focused resource digest changed.');
  return bytes;
}

function safeRuntimeAssetPath(value: string): boolean {
  return (
    typeof value === 'string' &&
    value.length > 0 &&
    !value.startsWith('/') &&
    !value.includes('\\') &&
    !value.includes(':') &&
    value.split('/').every((part) => part.length > 0 && part !== '.' && part !== '..')
  );
}

function createSession(server: Server, builtin?: 'viewport-demo'): EnginePreviewSession {
  const address = server.address();
  if (!address || typeof address === 'string') {
    throw new Error('Engine preview server did not expose a TCP port.');
  }
  const origin = `http://${builtin ? 'localhost' : '127.0.0.1'}:${address.port}`;
  const sessionToken = randomBytes(24).toString('base64url');
  return {
    origin,
    sessionToken,
    url: `${origin}/?sessionToken=${encodeURIComponent(sessionToken)}${builtin ? '&builtin=viewport-demo' : ''}${!app.isPackaged && process.env.NOVELTEA_STAGE_DRAG_TRACE === '1' ? '&stageDragTrace=1' : ''}`,
  };
}

function serveFileFromRoot(root: string, relativePath: string, response: ServerResponse) {
  const resolvedRoot = realpathSync(root);
  const candidatePath = path.resolve(resolvedRoot, relativePath);
  const rootWithSep = resolvedRoot.endsWith(path.sep) ? resolvedRoot : `${resolvedRoot}${path.sep}`;
  if (candidatePath !== resolvedRoot && !candidatePath.startsWith(rootWithSep)) {
    response.writeHead(403).end('Forbidden');
    return;
  }
  if (!existsSync(candidatePath)) {
    response.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' }).end('Not found');
    return;
  }
  const filePath = realpathSync(candidatePath);
  if (filePath !== resolvedRoot && !filePath.startsWith(rootWithSep)) {
    response.writeHead(403).end('Forbidden');
    return;
  }
  const stat = statSync(filePath);
  if (!stat.isFile()) {
    response.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' }).end('Not found');
    return;
  }
  response.writeHead(200, {
    'Content-Type': MIME_TYPES[path.extname(filePath).toLowerCase()] ?? 'application/octet-stream',
    'Cache-Control': 'no-store',
    'Content-Length': stat.size,
  });
  // A Project switch or worker failure can revoke storage between stat and
  // open (or during a transfer). Terminate the HTTP response, not Electron.
  const stream = createReadStream(filePath);
  stream.on('error', (error) => response.destroy(error));
  response.on('close', () => stream.destroy());
  stream.pipe(response);
}

function resolvePreviewRoot(): string {
  if (app.isPackaged) {
    return path.join(process.resourcesPath, 'engine-preview');
  }

  const configuredRoot = process.env.NOVELTEA_ENGINE_PREVIEW_ROOT?.trim();
  if (configuredRoot) return path.resolve(configuredRoot);

  const cwd = process.cwd();
  const candidates = [
    path.resolve(cwd, '..', 'build', 'web-editor-preview', 'apps', 'editor_preview'),
    path.resolve(cwd, 'build', 'web-editor-preview', 'apps', 'editor_preview'),
    path.resolve(app.getAppPath(), '..', 'build', 'web-editor-preview', 'apps', 'editor_preview'),
  ];
  return (
    candidates.find((candidate) => existsSync(path.join(candidate, 'index.html'))) ?? candidates[0]!
  );
}

function resolveEditorAssetsRoot(): string | null {
  if (app.isPackaged) {
    const packagedRoot = path.join(process.resourcesPath, 'editor-assets');
    return existsSync(packagedRoot) && statSync(packagedRoot).isDirectory() ? packagedRoot : null;
  }

  const configuredRoot = process.env.NOVELTEA_EDITOR_ASSETS_ROOT?.trim();
  if (configuredRoot) {
    const resolved = path.resolve(configuredRoot);
    return existsSync(resolved) && statSync(resolved).isDirectory() ? resolved : null;
  }

  const cwd = process.cwd();
  const candidates = [
    path.resolve(cwd, 'assets'),
    path.resolve(cwd, 'editor', 'assets'),
    path.resolve(app.getAppPath(), 'assets'),
    path.resolve(app.getAppPath(), 'editor', 'assets'),
  ];
  return (
    candidates.find((candidate) => existsSync(candidate) && statSync(candidate).isDirectory()) ??
    null
  );
}
