import { describe, expect, it } from 'vite-plus/test';
import {
  materialContractPresetIds,
  materialContractRegistry,
  materialContractRoleIds,
} from '../../shared/project-schema/material-contract-registry.generated';
import {
  materialPreset,
  materialPresetIdValues,
  materialPresets,
} from '../../shared/project-schema/authoring-material-presets';

describe('Material contract registry projection', () => {
  it('defines the seven current roles and twenty-four stable V1 preset identities', () => {
    expect(materialContractRoleIds).toEqual([
      'engine-2d',
      'active-text',
      'rmlui-decorator',
      'postprocess',
      'hotspot-overlay',
      'transition',
      'engine-3d',
    ]);
    expect(materialContractPresetIds).toEqual([
      'engine-2d',
      'active-text',
      'typewriter-fade',
      'fade-across',
      'wave',
      'shake',
      'tremble',
      'nod',
      'pop',
      'glow-pulse',
      'glitch',
      'dissolve',
      'rmlui-decorator',
      'postprocess-tint',
      'hotspot-overlay-alpha',
      'hotspot-overlay-custom',
      'transition-dissolve',
      'transition-rule-mask',
      'transition-wipe',
      'transition-iris',
      'engine-3d-unlit',
      'engine-3d-pbr',
      'engine-3d-toon',
      'engine-3d-mtoon',
    ]);
    expect(materialPresetIdValues).toEqual(materialContractPresetIds);

    for (const preset of materialContractRegistry.presets) {
      expect(preset.contractIdentity).toBe(`noveltea.material-preset:${preset.id}:1`);
      expect(preset.contractFingerprint).toMatch(/^sha256:[0-9a-f]{64}$/u);
      expect(materialPreset(preset.id)?.interfaceContract).toBe(preset.contractIdentity);
      expect(materialPreset(preset.id)?.interfaceFingerprint).toBe(preset.contractFingerprint);
    }
  });

  it('projects the canonical renderer-owned Engine2D draw texture contract without exposing it as author configuration', () => {
    const role = materialContractRegistry.roles.find((candidate) => candidate.id === 'engine-2d');
    expect(role?.reservedInterface.samplers).toContainEqual({
      name: 's_texColor',
      semantic: 'engine.draw_texture',
      physicalType: 'texture2d',
      stage: 0,
      sourceOwnership: 'renderer',
      addressPolicy: ['clamp', 'repeat'],
      filterPolicy: ['inherit', 'nearest', 'linear'],
      observation: 'rgba-color',
    });

    expect(materialPresets['engine-2d'].uniforms).toEqual({});
    expect(materialPresets['engine-2d'].samplers).toEqual({});
  });

  it('describes strict hotspot sampler capability differences in the generated contract', () => {
    const alpha = materialContractRegistry.presets.find(
      (candidate) => candidate.id === 'hotspot-overlay-alpha',
    );
    const custom = materialContractRegistry.presets.find(
      (candidate) => candidate.id === 'hotspot-overlay-custom',
    );

    expect(alpha?.capabilities.samplers).toEqual({
      s_hotspotImage: 'required',
      s_hotspotMask: 'disabled',
    });
    expect(custom?.capabilities.samplers).toEqual({
      s_hotspotImage: 'required',
      s_hotspotMask: 'required',
    });
  });

  it('pins Engine3D sampler stages, renderer uniform arrays and preset capabilities', () => {
    const role = materialContractRegistry.roles.find((candidate) => candidate.id === 'engine-3d');
    expect(role?.reservedInterface.samplers.map((slot) => [slot.name, slot.stage])).toEqual([
      ['s_baseColor', 0],
      ['s_metallicRoughness', 1],
      ['s_normal', 2],
      ['s_occlusion', 3],
      ['s_emissive', 4],
      ['s_mtoonShade', 5],
      ['s_mtoonShadingShift', 6],
      ['s_mtoonMatcap', 7],
      ['s_mtoonRim', 8],
      ['s_mtoonOutlineWidth', 9],
      ['s_mtoonUvMask', 10],
      ['s_shadowMap0', 12],
      ['s_shadowMap1', 13],
      ['s_shadowMap2', 14],
      ['s_skinMatrices', 15],
    ]);
    expect(role?.reservedInterface.rendererUniforms).toContainEqual(
      expect.objectContaining({ name: 'u_lightPosType', arraySize: 8, stage: 'fragment' }),
    );
    expect(role?.reservedInterface.rendererUniforms).toContainEqual(
      expect.objectContaining({ name: 'u_shadowMatrices', arraySize: 3, physicalType: 'mat4' }),
    );
    const unlit = materialContractRegistry.presets.find(
      (preset) => preset.id === 'engine-3d-unlit',
    );
    expect(unlit?.capabilities).toEqual(
      expect.objectContaining({
        uniforms: expect.objectContaining({
          u_cameraWorldPos: 'disabled',
          u_uvTransform: 'optional',
        }),
        samplers: expect.objectContaining({ s_normal: 'disabled', s_shadowMap0: 'disabled' }),
      }),
    );
  });
});
