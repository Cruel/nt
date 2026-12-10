import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  assetRef,
  deriveProjectDisplayGeometry,
  effectiveProjectAccessibilityScale,
  projectSettingsForEditing,
  projectSettingsFromProject,
  typedProjectSettingsSchema,
  validateProjectSettingsAuthoringState,
  validateTypedProjectSettings,
} from '../../shared/project-schema/authoring-project-settings';
import { defaultLayoutData, layoutRecordRef } from '../../shared/project-schema/authoring-layouts';

function addAssets(project: ReturnType<typeof createAuthoringProject>) {
  project.assets['main-font'] = {
    id: 'main-font',
    label: 'Main Font',
    data: {
      kind: 'font',
      source: { type: 'project-file', path: 'assets/fonts/main.ttf' },
      aliases: [],
      extension: '.ttf',
      imageMetadata: null,
    },
  };
  project.assets.logo = {
    id: 'logo',
    label: 'Logo',
    data: {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/logo.png' },
      aliases: [],
      extension: '.png',
      imageMetadata: { width: 1024, height: 1024, hasAlpha: true, orientation: 1 },
    },
  };
}

describe('authoring project settings', () => {
  it('accepts sparse rollback settings and enforces positive engine-capped limits', () => {
    const project = createAuthoringProject();
    const rollback = {
      enabled: false,
      maxSteps: 25,
      memoryBudgetBytes: 1024 * 1024,
      allowAcrossChoices: false,
      allowAcrossRoomTransitions: false,
      allowAcrossStageActivities: false,
    };
    project.settings.rollback = rollback;
    expect(projectSettingsFromProject(project).rollback).toEqual(rollback);
    expect(typedProjectSettingsSchema.safeParse({ rollback: { enabled: false } }).success).toBe(
      true,
    );
    for (const invalid of [
      { maxSteps: 0 },
      { maxSteps: 1001 },
      { maxSteps: 1.5 },
      { memoryBudgetBytes: 0 },
      { memoryBudgetBytes: 256 * 1024 * 1024 + 1 },
      { enabled: 'false' },
      { allowAcrossChoices: 1 },
      { unknown: true },
    ]) {
      expect(typedProjectSettingsSchema.safeParse({ rollback: invalid }).success).toBe(false);
    }
  });

  it('authors safe Project-wide notice references without inferring Asset licenses', () => {
    const project = createAuthoringProject();
    expect(projectSettingsFromProject(project).distributionNotices).toEqual([]);
    const notices = [{ path: 'support/licenses/terms.md', displayName: 'Terms' }];
    expect(
      typedProjectSettingsSchema.safeParse({ ...project.settings, distributionNotices: notices })
        .success,
    ).toBe(true);
    for (const path of [
      '../outside.md',
      '/absolute.txt',
      'support/licenses/image.png',
      '.git/README.md',
    ])
      expect(
        typedProjectSettingsSchema.safeParse({
          ...project.settings,
          distributionNotices: [{ path }],
        }).success,
      ).toBe(false);
  });
  it('normalizes absent settings to built-in fallbacks', () => {
    const project = createAuthoringProject();
    const settings = projectSettingsFromProject(project);
    expect(settings.ui.systemLayouts).toEqual({});
    expect(project.typography).toBeUndefined();
    expect(settings.titleScreen).toMatchObject({
      showProjectTitle: true,
      showAuthor: false,
      startLabel: 'Start',
    });
    expect(project.bootstrapModule).toEqual({ $ref: { collection: 'scripts', id: 'bootstrap' } });
    expect(settings.display).toEqual({
      referenceResolution: { width: 1920, height: 1080 },
      worldRasterPolicy: 'capped',
      barColor: '#000000',
    });
    expect(settings.accessibility).toEqual({
      uiScale: { enabled: true, minimum: 1, maximum: 2 },
      textScale: { enabled: true, minimum: 1, maximum: 2 },
    });
    expect(deriveProjectDisplayGeometry(settings.display.referenceResolution)).toEqual({
      aspectRatio: { width: 16, height: 9 },
      orientation: 'landscape',
    });
    expect(settings.app).toMatchObject({
      displayName: 'New Project',
      applicationId: 'org.noveltea.new-project',
      saveNamespace: 'org.noveltea.new-project',
      versionName: '0.1.0',
      icon: null,
    });
    expect(settings).not.toHaveProperty('comfyui');
  });

  it('rejects malformed display settings', () => {
    const project = createAuthoringProject();
    project.settings.display = {
      referenceResolution: { width: 0, height: 1080 },
      worldRasterPolicy: 'sideways',
      barColor: 'black',
    } as never;
    project.settings.accessibility.uiScale = {
      enabled: true,
      minimum: 1.25,
      maximum: 0.75,
    };
    expect(validateTypedProjectSettings(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          code: expect.stringMatching(/^authoring\.settings\.schema\./),
          severity: 'error',
          path: expect.stringContaining('/settings/display'),
          ownerPaths: [expect.stringContaining('/settings/display')],
          boundaries: ['authoring', 'runtime-package', 'platform-export'],
        }),
      ]),
    );
  });

  it('rejects reference dimensions above the runtime display limit', () => {
    const project = createAuthoringProject();
    project.settings.display.referenceResolution.width = 10_001;

    expect(deriveProjectDisplayGeometry(project.settings.display.referenceResolution)).toBeNull();
    expect(validateTypedProjectSettings(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          code: 'authoring.settings.display.reference-resolution.invalid',
          path: '/settings/display/referenceResolution/width',
          severity: 'error',
        }),
      ]),
    );
  });

  it('preserves present semantic errors in the Project Settings editing view', () => {
    const project = createAuthoringProject();
    const validApp = projectSettingsFromProject(project).app;
    project.project.version = '';
    project.settings.display = {
      referenceResolution: { width: 0, height: -1 },
      worldRasterPolicy: 'capped',
      barColor: 'not-a-color',
    };
    project.settings.accessibility.uiScale = {
      enabled: true,
      minimum: 1.5,
      maximum: 0.5,
    };
    project.settings.app = {
      ...validApp,
      applicationId: '',
      versionName: '',
      buildNumber: 0,
    };

    const settings = projectSettingsForEditing(project);

    expect(settings.display).toEqual(project.settings.display);
    expect(settings.app).toMatchObject({
      applicationId: '',
      versionName: '',
      buildNumber: 0,
    });
    expect(validateTypedProjectSettings(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/project/version', severity: 'error' }),
        expect.objectContaining({
          path: '/settings/display/referenceResolution/width',
          severity: 'error',
        }),
        expect.objectContaining({
          path: '/settings/accessibility/uiScale/minimum',
          severity: 'error',
        }),
        expect.objectContaining({ path: '/settings/app/applicationId', severity: 'error' }),
        expect.objectContaining({ path: '/settings/app/versionName', severity: 'error' }),
        expect.objectContaining({ path: '/settings/app/buildNumber', severity: 'error' }),
      ]),
    );
  });

  it('normalizes disabled accessibility policies to 1.0 without deleting their range', () => {
    const policy = { enabled: false, minimum: 1.5, maximum: 3 };
    expect(effectiveProjectAccessibilityScale(policy, 2.5)).toBe(1);
    expect(policy).toEqual({ enabled: false, minimum: 1.5, maximum: 3 });

    const project = createAuthoringProject();
    project.settings.accessibility.uiScale = policy;
    expect(
      validateTypedProjectSettings(project).filter((diagnostic) => diagnostic.severity === 'error'),
    ).toEqual([]);
  });

  it('keeps entrypoint and settings diagnostics independently visible', () => {
    const project = createAuthoringProject();
    project.entrypoint = { kind: 'room', id: 'missing-room' };
    project.project.version = '';
    project.settings.app = {
      ...projectSettingsFromProject(project).app,
      applicationId: '',
    };

    expect(validateProjectSettingsAuthoringState(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          code: 'authoring.entrypoint.target-missing',
          path: '/entrypoint',
        }),
        expect.objectContaining({ path: '/project/version', severity: 'error' }),
        expect.objectContaining({ path: '/settings/app/applicationId', severity: 'error' }),
      ]),
    );
  });

  it('provides explicit cursor defaults and validates named cursor artwork', () => {
    const project = createAuthoringProject();
    addAssets(project);
    project.assets.pointer = {
      id: 'pointer',
      label: 'Pointer',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/pointer.png' },
        aliases: [],
        extension: '.png',
        imageMetadata: { width: 32, height: 24, hasAlpha: true, orientation: 1 },
      },
    };

    expect(projectSettingsFromProject(project).cursors).toEqual({
      defaults: {
        default: { kind: 'system', cursor: 'default' },
        pointer: { kind: 'system', cursor: 'pointer' },
        hotspot: { kind: 'inherit', semantic: 'pointer' },
      },
      named: [],
    });

    project.settings.cursors = {
      defaults: {
        default: { kind: 'system', cursor: 'default' },
        pointer: { kind: 'named', id: 'tea-pointer' },
        hotspot: { kind: 'inherit', semantic: 'pointer' },
      },
      named: [{ id: 'tea-pointer', image: assetRef('pointer'), hotspotX: 3, hotspotY: 4 }],
    };
    expect(
      validateTypedProjectSettings(project).filter((diagnostic) => diagnostic.severity === 'error'),
    ).toEqual([]);

    project.settings.cursors.named.push(
      { id: 'pointer', image: assetRef('pointer'), hotspotX: 0, hotspotY: 0 },
      { id: 'rmlui-private', image: assetRef('pointer'), hotspotX: 0, hotspotY: 0 },
      { id: 'too-large', image: assetRef('logo'), hotspotX: 0, hotspotY: 0 },
      { id: 'bad-hotspot', image: assetRef('pointer'), hotspotX: 32, hotspotY: 0 },
    );

    expect(validateTypedProjectSettings(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          code: 'authoring.settings.cursor.id.reserved',
          path: '/settings/cursors/named/1/id',
        }),
        expect.objectContaining({
          code: 'authoring.settings.cursor.id.reserved',
          path: '/settings/cursors/named/2/id',
        }),
        expect.objectContaining({
          code: 'authoring.settings.cursor.image.too-large',
          path: '/settings/cursors/named/3/image/$ref',
        }),
        expect.objectContaining({
          code: 'authoring.settings.cursor.hotspot.out-of-bounds',
          path: '/settings/cursors/named/4/hotspotX',
        }),
      ]),
    );
  });

  it('validates project-level layout, font, image, and icon refs', () => {
    const project = createAuthoringProject();
    addAssets(project);
    project.layouts.main = {
      id: 'main',
      label: 'Main Layout',
      data: defaultLayoutData('Main Layout'),
    };
    project.settings.ui = { systemLayouts: { title: layoutRecordRef('main') } };
    project.settings.titleScreen = {
      titleImage: assetRef('logo'),
      showProjectTitle: true,
      showAuthor: true,
      subtitle: '',
      startLabel: 'Begin',
    };
    project.settings.app = { ...projectSettingsFromProject(project).app, icon: assetRef('logo') };
    expect(
      validateTypedProjectSettings(project).filter((diagnostic) => diagnostic.severity === 'error'),
    ).toEqual([]);
  });

  it('rejects legacy project-scoped ComfyUI settings', () => {
    const project = createAuthoringProject();
    const invalid = {
      ...project,
      settings: {
        ...project.settings,
        comfyui: { enabled: true, serverUrl: 'file:///tmp/comfyui' },
      },
    };
    expect(validateTypedProjectSettings(invalid as never)).toContainEqual(
      expect.objectContaining({ severity: 'error', path: '/settings/' }),
    );
  });

  it('migrates icon-only app settings and validates identity fields and launch assets', () => {
    const project = createAuthoringProject({ id: 'tea-house', name: 'Tea House' });
    addAssets(project);
    project.settings.app = { ...projectSettingsFromProject(project).app, icon: assetRef('logo') };
    expect(projectSettingsFromProject(project).app).toMatchObject({
      displayName: 'Tea House',
      applicationId: 'org.noveltea.tea-house',
      icon: assetRef('logo'),
    });
    expect(
      validateTypedProjectSettings(project).filter((item) => item.severity === 'error'),
    ).toEqual([]);

    const validApp = projectSettingsFromProject(project).app;
    project.settings.app = {
      ...validApp,
      applicationId: 'Bad ID',
      buildNumber: 0,
      defaultLocale: 'not_a_locale',
    };
    expect(validateTypedProjectSettings(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/settings/app/applicationId', severity: 'error' }),
        expect.objectContaining({ path: '/settings/app/buildNumber', severity: 'error' }),
      ]),
    );
    project.settings.app = {
      ...validApp,
      applicationId: 'org.example.game',
      buildNumber: 1,
      launchImage: assetRef('main-font'),
    };
    expect(validateTypedProjectSettings(project)).toContainEqual(
      expect.objectContaining({ path: '/settings/app/launchImage/$ref', severity: 'error' }),
    );
  });

  it('attributes invalid localized locale keys to their escaped canonical owner path', () => {
    const project = createAuthoringProject();
    project.settings.app = {
      ...projectSettingsFromProject(project).app,
      defaultLocale: 'en-US',
      localized: {
        'bad/locale~': { displayName: 'Invalid locale key' },
      },
    };

    expect(validateTypedProjectSettings(project)).toContainEqual(
      expect.objectContaining({
        code: 'authoring.settings.app.locale.invalid',
        severity: 'error',
        path: '/settings/app/localized/bad~1locale~0',
        ownerPaths: ['/settings/app/localized/bad~1locale~0'],
        boundaries: ['authoring', 'platform-export'],
      }),
    );
  });
});
