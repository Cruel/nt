import { mkdtemp, mkdir, writeFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { parse, stringify } from 'yaml';
import { readFile } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';
import { describe, it, expect, vi } from 'vite-plus/test';
import { chromium, type Browser, type Page } from 'playwright';
import { EnginePreviewServer } from '../../main/engine-preview-server';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import { NativeEditorSessionController } from '../../main/services/native-editor-session-controller';
import { NativeEditorProjectHandoff } from '../../main/services/native-editor-project-handoff';
import { createNativeEditorProject } from '../../main/services/native-editor-project-create';
import { compiledProjectWireSchema } from '../../shared/project-schema/compiled-project';
import { exportSavedRuntimePackage } from '../../main/services/native-saved-export';

vi.mock('electron', () => ({
  app: { isPackaged: false, getAppPath: () => process.cwd() },
}));

// Optional V1 browser witness, with the actual native preview build.
// Two independent iframes use the production server and the current
// handle-only message. No compiled object or resource payload crosses IPC.
async function browserPlayWitness(
  root: string,
  id: string,
  page: Page,
  server: EnginePreviewServer,
) {
  server.setProjectFilePath(path.join(root, 'project.yaml'), id);
  const session = await server.getSession();
  const host = session.origin + '/__runtime-witness-host';
  page.on('pageerror', (error) => console.error('Play witness page:', error.message));
  page.on('console', (message) => {
    if (message.type() === 'error' || message.type() === 'warning')
      console.error('Play witness browser:', message.text());
  });
  page.on('requestfailed', (request) =>
    console.error('Play witness fetch:', request.url(), request.failure()?.errorText),
  );
  await page.route(host, (route) =>
    route.fulfill({
      contentType: 'text/html',
      headers: {
        'Cross-Origin-Opener-Policy': 'same-origin',
        'Cross-Origin-Embedder-Policy': 'require-corp',
      },
      body: `<!doctype html><html><body><script>
      window.ports = {};
      window.messages = {};
      window.addEventListener('message', event => {
        const frame = [...document.querySelectorAll('iframe')].find(f => f.contentWindow === event.source);
        if (!frame || event.origin !== ${JSON.stringify(session.origin)} ||
            event.data?.type !== 'noveltea-preview-hello' ||
            event.data.sessionToken !== ${JSON.stringify(session.sessionToken)} || window.ports[frame.id]) return;
        const channel = new MessageChannel();
        window.ports[frame.id] = channel.port1;
        window.messages[frame.id] = [];
        channel.port1.onmessage = e => window.messages[frame.id].push(e.data);
        frame.contentWindow.postMessage({type:'noveltea-preview-connect',version:1,
          sessionToken:${JSON.stringify(session.sessionToken)}}, event.origin, [channel.port2]);
      });
    </script></body></html>`,
    }),
  );
  await page.goto(host);
  const mount = async (name: string) => {
    await page.evaluate(
      ({ name, url }) => {
        const iframe = document.createElement('iframe');
        iframe.id = name;
        iframe.width = '640';
        iframe.height = '360';
        iframe.allow = 'cross-origin-isolated';
        iframe.src = url;
        document.body.append(iframe);
      },
      { name, url: session.url },
    );
    await page.waitForFunction(
      (name) => {
        const host = window as unknown as { messages: Record<string, { type: string }[]> };
        return host.messages[name]?.some((message) => message.type === 'ready');
      },
      name,
      { timeout: 20_000 },
    );
  };
  const command = async (name: string, message: Record<string, unknown>) => {
    await page.evaluate(
      ({ name, message }) => {
        const host = window as unknown as { ports: Record<string, MessagePort> };
        host.ports[name]!.postMessage({ version: 1, ...message });
      },
      { name, message },
    );
    const result = await page.waitForFunction(
      ({ name, requestId }) => {
        const host = window as unknown as { messages: Record<string, Record<string, unknown>[]> };
        return host.messages[name]?.find(
          (value) => value.type === 'command-result' && value.requestId === requestId,
        );
      },
      { name, requestId: message.requestId },
      { timeout: 60_000 },
    );
    expect(await result.jsonValue(), 'Actual WASM preview command').toMatchObject({ ok: true });
  };
  const verify = async (name: string, lease: { manifestPath: string }) => {
    const manifest = JSON.parse(await readFile(lease.manifestPath, 'utf8')) as {
      gameplaySha256: string;
      gameplayByteSize: number;
      files: { runtimePath: string; sha256: string; byteSize: number }[];
    };
    const frame =
      page.frames().find((frame) => frame.name() === name) ??
      (await page
        .locator('#' + name)
        .elementHandle()
        .then((element) => element?.contentFrame()));
    if (!frame) throw new Error('Preview iframe unavailable.');
    const entries = [
      {
        runtimePath: 'editor-compiled-project.json',
        sha256: manifest.gameplaySha256,
        byteSize: manifest.gameplayByteSize,
      },
      ...manifest.files,
    ];
    const verified = await frame.evaluate(async (entries) => {
      const module = (
        globalThis as unknown as { Module: { FS: { readFile(path: string): Uint8Array } } }
      ).Module;
      const results = [];
      for (const entry of entries) {
        const bytes = module.FS.readFile('/assets/project/' + entry.runtimePath);
        const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', new Uint8Array(bytes)));
        const hash =
          'sha256:' + Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('');
        results.push({ runtimePath: entry.runtimePath, byteSize: bytes.byteLength, sha256: hash });
      }
      return results;
    }, entries);
    expect(verified).toEqual(entries);
  };
  return { mount, command, verify };
}

describe.skipIf(!process.env.NOVELTEA_AUTHORING_NODE_ADDON)(
  'production native Test and runtime package on runnable starter',
  () => {
    it('builds and runs a valid authored Test with no legacy Workspace or material fallback', async () => {
      const parent = await mkdtemp(path.join(tmpdir(), 'native-editor-smoke-'));
      const root = path.join(parent, 'starter');
      const sessions = new ActiveProjectSessionService();
      const testProgress: import('../../shared/editor-tooling').NativeTestProgress[] = [];
      const handoff = new NativeEditorProjectHandoff(sessions, () => {
        const bridge = new NativeAuthoringSessionBridge(sessions, {
          addonPath: process.env.NOVELTEA_AUTHORING_NODE_ADDON!,
          workerScript: path.resolve(
            process.cwd(),
            'dist-electron/authoring-worker/native-authoring-worker.cjs',
          ),
        });
        return new NativeEditorSessionController(
          sessions,
          bridge,
          new NativeAuthoringWorkingProject(bridge),
          undefined,
          { publishTestProgress: (event) => testProgress.push(event) },
        );
      });
      let browser: Browser | undefined;
      let previewServer: EnginePreviewServer | undefined;
      try {
        const created = await createNativeEditorProject({
          projectName: 'Native Run',
          projectDirectory: root,
        });
        expect(created.success, created.error).toBe(true);
        const manifestPath = path.join(root, 'project.yaml');
        const manifest = parse(await readFile(manifestPath, 'utf8')) as Record<string, unknown>;
        manifest.entrypoint = { kind: 'room', id: 'native-room' };
        await writeFile(manifestPath, stringify(manifest));
        await mkdir(path.join(root, 'records/rooms'), { recursive: true });
        await writeFile(
          path.join(root, 'records/rooms/native-room.yaml'),
          stringify({
            id: 'native-room',
            label: 'Native Room',
            data: {
              displayName: 'Native Room',
              stages: [
                {
                  inline: {
                    nodes: [
                      {
                        id: 'camera',
                        camera: {
                          projection: 'canvas-2d',
                          referenceSize: [1920, 1080],
                          containment: { x: 0, y: 0, width: 1920, height: 1080 },
                        },
                      },
                    ],
                  },
                },
              ],
            },
          }).replace(/^(\s*)y:/gmu, '$1"y":'),
        );
        await mkdir(path.join(root, 'records/tests'), { recursive: true });
        await writeFile(
          path.join(root, 'records/tests/native-smoke.yaml'),
          stringify({
            id: 'native-smoke',
            label: 'Native Smoke',
            data: {
              displayName: 'Native Smoke',
              steps: [{ id: 'start', input: 'tick', label: 'Start' }],
            },
          }),
        );
        const opened = await handoff.open(root);
        const diagnostics = opened.success
          ? ''
          : spawnSync(
              resolveNovelTeaCliPath(),
              ['--no-daemon', '--json', '--project', root, 'validate'],
              { encoding: 'utf8' },
            ).stdout;
        expect(opened.success, `${JSON.stringify(opened)}; validate: ${diagnostics}`).toBe(true);
        const id = opened.projectSessionId!;
        expect('requireActiveWorkspace' in sessions).toBe(false);
        const native = handoff.current()!;
        const savedRevision = opened.nativeWorkingRevision!;
        const savedValidation = await native.validate(id, savedRevision, true);
        expect(savedValidation, JSON.stringify(savedValidation)).toMatchObject({
          success: true,
          validationStatus: 'complete',
          compiledEligible: true,
          workingRevision: savedRevision,
        });
        expect(savedValidation).not.toHaveProperty('prediction');
        const savedPrediction = await native.validate(
          id,
          savedRevision,
          true,
          savedRevision,
          undefined,
          true,
        );
        expect(savedPrediction).toMatchObject({
          success: true,
          projectionId: savedValidation.projectionId,
          prediction: { derived: true, readOnly: true, slices: expect.any(Array) },
        });
        expect(savedPrediction).not.toHaveProperty('compiledProject');
        const prepared = await native.prepareRuntime(id, opened.nativeWorkingRevision!, 'glsl-330');
        expect(prepared, JSON.stringify(prepared)).toMatchObject({ status: 'prepared' });
        if (prepared.status !== 'prepared') return;
        // Compare native working preparation with the *same native-admitted*
        // clean export path and a reference-independent runtime expectation.
        const readGameplay = async (lease: typeof prepared.lease) =>
          compiledProjectWireSchema.parse(
            JSON.parse(await readFile(path.join(lease.root, 'gameplay.json'), 'utf8')),
          );
        const savedGameplay = await readGameplay(prepared.lease);
        expect(savedGameplay.project.name).toBe('Native Run');
        expect(savedGameplay.definitions.rooms).toEqual(
          expect.arrayContaining([expect.objectContaining({ id: 'native-room' })]),
        );
        const report = await native.runTest(id, opened.nativeWorkingRevision!, 'native-smoke');
        expect(report, JSON.stringify(report)).toMatchObject({
          ok: true,
          report: { id: 'native-smoke', passed: true },
        });
        expect(testProgress).toEqual([
          {
            projectSessionId: id,
            workingRevision: opened.nativeWorkingRevision,
            requestedTestId: 'native-smoke',
            testId: 'native-smoke',
            completed: 0,
            total: 1,
          },
          {
            projectSessionId: id,
            workingRevision: opened.nativeWorkingRevision,
            requestedTestId: 'native-smoke',
            testId: null,
            completed: 1,
            total: 1,
          },
        ]);
        expect((await native.prepareCleanExport(id)).project.id).toBe('native-run');
        const nativePreflight = await native.assessCleanExport(
          id,
          opened.nativeWorkingRevision!,
          null,
        );
        expect(nativePreflight.status).toBe('prepared');
        expect(nativePreflight).toMatchObject({
          assessment: { manifestPreview: { projectName: 'Native Run' } },
        });
        expect(nativePreflight).not.toHaveProperty('artifact');
        expect(nativePreflight).not.toHaveProperty('assessment.compiledProject');
        const nativePackagePath = path.join(parent, 'native-editor-export.ntpkg');
        const authorize = await native.prepareCleanExportFence(id, opened.nativeWorkingRevision!);
        const nativePackage = await exportSavedRuntimePackage(
          root,
          nativePackagePath,
          true,
          authorize,
        );
        expect(nativePackage).toMatchObject({
          success: true,
          manifest: expect.any(Object),
          checksums: expect.any(Object),
        });
        const original = await readFile(nativePackagePath);
        expect(original.length).toBeGreaterThan(0);
        const standalonePath = path.join(parent, 'standalone.ntpkg');
        const standalone = spawnSync(
          resolveNovelTeaCliPath(),
          [
            '--json',
            '--no-daemon',
            '--project',
            root,
            'package',
            'export',
            '--output',
            standalonePath,
            '--allow-localization-warnings',
          ],
          { encoding: 'utf8' },
        );
        expect(standalone.status, standalone.stdout + standalone.stderr).toBe(0);
        expect(JSON.parse(standalone.stdout).native.checksums).toEqual(nativePackage.checksums);
        await expect(
          exportSavedRuntimePackage(root, nativePackagePath, true, async () => {
            throw new Error('superseded export');
          }),
        ).rejects.toThrow('superseded export');
        expect(await readFile(nativePackagePath)).toEqual(original);
        const warm = await native.prepareRuntime(id, opened.nativeWorkingRevision!, 'glsl-330');
        expect(warm.status).toBe('prepared');
        if (warm.status === 'prepared') {
          expect(warm.lease.artifactId).toBe(prepared.lease.artifactId);
          expect(warm.lease.leaseId).not.toBe(prepared.lease.leaseId);
          await warm.release();
        }
        let browserWitness: Awaited<ReturnType<typeof browserPlayWitness>> | undefined;
        let savedBrowserLease: typeof prepared.lease | undefined;
        let savedBrowserHandle: string | undefined;
        if (process.env.NOVELTEA_PLAY_WASM_WITNESS === '1') {
          browser = await chromium.launch({
            headless: true,
            args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader'],
          });
          previewServer = new EnginePreviewServer();
          browserWitness = await browserPlayWitness(
            root,
            id,
            await browser.newPage(),
            previewServer,
          );
          const lease = await native.prepareRuntime(id, opened.nativeWorkingRevision!, 'essl-300');
          if (lease.status !== 'prepared') throw new Error(JSON.stringify(lease));
          savedBrowserLease = lease.lease;
          savedBrowserHandle = await previewServer.registerRuntimeArtifact({
            projectSessionId: id,
            expectedGeneration: previewServer.captureFocusedGeneration(id),
            lease: lease.lease,
            release: lease.release,
          });
          await browserWitness.mount('saved');
          await browserWitness.command('saved', {
            type: 'runtime-load-compiled-project',
            requestId: 'saved-load',
            artifactHandle: savedBrowserHandle,
          });
          await browserWitness.command('saved', {
            type: 'runtime-request-debug-snapshot',
            requestId: 'saved-snapshot',
          });
          await browserWitness.verify('saved', savedBrowserLease);
        }

        // Native editor admission must use acknowledged dirty content for
        // Preview/Tests without silently falling back to the saved manifest.
        const dirty = await native.applyRevisionedPatches(id, opened.nativeWorkingRevision!, [
          { op: 'replace', path: '/project/name', value: 'Unsaved Native Preview' },
        ]);
        expect(dirty.accepted, dirty.error).toBe(true);
        const dirtyRevision = dirty.workingRevision;
        const dirtyPrediction = await native.validate(
          id,
          dirtyRevision,
          true,
          dirtyRevision,
          undefined,
          true,
        );
        expect(dirtyPrediction).toMatchObject({
          success: true,
          validationStatus: 'complete',
          workingRevision: dirtyRevision,
          prediction: savedPrediction.prediction,
        });
        expect(dirtyPrediction.projectionId).not.toBe(savedPrediction.projectionId);
        const dirtyPreview = await native.prepareRuntime(id, dirtyRevision, 'glsl-330');
        expect(dirtyPreview.status).toBe('prepared');
        if (dirtyPreview.status === 'prepared') {
          expect((await readGameplay(dirtyPreview.lease)).project.name).toBe(
            'Unsaved Native Preview',
          );
          expect((await readGameplay(prepared.lease)).project.name).toBe('Native Run');
          await dirtyPreview.release();
        }
        if (browserWitness && previewServer && savedBrowserLease && savedBrowserHandle) {
          const lease = await native.prepareRuntime(id, dirtyRevision, 'essl-300');
          if (lease.status !== 'prepared') throw new Error(JSON.stringify(lease));
          const dirtyHandle = await previewServer.registerRuntimeArtifact({
            projectSessionId: id,
            expectedGeneration: previewServer.captureFocusedGeneration(id),
            lease: lease.lease,
            release: lease.release,
          });
          await browserWitness.mount('dirty');
          await browserWitness.command('dirty', {
            type: 'runtime-load-compiled-project',
            requestId: 'dirty-load',
            artifactHandle: dirtyHandle,
          });
          await browserWitness.command('dirty', {
            type: 'runtime-request-debug-snapshot',
            requestId: 'dirty-snapshot',
          });
          expect((await readGameplay(lease.lease)).project.name).toBe('Unsaved Native Preview');
          await browserWitness.verify('dirty', lease.lease);
          await browserWitness.verify('saved', savedBrowserLease);
          expect(await previewServer.releaseRuntimeArtifact(savedBrowserHandle, id)).toBe(true);
          // Once loaded, the original iframe owns its WASM resources and
          // remains playable even after the loopback capability is revoked.
          await browserWitness.command('saved', {
            type: 'runtime-request-debug-snapshot',
            requestId: 'saved-after-release',
          });
          await browserWitness.verify('dirty', lease.lease);
          await previewServer.releaseRuntimeArtifact(dirtyHandle, id);
        }
        await prepared.release();
        expect(await readFile(manifestPath, 'utf8')).not.toContain('Unsaved Native Preview');
        expect(await native.runTest(id, dirtyRevision, 'native-smoke')).toMatchObject({
          ok: true,
          report: { id: 'native-smoke', passed: true },
        });
        await expect(native.prepareCleanExportFence(id, dirtyRevision)).rejects.toThrow(
          /Save or resolve/,
        );
        await expect(
          native.prepareRuntime(id, opened.nativeWorkingRevision!, 'glsl-330'),
        ).rejects.toThrow(/Stale native runtime preparation revision/);

        // A Test-only edit changes the working generation, but must not
        // rebuild compatible gameplay or alter its derived prediction.
        const testOnly = await native.applyRevisionedPatches(id, dirtyRevision, [
          { op: 'replace', path: '/tests/native-smoke/data/steps/0/label', value: 'Edited Start' },
        ]);
        expect(testOnly.accepted, testOnly.error).toBe(true);
        const testRevision = testOnly.workingRevision;
        const testPrediction = await native.validate(
          id,
          testRevision,
          true,
          testRevision,
          undefined,
          true,
        );
        expect(testPrediction).toMatchObject({
          success: true,
          workingRevision: testRevision,
          prediction: dirtyPrediction.prediction,
        });
        expect(testPrediction.projectionId).not.toBe(dirtyPrediction.projectionId);
        const testOnlyPlay = await native.prepareRuntime(id, testRevision, 'glsl-330');
        expect(testOnlyPlay.status).toBe('prepared');
        if (testOnlyPlay.status === 'prepared' && dirtyPreview.status === 'prepared') {
          expect(testOnlyPlay.lease.artifactId).toBe(dirtyPreview.lease.artifactId);
          expect(testOnlyPlay.lease.leaseId).not.toBe(dirtyPreview.lease.leaseId);
          await testOnlyPlay.release();
        }
        expect(await native.runTest(id, testRevision, 'native-smoke')).toMatchObject({
          ok: true,
          report: { id: 'native-smoke', passed: true },
        });

        // Out-of-band CLI/source writes must either invalidate admission or
        // reprepare from the new physical source, never return stale Play data.
        const roomPath = path.join(root, 'records/rooms/native-room.yaml');
        const roomSource = await readFile(roomPath, 'utf8');
        expect(roomSource).toContain('width: 1920');
        await writeFile(roomPath, roomSource.replace('width: 1920', 'width: 1600'));
        const externalEdit = await native
          .prepareRuntime(id, testRevision, 'glsl-330')
          .catch((error: Error) => {
            expect(error.message).toMatch(/superseded|changed|conflict/i);
            return null;
          });
        if (externalEdit?.status === 'prepared') {
          expect(
            (await readGameplay(externalEdit.lease)).stages
              ?.find((stage) => stage.id === 'room:native-room:default')
              ?.nodes.find((node) => node.id === 'camera')?.camera,
          ).toMatchObject({ containment: { width: 1600 } });
          await externalEdit.release();
        } else if (externalEdit) {
          expect(externalEdit.status).toBe('blocked');
        }
      } finally {
        await browser?.close();
        await previewServer?.stop();
        await handoff.close();
        sessions.dispose();
        await rm(parent, { recursive: true, force: true });
      }
    }, 120_000);
  },
);
