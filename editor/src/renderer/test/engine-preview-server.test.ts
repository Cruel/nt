import fs from 'node:fs';
import { createHash } from 'node:crypto';
import os from 'node:os';
import path from 'node:path';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';

vi.mock('electron', () => ({
  app: {
    isPackaged: false,
    getAppPath: () => process.cwd(),
  },
}));

import { EnginePreviewServer } from '../../main/engine-preview-server';
import type { NativePreviewResourceManifestEntry } from '../../shared/focused-preview-contracts';

const temporaryRoots: string[] = [];
const servers: EnginePreviewServer[] = [];
const originalPreviewRoot = process.env.NOVELTEA_ENGINE_PREVIEW_ROOT;

afterEach(async () => {
  await Promise.all(servers.splice(0).map((server) => server.stop()));
  for (const root of temporaryRoots.splice(0)) fs.rmSync(root, { recursive: true, force: true });
  if (originalPreviewRoot === undefined) delete process.env.NOVELTEA_ENGINE_PREVIEW_ROOT;
  else process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = originalPreviewRoot;
});

describe('EnginePreviewServer', () => {
  it('isolates the built-in scene from Project assets and keeps both capabilities independent', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-preview-builtin-'));
    const project = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-preview-project-'));
    temporaryRoots.push(root, project);
    fs.writeFileSync(path.join(root, 'index.html'), '<!doctype html><title>Preview</title>');
    fs.writeFileSync(path.join(project, 'private.txt'), 'private Project bytes');
    process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;
    const server = new EnginePreviewServer();
    servers.push(server);
    const builtin = await server.getBuiltinSession('viewport-demo');
    expect((await fetch(builtin.url)).status).toBe(200);
    server.setProjectFilePath(path.join(project, 'project.yaml'));
    const active = await server.getSession();
    expect(builtin.origin).not.toBe(active.origin);
    expect(new URL(builtin.origin).port).toBe(new URL(active.origin).port);
    expect(builtin.sessionToken).not.toBe(active.sessionToken);
    const asset = (origin: string, token: string) =>
      fetch(`${origin}/project-assets/private.txt?sessionToken=${token}`);
    expect(await (await asset(active.origin, active.sessionToken)).text()).toBe(
      'private Project bytes',
    );
    expect((await asset(active.origin, builtin.sessionToken)).status).toBe(403);
    expect((await asset(builtin.origin, active.sessionToken)).status).toBe(403);
    expect((await fetch(`${active.origin}/project-assets/private.txt`)).status).toBe(403);
    expect(await server.getBuiltinSession('viewport-demo')).toEqual(builtin);
    expect(await server.reload()).toEqual(active);
    server.setProjectFilePath(path.join(project, 'project.yaml'), 'reopened-session');
    const reopened = await server.getSession();
    expect(reopened.sessionToken).not.toBe(active.sessionToken);
    expect((await asset(active.origin, active.sessionToken)).status).toBe(403);
    expect(await (await asset(reopened.origin, reopened.sessionToken)).text()).toBe(
      'private Project bytes',
    );
    expect((await fetch(builtin.origin + '/editor-assets/file.png')).status).toBe(403);
    server.setProjectFilePath(null);
    expect((await asset(reopened.origin, reopened.sessionToken)).status).toBe(403);
    expect((await asset(active.origin, active.sessionToken)).status).toBe(403);
    expect(await server.getBuiltinSession('viewport-demo')).toEqual(builtin);
    expect((await fetch(builtin.url)).status).toBe(200);
  });

  it('keeps the shared session stable when one preview iframe reloads', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-preview-server-'));
    temporaryRoots.push(root);
    fs.writeFileSync(path.join(root, 'index.html'), '<!doctype html><title>Preview</title>');
    process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;

    const server = new EnginePreviewServer();
    servers.push(server);
    const initial = await server.getSession();

    await expect(server.reload()).resolves.toEqual(initial);
    await expect(server.getSession()).resolves.toEqual(initial);
  });

  it('serves demanded video bytes only for the active Project generation', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-video-server-'));
    temporaryRoots.push(root);
    fs.writeFileSync(path.join(root, 'index.html'), '<!doctype html><title>Preview</title>');
    process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;
    const server = new EnginePreviewServer();
    servers.push(server);
    const project = path.join(root, 'project.yaml');
    server.setProjectFilePath(project, 'current');
    const session = await server.getSession();
    const sourcePath = path.join(root, 'opaque.webm');
    fs.writeFileSync(sourcePath, 'clip');
    const key = 'a'.repeat(64);
    const runtimePath = `assets/.prepared-media/${key}/opaque.webm`;
    const sha256 = 'sha256:' + createHash('sha256').update('clip').digest('hex');
    const options = {
      projectSessionId: 'current',
      preparedVideo: { assetId: 'clip' },
      files: [{ runtimePath, sourcePath, sha256, byteSize: 4 }],
    };
    const token = await server.registerRuntimeVideo(options);
    const resource = (name: string) =>
      fetch(
        `${session.origin}/project-assets/__runtime-video/${token}/${name}?sessionToken=${session.sessionToken}`,
      );
    const manifest = await (await resource('manifest')).json();
    expect(manifest.files).toEqual([
      { runtimePath, sourcePath: `__runtime-video/${token}/0`, sha256, byteSize: 4 },
    ]);
    expect(JSON.stringify(manifest)).not.toContain(root);
    expect(await (await resource('0')).text()).toBe('clip');
    expect(server.activePreparedMediaKeys()).toContain(key);
    const registering = server.registerRuntimeVideo(options);
    server.setProjectFilePath(project, 'replacement');
    await expect(registering).rejects.toThrow();
    expect(server.activePreparedMediaKeys()).not.toContain(key);
    expect((await resource('0')).status).toBe(403);
  });

  it('delivers independently leased runtime bytes and revokes only released handles', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-preview-server-'));
    temporaryRoots.push(root);
    fs.writeFileSync(path.join(root, 'index.html'), '<!doctype html><title>Preview</title>');
    process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;
    const server = new EnginePreviewServer();
    servers.push(server);
    server.setProjectFilePath(path.join(root, 'project.yaml'), 'current');
    const session = await server.getSession();
    const expectedGeneration = server.captureFocusedGeneration('current');
    const prepare = (name: string, text: string) => {
      const staging = path.join(root, name);
      fs.mkdirSync(path.join(staging, 'resources', 'scripts'), { recursive: true });
      const gameplay = '{"project":{"name":"' + name + '"}}';
      const sha = (bytes: string) => 'sha256:' + createHash('sha256').update(bytes).digest('hex');
      fs.writeFileSync(path.join(staging, 'gameplay.json'), gameplay);
      fs.writeFileSync(path.join(staging, 'resources', 'scripts', 'dirty.lua'), text);
      const manifestPath = path.join(staging, 'manifest.json');
      fs.writeFileSync(
        manifestPath,
        JSON.stringify({
          gameplayPath: 'gameplay.json',
          gameplaySha256: sha(gameplay),
          gameplayByteSize: Buffer.byteLength(gameplay),
          shaderMetadataPath: null,
          files: [
            {
              runtimePath: 'scripts/dirty.lua',
              sha256: sha(text),
              byteSize: Buffer.byteLength(text),
            },
          ],
        }),
      );
      const release = vi.fn(async () => {
        fs.rmSync(staging, { recursive: true, force: true });
      });
      return {
        projectSessionId: 'current',
        expectedGeneration,
        lease: {
          status: 'prepared' as const,
          leaseId: name,
          artifactId: name,
          diagnosticCount: 0,
          diagnosticsPath: path.join(staging, 'diagnostics.json'),
          root: staging,
          manifestPath,
          sourceFingerprint: sha(gameplay),
          diagnostics: [],
        },
        release,
      };
    };
    const first = prepare('saved', 'saved bytes');
    const second = prepare('dirty', 'dirty bytes');
    const a = await server.registerRuntimeArtifact(first);
    const b = await server.registerRuntimeArtifact(second);
    expect(a).not.toBe(b);
    const resource = (token: string, relative: string, sessionToken = session.sessionToken) =>
      fetch(
        `${session.origin}/project-assets/__runtime-prepared/${token}/${relative}?sessionToken=${sessionToken}`,
      );
    const manifest = await (await resource(a, 'manifest')).json();
    expect(manifest.gameplay).toMatchObject({
      runtimePath: 'editor-compiled-project.json',
      sourcePath: `__runtime-prepared/${a}/0`,
    });
    expect(JSON.stringify(manifest)).not.toContain(root);
    expect(await (await resource(a, '0')).text()).toContain('saved');
    expect(await (await resource(a, '1')).text()).toBe('saved bytes');
    expect(await (await resource(b, '1')).text()).toBe('dirty bytes');
    expect((await resource(a, '1', 'wrong')).status).toBe(403);
    expect((await resource(a, '2')).status).toBe(404);
    expect(await server.releaseRuntimeArtifact(a, 'wrong')).toBe(false);
    expect(await server.releaseRuntimeArtifact(a, 'current')).toBe(true);
    expect(first.release).toHaveBeenCalledTimes(1);
    expect((await resource(a, 'manifest')).status).toBe(404);
    expect(await (await resource(b, '1')).text()).toBe('dirty bytes');
    server.setProjectFilePath(path.join(root, 'project.yaml'), 'other');
    expect(second.release).toHaveBeenCalledTimes(1);
    expect((await resource(b, '1')).status).toBe(403);
  });

  it('rejects unsafe artifact paths and a Project switch during registration', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-runtime-switch-'));
    temporaryRoots.push(root);
    const server = new EnginePreviewServer();
    servers.push(server);
    server.setProjectFilePath(path.join(root, 'project.yaml'), 'current');
    const manifestPath = path.join(root, 'manifest.json');
    const sha256 = 'sha256:' + 'a'.repeat(64);
    const manifest = {
      gameplayPath: 'gameplay.json',
      gameplaySha256: sha256,
      gameplayByteSize: 1,
      shaderMetadataPath: null,
      files: [{ runtimePath: '../escape.png', sha256, byteSize: 1 }],
    };
    fs.writeFileSync(manifestPath, JSON.stringify(manifest));
    const options = {
      projectSessionId: 'current',
      expectedGeneration: server.captureFocusedGeneration('current'),
      lease: {
        status: 'prepared' as const,
        leaseId: 'lease',
        artifactId: 'artifact',
        diagnosticCount: 0,
        diagnosticsPath: path.join(root, 'diagnostics.json'),
        root,
        manifestPath,
        sourceFingerprint: sha256,
        diagnostics: [],
      },
      release: vi.fn(async () => {}),
    };
    await expect(server.registerRuntimeArtifact(options)).rejects.toThrow(/runtime asset path/i);
    await expect(
      server.registerRuntimeArtifact({ ...options, lease: { ...options.lease, root: 'relative' } }),
    ).rejects.toThrow(/artifact root/i);
    manifest.files = [];
    fs.writeFileSync(manifestPath, JSON.stringify(manifest));
    const registering = server.registerRuntimeArtifact(options);
    server.setProjectFilePath(path.join(root, 'other', 'project.yaml'), 'other');
    await expect(registering).rejects.toThrow(/Project/);
  });

  it('serves only pinned focused bytes and revokes registrations on Project rotation', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-focused-preview-server-'));
    const staging = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-focused-preview-staging-'));
    temporaryRoots.push(root, staging);
    fs.writeFileSync(path.join(root, 'index.html'), '<!doctype html><title>Preview</title>');
    fs.mkdirSync(path.join(staging, 'resources', 'scripts'), { recursive: true });
    const source = path.join(staging, 'resources', 'scripts', 'dirty.lua');
    const bytes = 'return "unsaved"';
    fs.writeFileSync(source, bytes);
    process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;
    const server = new EnginePreviewServer();
    servers.push(server);
    server.setProjectFilePath(path.join(root, 'project.yaml'), 'current');
    const session = await server.getSession();
    const expectedGeneration = server.captureFocusedGeneration('current');
    const resource: NativePreviewResourceManifestEntry = {
      resourceId: 'source:scripts/dirty.lua',
      sourceKind: 'project-source',
      logicalPath: 'project:/scripts/dirty.lua',
      contentHash: `sha256:${createHash('sha256').update(bytes).digest('hex')}`,
      byteSize: Buffer.byteLength(bytes),
      kind: 'lua',
    };
    const options = {
      projectSessionId: 'current',
      expectedGeneration,
      privateRoot: staging,
      resources: [resource],
    };
    const registering = await server.registerFocusedAssets(options);
    const relative = registering.fetchPaths[resource.resourceId]!;
    expect(relative).toMatch(/^__focused-prepared\/[a-f0-9]{32}\/0$/);
    const fetchPinned = (token = session.sessionToken) =>
      fetch(`${session.origin}/project-assets/${relative}?sessionToken=${token}`);
    expect(await (await fetchPinned()).text()).toBe(bytes);
    fs.writeFileSync(source, 'x'.repeat(bytes.length));
    expect((await fetchPinned()).status).toBe(404);
    await expect(server.registerFocusedAssets(options)).rejects.toThrow(/digest changed/);
    server.setProjectFilePath(path.join(root, 'project.yaml'), 'next');
    expect((await fetchPinned()).status).toBe(403);
    const next = await server.getSession();
    expect((await fetchPinned(next.sessionToken)).status).toBe(404);
    await expect(server.registerFocusedAssets(options)).rejects.toThrow(/not active/);
  });
});
