import { describe, expect, it } from 'vite-plus/test';
import {
  createLocalizedAssetVariant,
  localizationAssetWorkflowView,
} from '../../shared/authoring-localized-assets';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { authoringLocalizationSchema } from '../../shared/project-schema/authoring-localization';
import { compileNativeFixture, invokeNativeCompiler, nativeIt } from './native-compiler-fixture';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultExportProfile } from '../../shared/project-schema/authoring-export';
import { diagnoseVideoAssetTimelines } from '../../shared/project-schema/authoring-video';
import { parseCompiledProjectWire } from '../../shared/project-schema/compiled-project';

function addImage(project: ReturnType<typeof createAuthoringProject>, id: string, hash: string) {
  project.assets[id] = {
    id,
    label: id,
    data: {
      kind: 'image',
      source: { type: 'project-file', path: `assets/images/${id}.png` },
      aliases: [],
      contentHash: hash,
      imageMetadata: { width: 64, height: 64, hasAlpha: true, orientation: 1 },
    },
  };
}

describe('localized Assets', () => {
  nativeIt(
    'exports inherited video timing when the parent locale is omitted and the default changes',
    () => {
      const project = createAuthoringProject();
      project.rooms.start = { id: 'start', label: 'Start', data: defaultRoomData('Start') };
      project.entrypoint = { kind: 'room', id: 'start' };
      project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
      project.localization.locales['fr-CA'] = {
        supported: true,
        parentLocale: 'fr',
        fontStack: null,
      };
      for (const id of ['clip', 'dub']) {
        project.assets[id] = {
          id,
          label: id,
          data: {
            kind: 'video',
            source: { type: 'project-file', path: `assets/video/${id}.mp4` },
            aliases: [],
            imageMetadata: null,
            contentHash: `sha256:${id}`,
          },
        };
      }
      const clip = project.assets.clip!.data;
      clip.videoMarkers = [{ id: 'beat', timeMs: 500 }];
      clip.videoMarkerOverrides = [{ locale: 'fr', markers: [{ id: 'beat', timeMs: 950 }] }];
      project.localization.assets['fr-CA'] = {
        clip: createLocalizedAssetVariant(project, 'clip', 'dub')!,
      };
      expect(diagnoseVideoAssetTimelines(project, 'clip', { clip: 1200, dub: 800 })).toContainEqual(
        expect.objectContaining({ code: 'video.marker.variant_out_of_range' }),
      );
      expect(diagnoseVideoAssetTimelines(project, 'clip', { clip: 1200, dub: 1100 })).toEqual([]);
      const result = invokeNativeCompiler<{
        status: string;
        diagnostics: unknown[];
        artifact: { compiledProject: unknown };
      }>('--assemble-admitted-stdin', {
        project,
        compiledProject: compileNativeFixture(project),
        referencedAssetIds: ['clip'],
        materialEffectiveInputs: {},
        profile: {
          ...defaultExportProfile(project),
          localization: {
            locales: ['fr-CA', project.localization.sourceLocale],
            defaultLocale: 'fr-CA',
            quality: 'development',
          },
        },
      });
      expect(result.status, JSON.stringify(result.diagnostics)).toBe('prepared');
      const wire = parseCompiledProjectWire(result.artifact.compiledProject);
      expect(wire.resources.assets.find((asset) => asset.id === 'clip')).toMatchObject({
        markers: [{ id: 'beat', timeMs: 950 }],
        markerOverrides: [
          { locale: project.localization.sourceLocale, markers: [{ id: 'beat', timeMs: 500 }] },
        ],
      });
    },
  );

  nativeIt(
    'exports voice-only audio and preserves explicit source versus missing realizations',
    () => {
      const project = createAuthoringProject();
      project.rooms.start = { id: 'start', label: 'Start', data: defaultRoomData('Start') };
      project.entrypoint = { kind: 'room', id: 'start' };
      for (const id of ['voice', 'voice-ja', 'voice-fr', 'effect', 'effect-fr']) {
        project.assets[id] = {
          id,
          label: id,
          data: {
            kind: 'audio',
            source: { type: 'project-file', path: `assets/audio/${id}.ogg` },
            aliases: [],
            contentHash: `sha256:${id}`,
            imageMetadata: null,
          },
        };
      }
      project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
      project.localization.locales.es = { supported: true, parentLocale: null, fontStack: null };
      project.localization.audioLocales = ['ja'];
      project.localization.assets.fr = {
        voice: createLocalizedAssetVariant(project, 'voice', 'voice-fr')!,
        effect: createLocalizedAssetVariant(project, 'effect', 'effect-fr')!,
      };
      project.localization.assets.ja = {
        voice: createLocalizedAssetVariant(project, 'voice', 'voice-ja')!,
        effect: { useSource: true },
      };
      expect(authoringLocalizationSchema.safeParse(project.localization).success).toBe(true);
      expect(
        authoringLocalizationSchema.safeParse({ ...project.localization, audioLocales: ['de'] })
          .success,
      ).toBe(false);
      const compiled = compileNativeFixture(project);
      const localization = compiled.localization;
      expect(localization.audioLocales).toEqual(['ja']);
      expect(localization.catalogs.map((catalog) => catalog.locale)).not.toContain('ja');
      const result = invokeNativeCompiler<{
        status: string;
        diagnostics: unknown[];
        artifact: { compiledProject: unknown; fileEntries: { assetId?: string }[] };
      }>('--assemble-admitted-stdin', {
        project,
        compiledProject: compiled,
        referencedAssetIds: ['voice', 'effect'],
        materialEffectiveInputs: {},
        profile: {
          ...defaultExportProfile(project),
          localization: { locales: ['fr', 'es'], defaultLocale: 'fr', quality: 'development' },
        },
      });
      expect(result.status, JSON.stringify(result.diagnostics)).toBe('prepared');
      const wire = parseCompiledProjectWire(result.artifact.compiledProject);
      const assets = wire.resources.assets;
      expect(wire.localization.audioLocales).toEqual(['ja']);
      expect(wire.localization.locales.map((locale) => locale.locale)).toEqual(['fr', 'es']);
      expect(assets.find((asset) => asset.id === 'voice')?.localized).toEqual([
        { locale: 'fr', state: 'variant', asset: { kind: 'asset', id: 'voice-fr' } },
        { locale: 'ja', state: 'variant', asset: { kind: 'asset', id: 'voice-ja' } },
      ]);
      expect(assets.find((asset) => asset.id === 'effect')?.localized).toContainEqual({
        locale: 'ja',
        state: 'source',
      });
      for (const id of ['voice', 'voice-fr', 'voice-ja', 'effect', 'effect-fr'])
        expect(result.artifact.fileEntries.some((entry) => entry.assetId === id)).toBe(true);
    },
  );

  it('resolves explicit inheritance and marks independent variants outdated when the base changes', () => {
    const project = createAuthoringProject();
    addImage(project, 'logo', 'sha256:base-v1');
    addImage(project, 'logo-fr', 'sha256:fr-v1');
    project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
    project.localization.locales['fr-CA'] = {
      supported: true,
      parentLocale: 'fr',
      fontStack: null,
    };
    const variant = createLocalizedAssetVariant(project, 'logo', 'logo-fr');
    expect(variant).not.toBeNull();
    project.localization.assets.fr = { logo: variant! };

    expect(localizationAssetWorkflowView(project, 'fr-CA', 'logo')).toMatchObject({
      effectiveLocale: 'fr',
      inherited: true,
      freshness: 'current',
      target: { asset: { $ref: { collection: 'assets', id: 'logo-fr' } } },
    });

    (project.assets.logo!.data as { contentHash?: string }).contentHash = 'sha256:base-v2';
    expect(localizationAssetWorkflowView(project, 'fr-CA', 'logo')?.freshness).toBe('outdated');
  });

  it('treats Use source intentionally as current and rejects incompatible variant creation', () => {
    const project = createAuthoringProject();
    addImage(project, 'logo', 'sha256:base-v1');
    project.assets.voice = {
      id: 'voice',
      label: 'Voice',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/voice.ogg' },
        aliases: [],
        contentHash: 'sha256:voice',
        imageMetadata: null,
      },
    };
    project.localization.locales.fr = { supported: true, parentLocale: null, fontStack: null };
    project.localization.assets.fr = { logo: { useSource: true } };

    expect(localizationAssetWorkflowView(project, 'fr', 'logo')?.freshness).toBe('current');
    expect(createLocalizedAssetVariant(project, 'logo', 'voice')).toBeNull();
  });
});
