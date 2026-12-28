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
  it('defines the ten current roles and twenty-eight stable V1 preset identities', () => {
    expect(materialContractRoleIds).toEqual([
      'engine-2d',
      'active-text',
      'rmlui-decorator',
      'postprocess',
      'hotspot-overlay',
      'transition',
      'engine-3d',
      'simulation',
      'particle-process',
      'particle-draw',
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
      'simulation-shallow-water',
      'simulation-trail-fade',
      'particle-process-standard',
      'particle-draw-standard',
    ]);
    expect(materialPresetIdValues).toEqual(materialContractPresetIds);

    for (const preset of materialContractRegistry.presets) {
      expect(preset.contractIdentity).toBe(`noveltea.material-preset:${preset.id}:1`);
      expect(preset.contractFingerprint).toMatch(/^sha256:[0-9a-f]{64}$/u);
      expect(materialPreset(preset.id)?.interfaceContract).toBe(preset.contractIdentity);
      expect(materialPreset(preset.id)?.interfaceFingerprint).toBe(preset.contractFingerprint);
    }
  });

  it('reserves Visual Mask and deformation stages without exceeding sixteen samplers', () => {
    const stages = (id: string) =>
      Object.fromEntries(
        materialContractRegistry.roles
          .find((role) => role.id === id)!
          .reservedInterface.samplers.map((sampler) => [sampler.name, sampler.stage]),
      );
    expect(stages('engine-2d')).toMatchObject({
      s_videoAlpha: 13,
      s_visualMask: 14,
      s_deformWeights: 15,
    });
    expect(stages('engine-3d')).toMatchObject({
      s_visualMask: 11,
      s_shadowMap0: 12,
      s_skinMatrices: 15,
      s_deformWeights: 15,
    });
    for (const role of materialContractRegistry.roles)
      expect(Math.max(...role.reservedInterface.samplers.map(({ stage }) => stage))).toBeLessThan(
        16,
      );
    const canvas = materialContractRegistry.presets.find((preset) => preset.id === 'engine-2d')!;
    expect(canvas.capabilities.samplers).toMatchObject({ s_deformWeights: 'disabled' });
  });

  it('declares numeric replacement output and point-clamp feedback for simulation', () => {
    const role = materialContractRegistry.roles.find((candidate) => candidate.id === 'simulation')!;
    expect(role.pipelineState).toEqual({ blend: 'replace', outputAlpha: 'data' });
    expect(
      role.reservedInterface.samplers.filter((slot) => slot.sourceOwnership === 'renderer'),
    ).toMatchObject(
      [0, 1, 2, 3].map((stage) => ({
        name: `s_prevState${stage}`,
        stage,
        addressPolicy: ['clamp'],
        filterPolicy: ['nearest'],
      })),
    );
  });

  it('declares particle state samplers and output for the process and draw roles', () => {
    const role = (id: string) =>
      materialContractRegistry.roles.find((candidate) => candidate.id === id)!;
    const process = role('particle-process');
    const draw = role('particle-draw');
    expect(process.pipelineState).toEqual({ blend: 'replace', outputAlpha: 'data' });
    expect(draw.pipelineState).toEqual({
      blend: 'premultiplied-alpha',
      outputAlpha: 'premultiplied',
    });
    for (const [contract, firstStage] of [
      [process, 0],
      [draw, 1],
    ] as const) {
      expect(contract.parameterLutStage).toBe(15);
      expect(
        contract.reservedInterface.samplers.filter(({ name }) =>
          name.startsWith('s_particleState'),
        ),
      ).toMatchObject(
        [0, 1, 2].map((index) => ({
          name: `s_particleState${index}`,
          stage: firstStage + index,
          sourceOwnership: 'renderer',
          addressPolicy: ['clamp'],
          filterPolicy: ['nearest'],
        })),
      );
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
      ['s_visualMask', 11],
      ['s_shadowMap0', 12],
      ['s_shadowMap1', 13],
      ['s_shadowMap2', 14],
      ['s_skinMatrices', 15],
      ['s_deformWeights', 15],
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
          u_outputPipeline: 'optional',
        }),
        samplers: expect.objectContaining({ s_normal: 'disabled', s_shadowMap0: 'disabled' }),
      }),
    );
  });

  it('registers renderer-owned fragment vec4 u_outputPipeline on scene roles while preserving Engine2D stage 12 and SDR-only postprocess', () => {
    const engine2d = materialContractRegistry.roles.find(
      (candidate) => candidate.id === 'engine-2d',
    );
    const engine3d = materialContractRegistry.roles.find(
      (candidate) => candidate.id === 'engine-3d',
    );
    const postprocess = materialContractRegistry.roles.find(
      (candidate) => candidate.id === 'postprocess',
    );
    const expectedSlot = {
      name: 'u_outputPipeline',
      physicalType: 'vec4',
      semantic: 'engine.outputPipeline',
      arraySize: 1,
      stage: 'fragment',
    };
    expect(engine2d?.reservedInterface.rendererUniforms).toContainEqual(expectedSlot);
    expect(engine3d?.reservedInterface.rendererUniforms).toContainEqual(expectedSlot);
    expect(postprocess?.reservedInterface.rendererUniforms).toEqual([]);
    const engine2dPreset = materialContractRegistry.presets.find(
      (candidate) => candidate.id === 'engine-2d',
    );
    expect(engine2dPreset?.capabilities).toEqual(
      expect.objectContaining({
        uniforms: { u_outputPipeline: 'optional' },
      }),
    );
    expect(engine2d?.reservedInterface.samplers.map((slot) => [slot.name, slot.stage])).toEqual([
      ['s_texColor', 0],
      ['s_videoAlpha', 13],
      ['s_visualMask', 14],
      ['s_deformWeights', 15],
    ]);
  });

  it('reserves one Curve and Gradient strip stage per role, away from renderer samplers', () => {
    expect(
      Object.fromEntries(
        materialContractRegistry.roles.map((role) => [role.id, role.parameterLutStage]),
      ),
    ).toEqual({
      'engine-2d': 12,
      'active-text': 12,
      'rmlui-decorator': 12,
      postprocess: 12,
      'hotspot-overlay': 12,
      transition: 12,
      'engine-3d': 10,
      simulation: 15,
      'particle-process': 15,
      'particle-draw': 15,
    });
    expect(
      materialContractRegistry.presets
        .filter((preset) => 'parameterLut' in preset)
        .map((preset) => preset.id),
    ).toEqual(['engine-3d-mtoon']);
  });
});
