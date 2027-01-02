import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  characterAssetRef,
  defaultCharacterData,
  characterPresentationProfileDataSchema,
  layered2dBlinkSchema,
  model3dExpressionOverrideSchema,
  model3dSpeakingSchema,
  validateCharacterData,
} from '../../shared/project-schema/authoring-characters';
import {
  detectExpressionOverdriveWarnings,
  detectVisemeRig,
  seedMouthMorphs,
} from '../../shared/model-viseme-detection';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import {
  buildCharacterPreviewDocumentData,
  characterPreviewRevision,
  resolveCharacterPresentationLayers,
} from '../../shared/project-schema/character-project';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';

describe('authoring characters schema', () => {
  it('accepts sparse layered-2d and fixed blink defaults and enforces random ranges', () => {
    const profile = defaultCharacterData('Iris').profiles[0]!;
    const { kind: _kind, ...sparseProfile } = profile;
    expect(characterPresentationProfileDataSchema.safeParse(sparseProfile).success).toBe(true);
    expect(
      characterPresentationProfileDataSchema.safeParse({ ...profile, kind: 'layered-2d' }).success,
    ).toBe(true);
    const blink = { clipId: 'blink', role: 'face' };
    expect(layered2dBlinkSchema.safeParse({ ...blink, intervalMs: 1000 }).success).toBe(true);
    expect(
      layered2dBlinkSchema.safeParse({ ...blink, mode: 'interval', intervalMs: 1000 }).success,
    ).toBe(true);
    const random = {
      ...blink,
      mode: 'random-range',
      minIntervalMs: 100,
      maxIntervalMs: 60000,
      doubleBlinkChance: 1,
    };
    expect(layered2dBlinkSchema.safeParse(random).success).toBe(true);
    for (const invalid of [
      { ...random, minIntervalMs: 99 },
      { ...random, maxIntervalMs: 60001 },
      { ...random, minIntervalMs: 1000, maxIntervalMs: 999 },
      { ...random, doubleBlinkChance: 1.1 },
      { ...random, intervalMs: 1000 },
      { ...blink, mode: 'interval' },
      { ...blink, intervalMs: 0 },
    ])
      expect(layered2dBlinkSchema.safeParse(invalid).success).toBe(false);
  });
  it('validates the model profile shape without admitting layered or ambiguous targets', () => {
    const profile = {
      id: 'world',
      label: 'World',
      kind: 'model-3d',
      asset: characterAssetRef('hero-model'),
      scene: 'Scene',
      roots: ['Rig'],
      defaultPoseId: 'idle',
      poses: [{ id: 'idle', label: 'Idle', clip: 'Idle', morphWeights: { smile: 0.5 } }],
      layerMasks: { face: ['Head'] },
      automaticAnimations: {
        blink: { intervalMs: 3000, morphWeights: { blink: 1 } },
        speaking: { clip: 'Talk', layerMask: 'face' },
      },
    };
    expect(characterPresentationProfileDataSchema.safeParse(profile).success).toBe(true);
    expect(
      characterPresentationProfileDataSchema.safeParse({
        ...profile,
        gaze: {
          kind: 'activeCamera',
          headWeight: 0,
          neckWeight: 0,
          chestWeight: 0,
          eyeOffsetDeg: { yaw: 15, pitch: -10 },
        },
        automaticAnimations: {
          blink: {
            intervalMs: 3000,
            vrm: true,
            blinkOnGazeShift: true,
            gazeShiftThresholdDeg: 25,
            gazeShiftCooldownMs: 500,
          },
          speaking: null,
        },
      }).success,
    ).toBe(true);
    for (const badGaze of [
      { kind: 'activeCamera', headWeight: 1.1 },
      { kind: 'activeCamera', neckWeight: -0.1 },
      { kind: 'activeCamera', eyeOffsetDeg: { yaw: 61, pitch: 0 } },
      { kind: 'activeCamera', eyeOffsetDeg: { yaw: 0, pitch: -61 } },
    ])
      expect(
        characterPresentationProfileDataSchema.safeParse({ ...profile, gaze: badGaze }).success,
      ).toBe(false);
    expect(
      characterPresentationProfileDataSchema.safeParse({
        ...profile,
        automaticAnimations: {
          blink: { intervalMs: 3000, vrm: true, gazeShiftThresholdDeg: 0 },
          speaking: null,
        },
      }).success,
    ).toBe(false);
    expect(
      characterPresentationProfileDataSchema.safeParse({
        ...profile,
        poses: [
          { id: 'idle', label: 'Idle', clip: 'idle', clipAsset: characterAssetRef('vrma-idle') },
        ],
        layerMasks: { face: ['head', 'leftEye', 'rightEye'] },
        automaticAnimations: {
          blink: { intervalMs: 3000, vrm: true },
          speaking: { vrm: true, syncMode: 'voice' },
        },
      }).success,
    ).toBe(true);
    for (const invalid of [
      { ...profile, layers: [] },
      { ...profile, poses: [{ id: 'idle', label: 'Idle', morphWeights: { smile: 5 } }] },
      { ...profile, automaticAnimations: { blink: { intervalMs: 3000 } } },
      { ...profile, automaticAnimations: { blink: { intervalMs: 3000, vrm: false } } },
      {
        ...profile,
        automaticAnimations: { blink: { intervalMs: 3000, vrm: true, clip: 'Blink' } },
      },
      { ...profile, automaticAnimations: { speaking: { vrm: true, clip: 'Talk' } } },
      {
        ...profile,
        automaticAnimations: {
          blink: { intervalMs: 3000, clip: 'Blink', morphWeights: { blink: 1 } },
        },
      },
      {
        ...profile,
        automaticAnimations: {
          blink: { mode: 'random-range', minIntervalMs: 900, maxIntervalMs: 100, clip: 'Blink' },
        },
      },
      { ...profile, automaticAnimations: { speaking: { clip: 'Talk', morphWeights: { jaw: 1 } } } },
    ])
      expect(characterPresentationProfileDataSchema.safeParse(invalid).success).toBe(false);
  });

  it('accepts Animation Visuals in poses and choreography and rejects obsolete sprite inputs', () => {
    const project = createAuthoringProject();
    project.animations.portrait = {
      id: 'portrait',
      label: 'Portrait',
      data: {
        kind: 'animation',
        canvas: { width: 640, height: 960 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: characterAssetRef('iris'), durationMs: 100 }],
          },
        ],
      },
    };
    const data = defaultCharacterData('Iris');
    const visual = {
      kind: 'animation' as const,
      animation: { $ref: { collection: 'animations' as const, id: 'portrait' } },
      motionId: null,
      playback: null,
    };
    const layer = data.profiles[0]!.poses[0]!.layers[0]!;
    layer.visual = visual;
    data.profiles[0]!.animationClips = [
      {
        id: 'blink',
        label: 'Blink',
        clock: 'gameplay',
        frames: [{ durationMs: 200, layers: [{ layerId: 'body', visual }] }],
      },
    ];
    const record = { id: 'iris', label: 'Iris', data };
    expect(
      validateCharacterData(project, 'iris', record).filter((item) => item.severity === 'error'),
    ).toEqual([]);
    expect(resolveCharacterPresentationLayers(data)[0]).toMatchObject({ visual });
    const invalidMotion = { ...visual, motionId: 'missing' };
    layer.visual = invalidMotion;
    expect(validateCharacterData(project, 'iris', record)).toContainEqual(
      expect.objectContaining({
        severity: 'error',
        category: 'Characters',
        path: '/characters/iris/data/profiles/0/poses/0/layers/0/visual/motionId',
      }),
    );
    layer.visual = visual;
    Object.assign(layer, { sprite: characterAssetRef('iris') });
    expect(
      validateCharacterData(project, 'iris', record).some((item) => item.severity === 'error'),
    ).toBe(true);
  });
  it('provides a trivial one-layer default presentation profile', () => {
    expect(defaultCharacterData('Iris')).toMatchObject({
      kind: 'character',
      displayName: 'Iris',
      dialogue: { name: 'Iris' },
      defaults: {
        profileId: 'stage',
        expressionId: 'neutral',
        appearanceId: null,
      },
      profiles: [
        {
          id: 'stage',
          kind: 'layered-2d',
          defaultPoseId: 'default',
          layers: [{ id: 'body', role: 'body' }],
          poses: [{ id: 'default', layers: [{ layerId: 'body' }] }],
        },
      ],
      expressions: [{ id: 'neutral', profiles: [] }],
      appearances: [],
    });
  });

  it('round trips the default Character through sparse source without changing the record', () => {
    const record = {
      id: 'iris',
      label: 'Iris',
      data: defaultCharacterData('Iris'),
      archetype: null,
      archetypeOverrides: {},
      traits: [],
      localProperties: [],
    };
    const source = encodeSparseRecordYaml('characters', record);
    expect(decodeSparseRecordYaml('characters', source)).toEqual(record);
  });

  it('resolves expression layers per profile with fallback to the default expression', () => {
    const project = createAuthoringProject();
    project.assets.neutral = {
      id: 'neutral',
      label: 'Neutral',
      data: assetDataFromImportMetadata({
        kind: 'image',
        projectRelativePath: 'assets/images/neutral.png',
        extension: '.png',
        byteSize: 12,
        contentHash: 'neutral-hash',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'neutral.png',
        originalPath: '/tmp/neutral.png',
        imageMetadata: { width: 640, height: 960, hasAlpha: true, orientation: 1 },
      }),
    };
    const data = defaultCharacterData('Iris');
    data.expressions[0]!.profiles = [
      {
        profileId: 'stage',
        layers: [
          { layerId: 'body', visual: { kind: 'image', image: characterAssetRef('neutral') } },
        ],
      },
    ];
    data.expressions.push({ id: 'happy', label: 'Happy', profiles: [] });
    project.characters.iris = { id: 'iris', label: 'Iris', data };

    const resolved = resolveCharacterPresentationLayers(data, 'stage', 'default', 'happy');
    expect(resolved).toMatchObject([
      {
        id: 'body',
        role: 'body',
        visual: { kind: 'image', image: characterAssetRef('neutral') },
      },
    ]);
  });

  it('preserves profile layer order and applies appearance after expression overrides', () => {
    const data = defaultCharacterData('Iris');
    const profile = data.profiles[0]!;
    profile.layers.push({ id: 'face', label: 'Face', role: 'face' });
    profile.poses[0]!.layers.push({
      layerId: 'face',
      visual: null,
      materialApplication: null,
      offset: { x: 0, y: 0 },
      scale: 1,
      anchor: { x: 0.5, y: 1 },
      visible: true,
    });
    data.expressions[0]!.profiles = [
      {
        profileId: 'stage',
        layers: [{ layerId: 'face', visible: false }],
      },
    ];
    data.appearances.push({
      id: 'disguise',
      label: 'Disguise',
      profiles: [
        {
          profileId: 'stage',
          layers: [{ layerId: 'face', visible: true }],
        },
      ],
    });

    expect(
      resolveCharacterPresentationLayers(data, 'stage', 'default', 'neutral', 'disguise'),
    ).toMatchObject([
      { id: 'body', role: 'body', visible: true },
      { id: 'face', role: 'face', visible: true },
    ]);
  });

  it('validates sprite and material references', () => {
    const project = createAuthoringProject();
    project.assets.theme = {
      id: 'theme',
      label: 'Theme',
      data: assetDataFromImportMetadata({
        kind: 'audio',
        projectRelativePath: 'assets/audio/theme.mp3',
        extension: '.mp3',
        byteSize: 10,
        contentHash: 'hash-audio',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'theme.mp3',
        originalPath: '/tmp/theme.mp3',
        imageMetadata: null,
      }),
    };
    project.materials.glow = { id: 'glow', label: 'Glow', data: defaultMaterialData('Glow') };
    project.characters.iris = {
      id: 'iris',
      label: 'Iris',
      data: {
        ...defaultCharacterData('Iris'),
        profiles: [
          {
            ...defaultCharacterData('Iris').profiles[0]!,
            poses: [
              {
                ...defaultCharacterData('Iris').profiles[0]!.poses[0]!,
                layers: [
                  {
                    ...defaultCharacterData('Iris').profiles[0]!.poses[0]!.layers[0]!,
                    visual: { kind: 'image', image: characterAssetRef('theme') },
                    materialApplication: emptyMaterialApplication('glow'),
                  },
                ],
              },
            ],
          },
        ],
      },
    };

    const diagnostics = validateCharacterData(project, 'iris', project.characters.iris);
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          severity: 'error',
          path: '/characters/iris/data/profiles/0/poses/0/layers/0/visual/image/$ref',
        }),
      ]),
    );
  });

  it('builds character preview documents with dependency revisions', () => {
    const project = createAuthoringProject();
    project.assets.iris = {
      id: 'iris',
      label: 'Iris Sprite',
      data: assetDataFromImportMetadata({
        kind: 'image',
        projectRelativePath: 'assets/images/iris.png',
        extension: '.png',
        byteSize: 12,
        contentHash: 'hash-image',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'iris.png',
        originalPath: '/tmp/iris.png',
        imageMetadata: { width: 640, height: 960, hasAlpha: true, orientation: 1 },
      }),
    };
    const data = defaultCharacterData('Iris');
    data.profiles[0]!.poses[0]!.layers[0]!.visual = {
      kind: 'image',
      image: characterAssetRef('iris'),
    };
    project.characters.iris = { id: 'iris', label: 'Iris', data };

    expect(characterPreviewRevision(project, 'iris')).toContain('hash-image');
    expect(buildCharacterPreviewDocumentData(project, 'iris')).toMatchObject({
      schema: 'noveltea.character-preview',
      characterId: 'iris',
      resolvedLayers: [{ id: 'body', visual: { kind: 'image', image: characterAssetRef('iris') } }],
    });
  });

  it('validates profile animation clips, automatic roles, gestures, and restricted cue assets', () => {
    const project = createAuthoringProject();
    project.assets.blink = {
      id: 'blink',
      label: 'Blink',
      data: assetDataFromImportMetadata({
        kind: 'image',
        projectRelativePath: 'assets/images/blink.png',
        extension: '.png',
        byteSize: 12,
        contentHash: 'hash-blink',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'blink.png',
        originalPath: '/tmp/blink.png',
        imageMetadata: { width: 640, height: 960, hasAlpha: true, orientation: 1 },
      }),
    };
    project.assets.slam = {
      id: 'slam',
      label: 'Desk Slam',
      data: assetDataFromImportMetadata({
        kind: 'audio',
        projectRelativePath: 'assets/audio/slam.ogg',
        extension: '.ogg',
        byteSize: 42,
        contentHash: 'hash-slam',
        importedAt: '2026-01-01T00:00:00.000Z',
        originalName: 'slam.ogg',
        originalPath: '/tmp/slam.ogg',
        imageMetadata: null,
      }),
    };
    const data = defaultCharacterData('Iris');
    const profile = data.profiles[0]!;
    profile.layers.push({ id: 'face', label: 'Face', role: 'face' });
    profile.poses[0]!.layers.push({
      layerId: 'face',
      visual: null,
      materialApplication: null,
      offset: { x: 0, y: 0 },
      scale: 1,
      anchor: { x: 0.5, y: 1 },
      visible: true,
    });
    profile.animationClips.push({
      id: 'blink',
      label: 'Blink',
      clock: 'unscaled-presentation',
      frames: [
        {
          durationMs: 80,
          layers: [
            { layerId: 'face', visual: { kind: 'image', image: characterAssetRef('blink') } },
          ],
        },
        { durationMs: 80, layers: [] },
      ],
    });
    profile.automaticAnimations.blink = { clipId: 'blink', role: 'face', intervalMs: 3000 };
    data.gestures.push({
      id: 'slam',
      label: 'Desk Slam',
      profiles: [
        {
          profileId: 'stage',
          clipId: 'blink',
          cues: [
            { kind: 'presentation', id: 'impact', atMs: 40, event: 'impact' },
            {
              kind: 'audio',
              id: 'slam-sfx',
              atMs: 40,
              asset: characterAssetRef('slam'),
              gain: 1,
              pan: 0,
            },
          ],
        },
      ],
    });
    project.characters.iris = { id: 'iris', label: 'Iris', data };

    expect(
      validateCharacterData(project, 'iris', project.characters.iris).filter(
        (diagnostic) => diagnostic.severity === 'error',
      ),
    ).toEqual([]);
    expect(characterPreviewRevision(project, 'iris')).toContain('hash-slam');
    expect(buildCharacterPreviewDocumentData(project, 'iris')).toMatchObject({
      profile: {
        animationClips: [{ id: 'blink' }],
        automaticAnimations: { blink: { clipId: 'blink', role: 'face' } },
      },
      gestures: [{ id: 'slam' }],
    });
  });

  it('supports sparse blinkPolicy on model-3d expression overrides', () => {
    for (const value of [undefined, 'inherit', 'block', 'allow'] as const) {
      expect(
        model3dExpressionOverrideSchema.safeParse({
          profileId: 'world',
          ...(value ? { blinkPolicy: value } : {}),
        }).success,
      ).toBe(true);
    }
    expect(
      model3dExpressionOverrideSchema.safeParse({ profileId: 'world', blinkPolicy: 'deny' })
        .success,
    ).toBe(false);

    const data = defaultCharacterData('Iris');
    const withPolicy = (blinkPolicy: 'inherit' | 'block') => ({
      ...data,
      expressions: [{ ...data.expressions[0]!, profiles: [{ profileId: 'stage', blinkPolicy }] }],
    });
    const yamlDefault = encodeSparseRecordYaml('characters', {
      id: 'iris',
      label: 'Iris',
      data: withPolicy('inherit'),
    });
    expect(yamlDefault).not.toContain('blinkPolicy');
    const yamlBlock = encodeSparseRecordYaml('characters', {
      id: 'iris',
      label: 'Iris',
      data: withPolicy('block'),
    });
    expect(yamlBlock).toContain('blinkPolicy: block');
    const decoded = decodeSparseRecordYaml('characters', yamlBlock) as {
      data: { expressions: Array<{ profiles: Array<{ blinkPolicy?: string }> }> };
    };
    expect(decoded.data.expressions[0]?.profiles[0]).toMatchObject({
      blinkPolicy: 'block',
    });
  });

  it('validates expressionSmoothing modes/bounds and preserves all three fadeMs states in sparse YAML', () => {
    const baseProfile = {
      id: 'world',
      label: 'World',
      kind: 'model-3d' as const,
      asset: characterAssetRef('hero-model'),
      defaultPoseId: 'idle',
      poses: [{ id: 'idle', label: 'Idle' }],
      automaticAnimations: { blink: null, speaking: null },
    };
    expect(
      characterPresentationProfileDataSchema.safeParse({
        ...baseProfile,
        expressionSmoothing: { mode: 'smooth-damp', smoothTimeMs: 0 },
      }).success,
    ).toBe(true);
    expect(
      characterPresentationProfileDataSchema.safeParse({
        ...baseProfile,
        expressionSmoothing: { mode: 'spring', stiffness: 250, dampingRatio: 0.6 },
      }).success,
    ).toBe(true);
    for (const bad of [
      { mode: 'smooth-damp', smoothTimeMs: -1 },
      { mode: 'smooth-damp', smoothTimeMs: 10001 },
      { mode: 'smooth-damp', stiffness: 180 },
      { mode: 'spring', stiffness: 0 },
      { mode: 'spring', stiffness: 2001 },
      { mode: 'spring', dampingRatio: 0.05 },
      { mode: 'spring', dampingRatio: 2.5 },
      { mode: 'spring', smoothTimeMs: 120 },
    ])
      expect(
        characterPresentationProfileDataSchema.safeParse({
          ...baseProfile,
          expressionSmoothing: bad,
        }).success,
      ).toBe(false);

    const record = {
      id: 'iris',
      label: 'Iris',
      data: {
        ...defaultCharacterData('Iris'),
        profiles: [
          ...defaultCharacterData('Iris').profiles,
          {
            ...baseProfile,
            expressionSmoothing: { mode: 'spring' as const, stiffness: 240, dampingRatio: 0.65 },
          },
        ],
        expressions: [
          {
            id: 'inherit-expr',
            label: 'Inherit',
            profiles: [{ profileId: 'world', morphWeights: { smile: 0.5 } }],
          },
          {
            id: 'instant-expr',
            label: 'Instant',
            profiles: [{ profileId: 'world', morphWeights: { smile: 1 }, fadeMs: 0 }],
          },
          {
            id: 'timed-expr',
            label: 'Timed',
            profiles: [{ profileId: 'world', morphWeights: { smile: 0.8 }, fadeMs: 250 }],
          },
        ],
      },
    };
    const yaml = encodeSparseRecordYaml('characters', record);
    expect(yaml).toContain('fadeMs: 0');
    expect(yaml).toContain('fadeMs: 250');
    expect(yaml).toContain('mode: spring');
    const decoded = decodeSparseRecordYaml('characters', yaml) as typeof record;
    const byId = (id: string) => decoded.data.expressions.find((e) => e.id === id)!.profiles[0]!;
    expect((byId('inherit-expr') as { fadeMs?: number }).fadeMs).toBeUndefined();
    expect((byId('instant-expr') as { fadeMs?: number }).fadeMs).toBe(0);
    expect((byId('timed-expr') as { fadeMs?: number }).fadeMs).toBe(250);
    const decodedModelProfile = decoded.data.profiles.find((p) => p.id === 'world');
    expect(
      decodedModelProfile?.kind === 'model-3d' ? decodedModelProfile.expressionSmoothing : null,
    ).toEqual({
      mode: 'spring',
      stiffness: 240,
      dampingRatio: 0.65,
    });
  });

  it('validates 15-viseme speaking, mouthMorphs, autoMouthMask, and fail-closed mouthPolicy', () => {
    for (const valid of [undefined, 'override', 'blend'] as const) {
      expect(
        model3dExpressionOverrideSchema.safeParse({
          profileId: 'world',
          ...(valid ? { mouthPolicy: valid } : {}),
        }).success,
      ).toBe(true);
    }
    for (const invalid of ['block', 'lock', 'deny']) {
      expect(
        model3dExpressionOverrideSchema.safeParse({ profileId: 'world', mouthPolicy: invalid })
          .success,
      ).toBe(false);
    }

    expect(
      model3dSpeakingSchema.safeParse({
        visemes: { aa: { morphWeights: { 'vrc.v_aa': 1 } } },
        loudnessEmphasis: 0,
        visemeSmoothMs: 0,
      }).success,
    ).toBe(true);
    expect(
      model3dSpeakingSchema.safeParse({
        visemes: { aa: { expressionWeights: { aa: 1 } } },
        vrm: true,
      }).success,
    ).toBe(true);
    for (const bad of [
      { visemes: {} },
      { visemes: { zz: { morphWeights: { a: 1 } } } },
      { visemes: { aa: {} } },
      { visemes: { aa: { morphWeights: { a: 1.5 } } } },
      { visemes: { aa: { morphWeights: { a: 1 } } }, loudnessEmphasis: 1.2 },
      { visemes: { aa: { morphWeights: { a: 1 } } }, visemeSmoothMs: 501 },
    ]) {
      expect(model3dSpeakingSchema.safeParse(bad).success).toBe(false);
    }

    const baseProfile = {
      id: 'world',
      label: 'World',
      kind: 'model-3d' as const,
      asset: characterAssetRef('hero-model'),
      defaultPoseId: 'idle',
      poses: [{ id: 'idle', label: 'Idle' }],
      mouthMorphs: [] as string[],
      autoMouthMask: false,
      automaticAnimations: {
        blink: null,
        speaking: {
          visemes: { aa: { morphWeights: { 'vrc.v_aa': 1 } } },
          loudnessEmphasis: 0.35,
          visemeSmoothMs: 0,
        },
      },
    };
    const record = {
      id: 'iris',
      label: 'Iris',
      data: {
        ...defaultCharacterData('Iris'),
        profiles: [...defaultCharacterData('Iris').profiles, baseProfile],
        expressions: [
          {
            id: 'neutral',
            label: 'Neutral',
            profiles: [{ profileId: 'world', mouthPolicy: 'override' as const }],
          },
          {
            id: 'soft',
            label: 'Soft',
            profiles: [{ profileId: 'world', mouthPolicy: 'blend' as const }],
          },
        ],
      },
    };
    const yaml = encodeSparseRecordYaml('characters', record);
    expect(yaml).not.toContain('mouthPolicy: override');
    expect(yaml).toContain('mouthPolicy: blend');
    expect(yaml).toContain('autoMouthMask: false');
    expect(yaml).toContain('mouthMorphs: []');
    expect(yaml).toContain('visemeSmoothMs: 0');
    expect(yaml).not.toContain('loudnessEmphasis');
    const decoded = decodeSparseRecordYaml('characters', yaml) as typeof record;
    const world = decoded.data.profiles.find((p) => p.id === 'world');
    expect(world?.kind === 'model-3d' ? world.mouthMorphs : undefined).toEqual([]);
    expect(world?.kind === 'model-3d' ? world.autoMouthMask : undefined).toBe(false);
    expect(
      world?.kind === 'model-3d' ? world.automaticAnimations.speaking?.visemeSmoothMs : undefined,
    ).toBe(0);
  });

  it('auto-detects VRChat, Oculus, and ARKit viseme rigs, seeds mouthMorphs, and warns on over-drive', () => {
    const vrcMorphs = [
      { key: 'vrc.v_sil', targets: [{ node: 0, target: 0 }] },
      { key: 'vrc.v_pp', targets: [{ node: 0, target: 1 }] },
      { key: 'vrc.v_aa', targets: [{ node: 0, target: 2 }] },
      { key: 'Fcl_EYE_Close', targets: [{ node: 0, target: 3 }] },
      { key: 'Fcl_MTH_Fun', targets: [{ node: 0, target: 4 }] },
      { key: 'custom_vowel', targets: [{ node: 0, target: 5 }] },
    ];
    const vrcModel = {
      sourceRevision: `sha256:${'a'.repeat(64)}`,
      defaultScene: 0,
      scenes: [],
      nodes: [],
      clips: [],
      cameras: [],
      materials: [],
      images: [],
      dependencies: [],
      bindings: [],
      expressions: [
        {
          name: 'aa',
          isBinary: false,
          morphBindCount: 1,
          morphBinds: [{ node: 0, target: 5, weight: 1 }],
          colorBindCount: 0,
          textureBindCount: 0,
        },
        {
          name: 'happy',
          isBinary: false,
          morphBindCount: 1,
          morphBinds: [{ node: 0, target: 4, weight: 0.8 }],
          colorBindCount: 0,
          textureBindCount: 0,
        },
        {
          name: 'relaxed',
          isBinary: false,
          morphBindCount: 1,
          morphBinds: [{ node: 0, target: 4, weight: 0.6 }],
          colorBindCount: 0,
          textureBindCount: 0,
        },
      ],
    };
    const vrcDetected = detectVisemeRig(vrcModel, vrcMorphs);
    expect(vrcDetected.source).toBe('vrchat');
    expect(vrcDetected.detectedCount).toBe(3);
    expect(vrcDetected.bindings.aa).toEqual({ morphWeights: { 'vrc.v_aa': 1 } });

    const oculusDetected = detectVisemeRig(undefined, [
      { key: 'viseme_PP', targets: [{ node: 0, target: 0 }] },
      { key: 'viseme_I', targets: [{ node: 0, target: 1 }] },
    ]);
    expect(oculusDetected.source).toBe('oculus');
    expect(oculusDetected.bindings.ih).toEqual({ morphWeights: { viseme_I: 1 } });

    const arkitDetected = detectVisemeRig(undefined, [
      { key: 'jawOpen', targets: [{ node: 0, target: 0 }] },
      { key: 'mouthClose', targets: [{ node: 0, target: 1 }] },
      { key: 'mouthFunnel', targets: [{ node: 0, target: 2 }] },
      { key: 'mouthPressLeft', targets: [{ node: 0, target: 3 }] },
      { key: 'mouthPressRight', targets: [{ node: 0, target: 4 }] },
    ]);
    expect(arkitDetected.source).toBe('arkit');
    expect(arkitDetected.bindings.PP?.morphWeights).toEqual({
      mouthPressLeft: 0.5,
      mouthPressRight: 0.5,
    });
    expect(arkitDetected.bindings.oh?.morphWeights).toMatchObject({
      jawOpen: 0.55,
      mouthFunnel: 0.65,
    });

    const seeded = seedMouthMorphs(vrcModel, vrcMorphs, vrcDetected.bindings);
    expect(seeded).toContain('vrc.v_aa');
    expect(seeded).toContain('vrc.v_pp');
    expect(seeded).toContain('custom_vowel');
    expect(seeded).toContain('Fcl_MTH_Fun');
    expect(seeded).not.toContain('Fcl_EYE_Close');

    const warnings = detectExpressionOverdriveWarnings(vrcModel, vrcMorphs, {
      expressionWeights: { happy: 0.9, relaxed: 0.7 },
    });
    expect(warnings.some((w) => w.kind === 'expression-sum' && w.total > 1)).toBe(true);
    expect(
      warnings.some(
        (w) => w.kind === 'shared-morph' && w.morphName === 'Fcl_MTH_Fun' && w.total > 1,
      ),
    ).toBe(true);
  });
});
