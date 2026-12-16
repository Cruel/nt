import { describe, expect, it } from 'vite-plus/test';
import {
  defaultAssetIdFromFilename,
  inferAssetKindFromExtension,
  isSafeProjectAssetPath,
  parseAssetData,
  validateAssetAlias,
} from '../../shared/project-schema/authoring-assets';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

describe('authoring asset schema helpers', () => {
  it('validates audio loop markers without inspecting media bytes', () => {
    const audio = {
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/theme.ogg' },
      aliases: [],
      imageMetadata: null,
      audioLoop: { startMs: 125, endMs: 1500 },
    };
    expect(parseAssetData(audio)?.audioLoop).toEqual(audio.audioLoop);
    expect(parseAssetData({ ...audio, preview: { durationSeconds: 1.5 } })).not.toBeNull();
    expect(parseAssetData({ ...audio, preview: { durationSeconds: 1.499 } })).toBeNull();
    expect(parseAssetData({ ...audio, kind: 'video' })).toBeNull();
    for (const audioLoop of [
      { startMs: -1, endMs: 1500 },
      { startMs: 1.25, endMs: 1500 },
      { startMs: 125, endMs: 125 },
      { startMs: 1500, endMs: 125 },
      { startMs: 125, endMs: 1500, extra: true },
      null,
    ])
      expect(parseAssetData({ ...audio, audioLoop })).toBeNull();
  });
  it('infers common asset kinds deterministically', () => {
    expect(inferAssetKindFromExtension('cover.png')).toBe('image');
    expect(inferAssetKindFromExtension('body.ttf')).toBe('font');
    expect(inferAssetKindFromExtension('click.mp3')).toBe('audio');
    expect(inferAssetKindFromExtension('intro.webm')).toBe('video');
    expect(inferAssetKindFromExtension('init.lua')).toBe('binary');
    expect(inferAssetKindFromExtension('effect.sc')).toBe('binary');
    expect(inferAssetKindFromExtension('notes.md')).toBe('text');
    expect(inferAssetKindFromExtension('config.json')).toBe('data');
    expect(inferAssetKindFromExtension('blob.bin')).toBe('binary');
    expect(inferAssetKindFromExtension('cabinet.GLB')).toBe('model');
    expect(inferAssetKindFromExtension('cabinet.gltf')).toBe('model');
  });

  it('admits VRM and VRMA source extensions without inferring prepared capabilities', () => {
    for (const path of [
      'assets/avatar.vrm',
      'assets/dance.vrma',
      'assets/avatar.VRM',
      'assets/dance.VRMA',
    ]) {
      expect(inferAssetKindFromExtension(path)).toBe('model');
      const parsed = parseAssetData({
        kind: 'model',
        source: { type: 'project-file', path },
        aliases: [],
        imageMetadata: null,
      });
      expect(parsed?.kind).toBe('model');
      expect(parsed).not.toHaveProperty('animationOnly');
    }
    expect(
      parseAssetData({
        kind: 'model',
        source: { type: 'project-file', path: 'assets/dance.vrma.json' },
        aliases: [],
        imageMetadata: null,
      }),
    ).toBeNull();
  });

  it('admits Model Bindings with unique public keys and pinned ordinal selectors', () => {
    const model = {
      kind: 'model',
      source: { type: 'project-file', path: 'assets/models/cabinet/cabinet.gltf' },
      imageMetadata: null,
      modelDependencies: ['assets/models/cabinet/geometry.bin'],
      modelBindings: [
        { kind: 'node', bindingKey: 'door', scene: { name: 'Main' }, path: [{ name: 'Door' }] },
        {
          kind: 'clip',
          bindingKey: 'open',
          clip: { name: 'Open', occurrence: 1 },
          sourceRevision: 'sha256:' + 'a'.repeat(64),
        },
        {
          kind: 'material',
          bindingKey: 'wood',
          sourceMaterial: { name: 'Wood' },
          textureOverrides: { baseColor: { $ref: { collection: 'assets', id: 'wood-grain' } } },
        },
      ],
    };
    expect(parseAssetData(model)?.modelBindings).toEqual(model.modelBindings);
    expect(parseAssetData({ ...model, kind: 'binary' })).toBeNull();
    expect(
      parseAssetData({ ...model, source: { type: 'project-file', path: 'bad.obj' } }),
    ).toBeNull();
    expect(parseAssetData({ ...model, modelDependencies: ['../geometry.bin'] })).toBeNull();
    expect(
      parseAssetData({ ...model, modelBindings: [model.modelBindings[0], model.modelBindings[0]] }),
    ).toBeNull();
    expect(
      parseAssetData({
        ...model,
        modelBindings: [{ ...model.modelBindings[1], sourceRevision: undefined }],
      }),
    ).toBeNull();
  });

  it('normalizes filenames into stable asset IDs', () => {
    expect(defaultAssetIdFromFilename('Title Background.png')).toBe('title-background');
    expect(defaultAssetIdFromFilename('123.wav')).toBe('asset-123');
  });

  it('validates safe project-relative asset paths', () => {
    expect(isSafeProjectAssetPath('assets/images/title.png')).toBe(true);
    expect(isSafeProjectAssetPath('/tmp/title.png')).toBe(false);
    expect(isSafeProjectAssetPath('assets/../title.png')).toBe(false);
    expect(isSafeProjectAssetPath('project:/assets/title.png')).toBe(false);
    expect(isSafeProjectAssetPath('assets\\title.png')).toBe(false);
  });

  it('validates Asset aliases and local record shape without a second Project validator', () => {
    expect(validateAssetAlias('ui.click')).toBeNull();
    expect(validateAssetAlias('Bad Alias')).toContain('Alias must');
    const project = createAuthoringProject();
    project.assets.click = {
      id: 'click',
      label: 'Click',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/click.mp3' },
        aliases: ['ui.click'],
        imageMetadata: null,
      },
    };
    expect(parseAssetData(project.assets.click.data)?.kind).toBe('audio');
    project.assets.other = {
      id: 'other',
      label: 'Other',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: '../bad.mp3' },
        aliases: ['ui.click'],
        imageMetadata: null,
      },
    };
    expect(isSafeProjectAssetPath(project.assets.other.data.source.path)).toBe(false);
    // The local record codec preserves the raw path; native Project
    // validation, independently certified in C++, rejects unsafe paths.
    expect(parseAssetData(project.assets.other.data)?.source.path).toBe('../bad.mp3');
    expect(validateAssetAlias(project.assets.click.data.aliases[0]!)).toBeNull();
  });

  it('requires explicit current image metadata at persisted boundaries', () => {
    const missingImageMetadata = {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/title.png' },
      aliases: [],
    };
    expect(parseAssetData(missingImageMetadata)).toBeNull();
    expect(parseAssetData({ ...missingImageMetadata, imageMetadata: null })).toBeNull();
    expect(
      parseAssetData({
        ...missingImageMetadata,
        imageMetadata: { width: 1920, height: 1080, hasAlpha: true, orientation: 1 },
      }),
    ).toBeDefined();
    expect(
      parseAssetData({
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/theme.ogg' },
        aliases: [],
      }),
    ).toBeNull();
  });
});
