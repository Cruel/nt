import { describe, expect, it } from 'vite-plus/test';
import {
  createLocalizedAssetVariant,
  localizationAssetWorkflowView,
} from '../../shared/authoring-localized-assets';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { authoringLocalizationSchema } from '../../shared/project-schema/authoring-localization';
import { compileLocalization } from '../../shared/authoring-message-lowering';
import { applyExportLocalizationClosure } from '../../shared/export-localization-closure';
import { parseCompiledProjectWire } from '../../shared/project-schema/compiled-project';
import minimalGolden from './fixtures/compiled-project-golden/minimal.json';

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
  it('exports voice-only audio and preserves explicit source versus missing realizations', () => {
    const project = createAuthoringProject();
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
    const localization = compileLocalization(project);
    expect(localization.audioLocales).toEqual(['ja']);
    expect(localization.catalogs.map((catalog) => catalog.locale)).not.toContain('ja');
    const wire = parseCompiledProjectWire({
      ...minimalGolden,
      localization,
      resources: {
        ...minimalGolden.resources,
        assets: Object.keys(project.assets).map((id) => ({
          id,
          kind: 'audio',
          path: `assets/audio/${id}.ogg`,
          aliases: [],
          ...(id === 'voice'
            ? {
                localized: [
                  { locale: 'fr', state: 'variant', asset: { kind: 'asset', id: 'voice-fr' } },
                  { locale: 'ja', state: 'variant', asset: { kind: 'asset', id: 'voice-ja' } },
                ],
              }
            : {}),
        })),
      },
    });
    const result = applyExportLocalizationClosure(
      project,
      wire,
      { locales: ['fr', 'es'], defaultLocale: 'fr', quality: 'development' },
      new Set(['voice', 'effect']),
    );
    const assets = result.project.resources.assets;
    expect(result.project.localization.audioLocales).toEqual(['ja']);
    expect(result.project.localization.locales.map((locale) => locale.locale)).toEqual([
      'fr',
      'es',
    ]);
    expect(assets.find((asset) => asset.id === 'voice')?.localized).toEqual([
      { locale: 'fr', state: 'variant', asset: { kind: 'asset', id: 'voice-fr' } },
      { locale: 'ja', state: 'variant', asset: { kind: 'asset', id: 'voice-ja' } },
    ]);
    expect(assets.find((asset) => asset.id === 'effect')?.localized).toContainEqual({
      locale: 'ja',
      state: 'source',
    });
    for (const id of ['voice', 'voice-fr', 'voice-ja', 'effect', 'effect-fr'])
      expect(result.payloadAssetIds.has(id)).toBe(true);
    expect(() => parseCompiledProjectWire(result.project)).not.toThrow();
  });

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
