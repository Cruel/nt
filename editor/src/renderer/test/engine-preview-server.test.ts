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

  it('serves runtime preparation files from project and native overlays without exposing absolute paths', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-preview-server-'));
    const overlay = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-native-preview-'));
    temporaryRoots.push(root, overlay);
    fs.writeFileSync(path.join(root, 'index.html'), '<!doctype html><title>Preview</title>');
    fs.mkdirSync(path.join(root, 'assets'), { recursive: true });
    fs.writeFileSync(path.join(root, 'assets', 'photo.png'), 'image-content');
    fs.mkdirSync(path.join(root, 'licenses'), { recursive: true });
    fs.writeFileSync(path.join(root, 'licenses', 'attribution.txt'), 'notice-content');
    const shaderRoot = path.join(root, '.noveltea', 'build');
    fs.mkdirSync(path.join(shaderRoot, 'shaders'), { recursive: true });
    fs.writeFileSync(path.join(shaderRoot, 'shaders', 'native.bin'), 'shader-binary');
    fs.writeFileSync(path.join(overlay, 'dirty.lua'), 'dirty-working-content');
    process.env.NOVELTEA_ENGINE_PREVIEW_ROOT = root;

    const server = new EnginePreviewServer();
    servers.push(server);
    server.setProjectFilePath(path.join(root, 'project.yaml'));
    const session = await server.getSession();
    const assets = await server.registerRuntimeAssets({
      fileEntries: [
        { source: path.join(root, 'assets', 'photo.png'), packagePath: 'images/photo.png' },
        { source: path.join(overlay, 'dirty.lua'), packagePath: 'scripts/dirty.lua' },
        {
          source: path.join(root, 'licenses', 'attribution.txt'),
          packagePath: 'licenses/attribution.txt',
        },
      ],
      shaderAssetRoot: shaderRoot,
      requiredShaderBinaryPaths: ['shaders/native.bin'],
    });

    expect(assets).toHaveLength(4);
    for (const asset of assets) {
      expect(asset.sourcePath).toMatch(/^__runtime-prepared\/[a-f0-9]+\/\d+$/);
      expect(asset.sourcePath).not.toContain(root);
      expect(asset.sourcePath).not.toContain(overlay);
    }
    expect(assets.map((asset) => asset.runtimePath)).toEqual([
      'images/photo.png',
      'scripts/dirty.lua',
      'licenses/attribution.txt',
      'shaders/native.bin',
    ]);
    expect(
      await (
        await fetch(
          `${session.origin}/project-assets/${assets[0]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).text(),
    ).toBe('image-content');
    expect(
      await (
        await fetch(
          `${session.origin}/project-assets/${assets[1]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).text(),
    ).toBe('dirty-working-content');
    expect(
      await (
        await fetch(
          `${session.origin}/project-assets/${assets[2]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).text(),
    ).toBe('notice-content');
    expect(
      await (
        await fetch(
          `${session.origin}/project-assets/${assets[3]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).text(),
    ).toBe('shader-binary');

    server.setProjectFilePath(path.join(root, 'project.yaml'));
    expect(
      (
        await fetch(
          `${session.origin}/project-assets/${assets[0]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).status,
    ).toBe(200);

    fs.rmSync(overlay, { recursive: true, force: true });
    expect(
      (
        await fetch(
          `${session.origin}/project-assets/${assets[1]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).status,
    ).toBe(404);

    server.setProjectFilePath(path.join(overlay, 'project.yaml'));
    expect(
      (
        await fetch(
          `${session.origin}/project-assets/${assets[0]!.sourcePath}?sessionToken=${session.sessionToken}`,
        )
      ).status,
    ).toBe(403);
  });

  it('rejects unsafe runtime destinations and non-absolute source files', async () => {
    const server = new EnginePreviewServer();
    servers.push(server);
    server.setProjectFilePath('/tmp/preview-project/project.yaml');
    await expect(
      server.registerRuntimeAssets({
        fileEntries: [{ source: '/tmp/asset.png', packagePath: '../escape.png' }],
        requiredShaderBinaryPaths: [],
      }),
    ).rejects.toThrow(/runtime asset path/i);
    await expect(
      server.registerRuntimeAssets({
        fileEntries: [{ source: 'asset.png', packagePath: 'assets/asset.png' }],
        requiredShaderBinaryPaths: [],
      }),
    ).rejects.toThrow(/absolute/i);
  });

  it('does not register files from a Project that switches during asynchronous admission', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-preview-switch-'));
    temporaryRoots.push(root);
    const source = path.join(root, 'asset.png');
    fs.writeFileSync(source, 'asset');
    const server = new EnginePreviewServer();
    servers.push(server);
    server.setProjectFilePath(path.join(root, 'project.yaml'));
    const registering = server.registerRuntimeAssets({
      fileEntries: [{ source, packagePath: 'images/asset.png' }],
      requiredShaderBinaryPaths: [],
    });
    server.setProjectFilePath(path.join(root, 'other', 'project.yaml'));
    await expect(registering).rejects.toThrow(/Project changed during asset registration/);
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
