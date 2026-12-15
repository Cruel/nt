import { readFile, stat } from 'node:fs/promises';
import { describe, expect, it, vi } from 'vite-plus/test';
import {
  cancelSavedPlatformExport,
  exportSavedPlatform,
  exportSavedRuntimePackage,
  isSupersededExportAssessmentError,
  type invokeSavedNativeExport,
} from '../../main/services/native-saved-export';

describe('native editor saved export transport', () => {
  it('classifies transient preflight races separately from actual failures', () => {
    expect(
      isSupersededExportAssessmentError(new Error('Stale native Project export revision.')),
    ).toBe(true);
    expect(
      isSupersededExportAssessmentError(
        new Error('Native Project sources changed during export; retry with current sources.'),
      ),
    ).toBe(true);
    expect(isSupersededExportAssessmentError(new Error('Invalid export profile.'))).toBe(false);
  });

  it('passes the package destination and explicit localization acknowledgement to native', async () => {
    const fence = vi.fn(async () => {});
    const invoke = vi.fn<typeof invokeSavedNativeExport>(async (_root, _args, authorize) => {
      await authorize();
      return { success: true, exitCode: 0, diagnostics: [] };
    });
    expect(
      await exportSavedRuntimePackage('/project', '/out.ntpkg', true, fence, invoke),
    ).toMatchObject({ success: true });
    expect(invoke).toHaveBeenCalledWith(
      '/project',
      ['package', 'export', '--output', '/out.ntpkg', '--allow-localization-warnings'],
      fence,
    );
    expect(fence).toHaveBeenCalledOnce();
  });

  it('passes platform options, uses a private temporary config and forwards progress', async () => {
    const fence = vi.fn(async () => {});
    const progress = vi.fn();
    let config = '';
    const invoke = vi.fn<typeof invokeSavedNativeExport>(async (root, args, authorize, options) => {
      expect(root).toBe('/project');
      expect(args).toEqual(
        expect.arrayContaining([
          '--profile',
          'web',
          '--template',
          'web@release',
          '--check',
          '--force',
          '--allow-localization-warnings',
        ]),
      );
      config = args[args.indexOf('--config') + 1]!;
      expect(JSON.parse(await readFile(config, 'utf8'))).toEqual({
        format: 'noveltea.editor-export-local-state',
        toolchains: { javaHome: '/jdk' },
      });
      await authorize();
      options?.onProgress?.('packaging', 'Packaging');
      return { success: true, exitCode: 0, diagnostics: [] };
    });
    const result = await exportSavedPlatform(
      'session',
      '/project',
      {
        expectedRevision: 4,
        operationId: 'check',
        profileId: 'web',
        outputDirectory: '/output',
        templateToken: 'web/release',
        checkOnly: true,
        force: true,
        allowLocalizationWarnings: true,
        localState: { javaHome: '/jdk' },
      },
      async () => fence,
      progress,
      invoke,
    );
    expect(result).toMatchObject({ success: true, operationId: 'check' });
    expect(progress).toHaveBeenCalledWith({
      operationId: 'check',
      stage: 'finalizing',
      message: 'Packaging',
    });
    await expect(stat(config)).rejects.toMatchObject({ code: 'ENOENT' });
  });

  it('scopes cancellation to the active session and stops before invoking native', async () => {
    let ready!: () => void;
    const pending = new Promise<void>((resolve) => {
      ready = resolve;
    });
    const invoke = vi.fn<typeof invokeSavedNativeExport>();
    const exportPromise = exportSavedPlatform(
      'session',
      '/project',
      {
        expectedRevision: 3,
        operationId: 'cancel',
        profileId: 'web',
        outputDirectory: '/output',
      },
      async () => {
        await pending;
        return async () => {};
      },
      vi.fn(),
      invoke,
    );
    expect(cancelSavedPlatformExport('other-session', 'cancel')).toEqual({ cancelled: false });
    expect(cancelSavedPlatformExport('session', 'cancel')).toEqual({ cancelled: true });
    ready();
    expect(await exportPromise).toMatchObject({ cancelled: true, success: false });
    expect(invoke).not.toHaveBeenCalled();
  });
});
