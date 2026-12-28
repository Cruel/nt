import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { bakeMaterialLut } from '../../shared/material-parameter-lut';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import {
  MaterialPreviewProjectResources,
  materialPreviewDefaultDecodeImage,
  type MaterialPreviewResource,
  type MaterialPreviewResourceDependencies,
} from '@/material-preview/material-preview-resources';
import {
  MaterialPreviewGroupRenderer,
  MaterialPreviewShaderProgramError,
  renderMaterialPreviewSurface,
  type MaterialPreviewSurfaceRenderer,
  type MaterialPreviewSurfaceState,
} from '@/material-preview/material-preview-renderer';
import {
  AuthoringWebGlGroupRenderer,
  type AuthoringWebGlBackend,
  type AuthoringWebGlBackendFactoryOptions,
  type AuthoringWebGlScheduler,
} from '@/authoring-renderer/authoring-webgl-renderer';
import { createWebGlAuthoringBackend } from '@/authoring-renderer/authoring-webgl-backend';

function createWebGlMaterialPreviewBackend(options: AuthoringWebGlBackendFactoryOptions) {
  const backend = createWebGlAuthoringBackend(options);
  if (!backend) return null;
  return {
    render: (
      nextSurface: MaterialPreviewSurfaceState,
      resource: MaterialPreviewResource,
      time: number,
    ) => renderMaterialPreviewSurface(backend.frame(time), nextSurface, resource),
    invalidateProjectResources: () => backend.invalidateProjectResources(),
    reset: () => backend.reset(),
    dispose: () => backend.dispose(),
  };
}

function materialProject(preset: Parameters<typeof defaultMaterialData>[1] = 'engine-2d') {
  const project = createAuthoringProject();
  project.materials.panel = {
    id: 'panel',
    label: 'Panel',
    data: defaultMaterialData('Panel', preset),
  };
  return project;
}

function createResources(overrides: Partial<MaterialPreviewResourceDependencies> = {}) {
  return new MaterialPreviewProjectResources({
    compileShaders: vi.fn().mockResolvedValue([]),
    resolveAssetUrl: vi.fn().mockResolvedValue(null),
    decodeImage: vi.fn().mockResolvedValue(null),
    ...overrides,
  });
}

it('loads project textures origin-clean before assigning their URL', async () => {
  const OriginalImage = globalThis.Image;
  let assignedCrossOrigin: string | null = null;
  let assignedSrc = '';
  class FakeImage {
    crossOrigin: string | null = null;
    onload: (() => void) | null = null;
    onerror: (() => void) | null = null;

    set src(next: string) {
      assignedCrossOrigin = this.crossOrigin;
      assignedSrc = next;
      queueMicrotask(() => this.onload?.());
    }
  }

  globalThis.Image = FakeImage as unknown as typeof Image;
  try {
    await expect(
      materialPreviewDefaultDecodeImage('noveltea-asset://source/session/asset'),
    ).resolves.not.toBeNull();
    expect(assignedCrossOrigin).toBe('anonymous');
    expect(assignedSrc).toBe('noveltea-asset://source/session/asset');
  } finally {
    globalThis.Image = OriginalImage;
  }
});

function surface(materialId: string, visible = true): MaterialPreviewSurfaceState {
  return {
    canvas: document.createElement('canvas'),
    materialId,
    width: 160,
    height: 90,
    visible,
    pointer: { x: 4, y: 8, pressed: false },
  };
}

function manualScheduler() {
  let nextId = 1;
  const callbacks = new Map<number, FrameRequestCallback>();
  const scheduler: AuthoringWebGlScheduler = {
    request: vi.fn((callback: FrameRequestCallback) => {
      const id = nextId++;
      callbacks.set(id, callback);
      return id;
    }),
    cancel: vi.fn((id: number) => callbacks.delete(id)),
  };
  return {
    scheduler,
    flush(timestamp = 1000) {
      const pending = [...callbacks.entries()];
      callbacks.clear();
      for (const [, callback] of pending) callback(timestamp);
    },
    get pending() {
      return callbacks.size;
    },
  };
}

function fakeWebGlContext(
  uniforms: Array<{ name: string; type: number }> = [
    { name: 'u_time', type: 0x8b52 },
    { name: 'u_modelViewProj', type: 0x8b5c },
  ],
) {
  const gl = {
    VERTEX_SHADER: 0x8b31,
    FRAGMENT_SHADER: 0x8b30,
    COMPILE_STATUS: 0x8b81,
    LINK_STATUS: 0x8b82,
    ACTIVE_UNIFORMS: 0x8b86,
    FLOAT: 0x1406,
    RGBA16F: 0x881a,
    FLOAT_VEC2: 0x8b50,
    FLOAT_VEC3: 0x8b51,
    FLOAT_VEC4: 0x8b52,
    FLOAT_MAT4: 0x8b5c,
    INT: 0x1404,
    BOOL: 0x8b56,
    SAMPLER_2D: 0x8b5e,
    ARRAY_BUFFER: 0x8892,
    STATIC_DRAW: 0x88e4,
    DYNAMIC_DRAW: 0x88e8,
    TEXTURE0: 0x84c0,
    TEXTURE_2D: 0x0de1,
    TEXTURE_MIN_FILTER: 0x2801,
    TEXTURE_MAG_FILTER: 0x2800,
    TEXTURE_WRAP_S: 0x2802,
    TEXTURE_WRAP_T: 0x2803,
    NEAREST: 0x2600,
    LINEAR: 0x2601,
    REPEAT: 0x2901,
    CLAMP_TO_EDGE: 0x812f,
    UNPACK_PREMULTIPLY_ALPHA_WEBGL: 0x9241,
    SRGB8_ALPHA8: 0x8c43,
    RGBA: 0x1908,
    R8: 0x8229,
    RED: 0x1903,
    UNSIGNED_BYTE: 0x1401,
    COLOR_BUFFER_BIT: 0x4000,
    BLEND: 0x0be2,
    ONE: 1,
    ONE_MINUS_SRC_ALPHA: 0x0303,
    TRIANGLE_STRIP: 5,
    createShader: vi.fn(() => ({ source: '' })),
    shaderSource: vi.fn((shader: { source: string }, source: string) => {
      shader.source = source;
    }),
    compileShader: vi.fn(),
    getShaderParameter: vi.fn((shader: { source: string }) => !shader.source.includes('BROKEN')),
    getShaderInfoLog: vi.fn(() => 'broken preview shader'),
    deleteShader: vi.fn(),
    createProgram: vi.fn(() => ({})),
    attachShader: vi.fn(),
    linkProgram: vi.fn(),
    getProgramParameter: vi.fn((_program: object, parameter: number) =>
      parameter === 0x8b82 ? true : parameter === 0x8b86 ? uniforms.length : 0,
    ),
    getProgramInfoLog: vi.fn(() => ''),
    deleteProgram: vi.fn(),
    getActiveUniform: vi.fn((_program: object, index: number) =>
      uniforms[index] ? { ...uniforms[index], size: 1 } : null,
    ),
    getUniformLocation: vi.fn((_program: object, name: string) => ({ name })),
    uniform1i: vi.fn(),
    uniform1f: vi.fn(),
    uniform2fv: vi.fn(),
    uniform3fv: vi.fn(),
    uniform4fv: vi.fn(),
    uniformMatrix4fv: vi.fn(),
    createBuffer: vi.fn(() => ({})),
    bindBuffer: vi.fn(),
    bufferData: vi.fn(),
    bufferSubData: vi.fn(),
    getAttribLocation: vi.fn((_program: object, name: string): number =>
      name === 'a_position' ? 0 : name === 'a_texcoord0' ? 1 : name === 'a_color0' ? 2 : -1,
    ),
    enableVertexAttribArray: vi.fn(),
    disableVertexAttribArray: vi.fn(),
    vertexAttrib4f: vi.fn(),
    vertexAttribPointer: vi.fn(),
    createTexture: vi.fn(() => ({})),
    activeTexture: vi.fn(),
    bindTexture: vi.fn(),
    texParameteri: vi.fn(),
    pixelStorei: vi.fn(),
    texImage2D: vi.fn(),
    viewport: vi.fn(),
    clearColor: vi.fn(),
    clear: vi.fn(),
    useProgram: vi.fn(),
    enable: vi.fn(),
    disable: vi.fn(),
    blendFunc: vi.fn(),
    drawArrays: vi.fn(),
    deleteBuffer: vi.fn(),
    deleteTexture: vi.fn(),
    getExtension: vi.fn(() => null),
  };
  return gl;
}

function fakeBackendFactory() {
  const renders: Array<{
    surface: MaterialPreviewSurfaceState;
    resourcePreview: { geometry: string; background: string };
    time: number;
  }> = [];
  const backends: AuthoringWebGlBackend[] = [];
  const callbacks: AuthoringWebGlBackendFactoryOptions[] = [];
  const frame = {
    timeSeconds: 0,
    beginTarget: vi.fn(),
    drawMaterial: vi.fn(),
    copyTargetToCanvas: vi.fn(),
  };
  const factory = vi.fn((options: AuthoringWebGlBackendFactoryOptions): AuthoringWebGlBackend => {
    callbacks.push(options);
    const backend: AuthoringWebGlBackend = {
      frame: vi.fn((timeSeconds) => ({ ...frame, timeSeconds })),
      invalidateProjectResources: vi.fn(),
      reset: vi.fn(),
      dispose: vi.fn(),
    };
    backends.push(backend);
    return backend;
  });
  const renderSurface: MaterialPreviewSurfaceRenderer = vi.fn((nextFrame, nextSurface, resource) =>
    renders.push({
      surface: nextSurface,
      resourcePreview: resource.resolved.preview,
      time: nextFrame.timeSeconds,
    }),
  );
  return { factory, backends, callbacks, renders, renderSurface };
}

function materialRendererHarness(
  resources: MaterialPreviewProjectResources,
  backend = fakeBackendFactory(),
  clock = manualScheduler(),
  renderSurface: MaterialPreviewSurfaceRenderer = backend.renderSurface,
) {
  const authority = new AuthoringWebGlGroupRenderer(backend.factory, clock.scheduler);
  const renderer = new MaterialPreviewGroupRenderer(resources, authority, renderSurface);
  renderer.connect();
  return { authority, backend, clock, renderer };
}

beforeEach(() => {
  vi.restoreAllMocks();
});

describe('Material preview Project resources', () => {
  it('shares resolved Material work across group renderers and invalidates on Project generation changes', async () => {
    const compileShaders = vi.fn().mockResolvedValue([]);
    const resources = createResources({ compileShaders });
    const firstProject = materialProject();
    resources.updateProject(firstProject);

    const first = resources.getMaterial('panel');
    const second = resources.getMaterial('panel');
    expect(second).toBe(first);
    expect((await first)?.resolved.preview.geometry).toBe('quad');
    expect(compileShaders).not.toHaveBeenCalled();

    const nextProject = structuredClone(firstProject);
    nextProject.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      preview: { geometry: 'rounded-rect', background: 'dark' },
    };
    resources.updateProject(nextProject);
    const changed = await resources.getMaterial('panel');
    expect(changed?.resolved.preview).toEqual({ geometry: 'rounded-rect', background: 'dark' });
  });

  it('keeps preview resources stable when only the Project object identity changes under the same semantic authority', async () => {
    const project = materialProject();
    const resources = createResources();
    resources.updateProject(project, 'project-instance:7|shader-revisions');
    const firstGeneration = resources.generation;
    const first = resources.getMaterial('panel');

    const metadataOnlyReplacement = structuredClone(project);
    resources.updateProject(metadataOnlyReplacement, 'project-instance:7|shader-revisions');

    expect(resources.generation).toBe(firstGeneration);
    expect(resources.getMaterial('panel')).toBe(first);
    await expect(first).resolves.not.toBeNull();
  });

  it('invalidates the Project snapshot when shader-source authority advances without replacing the Project object', async () => {
    const project = materialProject();
    const resources = createResources();
    resources.updateProject(project, 'session|shaders/panel.sc:sha256:first');

    const first = resources.getMaterial('panel');
    await first;
    resources.updateProject(project, 'session|shaders/panel.sc:sha256:second');
    const second = resources.getMaterial('panel');

    expect(second).not.toBe(first);
    expect(resources.generation).toBe(2);
  });

  it('builds and compiles one shared Project snapshot for multiple custom Material previews', async () => {
    const project = materialProject();
    const custom = {
      ...defaultMaterialData('Custom'),
      shader: { fragment: { kind: 'project' as const, path: 'shaders/custom.sc' } },
    };
    project.materials.panel!.data = custom;
    project.materials.badge = {
      id: 'badge',
      label: 'Badge',
      data: { ...custom, displayName: 'Badge' },
    };
    const compileShaders = vi.fn().mockResolvedValue([]);
    const resources = createResources({ compileShaders });
    resources.updateProject(project, 'session|shaders/custom.sc:sha256:first');

    await Promise.all([resources.getMaterial('panel'), resources.getMaterial('badge')]);

    expect(compileShaders).toHaveBeenCalledTimes(1);
  });

  it('compiles only the ordinary Material preview that is actually requested', async () => {
    const project = materialProject();
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      shader: { fragment: { kind: 'project' as const, path: 'shaders/panel.sc' } },
    };
    project.materials.badge = {
      id: 'badge',
      label: 'Badge',
      data: {
        ...defaultMaterialData('Badge'),
        shader: { fragment: { kind: 'project' as const, path: 'shaders/badge.sc' } },
      },
    };
    const compileShaders = vi.fn().mockResolvedValue([]);
    const resources = createResources({ compileShaders });
    resources.updateProject(project, 'session|persisted');

    await resources.getMaterial('panel');

    expect(compileShaders).toHaveBeenCalledTimes(1);
    const [compilation] = compileShaders.mock.calls[0]!;
    expect(
      Object.values(
        (compilation as { programs: Record<string, { fragmentSource: string }> }).programs,
      ),
    ).toEqual([expect.objectContaining({ fragmentSource: 'project:/shaders/panel.sc' })]);
  });

  it('limits source-workspace compilation to programs required by attached Material previews', async () => {
    const project = materialProject();
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      shader: { fragment: { kind: 'project' as const, path: 'shaders/panel.sc' } },
    };
    project.materials.badge = {
      id: 'badge',
      label: 'Badge',
      data: {
        ...defaultMaterialData('Badge'),
        shader: { fragment: { kind: 'project' as const, path: 'shaders/badge.sc' } },
      },
    };
    const compileShaders = vi.fn().mockResolvedValue([]);
    const resources = createResources({ compileShaders });
    resources.updateProject(project, 'source-tab:panel', {
      materialIds: ['panel'],
      sourceOverlays: { 'shaders/panel.sc': 'unsaved panel source' },
    });

    await resources.getMaterial('panel');

    const [compilation, options] = compileShaders.mock.calls[0]!;
    expect(
      Object.values(
        (compilation as { programs: Record<string, { fragmentSource: string }> }).programs,
      ),
    ).toHaveLength(1);
    expect(
      Object.values(
        (compilation as { programs: Record<string, { fragmentSource: string }> }).programs,
      )[0]?.fragmentSource,
    ).toBe('project:/shaders/panel.sc');
    expect(options).toEqual({ sourceOverlays: { 'shaders/panel.sc': 'unsaved panel source' } });
  });

  it('turns thrown preview compiler failures into diagnostics instead of rejected Material loads', async () => {
    const project = materialProject();
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      shader: { fragment: { kind: 'project' as const, path: 'shaders/panel.sc' } },
    };
    const resources = createResources({
      compileShaders: vi
        .fn()
        .mockRejectedValue(new Error('Shader preview compilation was cancelled.')),
    });
    resources.updateProject(project, 'source-tab:cancelled', { materialIds: ['panel'] });

    const material = await resources.getMaterial('panel');

    expect(material?.compileDiagnostics).toEqual([
      expect.objectContaining({
        severity: 'error',
        message: 'Shader preview compilation was cancelled.',
      }),
    ]);
    expect(material?.requiresCompiledShader).toBe(true);
    expect(material?.fragmentShaderSource).toBeNull();
  });

  it('retains the last successful browser program and marks it stale after a live compile failure', async () => {
    const project = materialProject();
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      shader: { fragment: { kind: 'project' as const, path: 'shaders/panel.sc' } },
    };
    let fail = false;
    const compileShaders = vi.fn().mockImplementation(async (compilation: unknown) => {
      const program = Object.keys(
        (compilation as { programs: Record<string, unknown> }).programs,
      )[0]!;
      if (fail)
        return {
          success: false,
          outputs: [],
          diagnostics: [{ severity: 'error' as const, message: 'broken shader' }],
        };
      return {
        success: true,
        diagnostics: [],
        outputs: [
          {
            program,
            programIdentity: 'program:first',
            stage: 'fragment' as const,
            variant: 'essl-300',
            sourceIdentity: 'project:/shaders/panel.sc',
            dependencies: [],
            dependencyRevisions: [],
            outputPath: '/tmp/panel.bin',
            runtimePath: 'shaders/panel.bin',
            cacheKey: 'first',
            byteHash: `sha256:${'a'.repeat(64)}` as const,
            byteSize: 16,
            reflectedInputs: [],
            browserPayload: '#version 300 es\nvoid main() {}',
            cacheHit: false,
          },
        ],
      };
    });
    const resources = createResources({ compileShaders });
    resources.updateProject(project, 'source-tab:first', { materialIds: ['panel'] });
    const first = await resources.getMaterial('panel');
    expect(first?.stale).toBe(false);
    expect(first?.requiresCompiledShader).toBe(true);
    expect(first?.fragmentShaderSource).toContain('void main');

    fail = true;
    resources.updateProject(project, 'source-tab:broken', { materialIds: ['panel'] });
    const broken = await resources.getMaterial('panel');

    expect(broken?.stale).toBe(true);
    expect(broken?.requiresCompiledShader).toBe(true);
    expect(broken?.fragmentShaderSource).toBe(first?.fragmentShaderSource);
    expect(broken?.compileDiagnostics).toEqual([
      expect.objectContaining({ severity: 'error', message: 'broken shader' }),
    ]);
  });

  it('decodes one Project texture once when multiple Materials share it', async () => {
    const project = materialProject();
    project.assets.logo = {
      id: 'logo',
      label: 'Logo',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/logo.png' },
        aliases: ['ui.logo'],
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      textures: {
        s_texColor: { source: { $ref: { collection: 'assets', id: 'logo' } } },
      },
    };
    project.materials.badge = {
      id: 'badge',
      label: 'Badge',
      data: {
        ...defaultMaterialData('Badge'),
        textures: { s_texColor: { source: { alias: 'ui.logo' } } },
      },
    };
    const image = document.createElement('img');
    const resolveAssetUrl = vi.fn().mockResolvedValue('noveltea://asset/logo');
    const decodeImage = vi.fn().mockResolvedValue(image);
    const resources = createResources({ resolveAssetUrl, decodeImage });
    resources.updateProject(project);

    const [panel, badge] = await Promise.all([
      resources.getMaterial('panel'),
      resources.getMaterial('badge'),
    ]);

    expect(resolveAssetUrl).toHaveBeenCalledTimes(1);
    expect(decodeImage).toHaveBeenCalledTimes(1);
    expect(panel?.textures.s_texColor?.image).toBe(image);
    expect(badge?.textures.s_texColor?.image).toBe(image);
  });
});

describe('Material preview workbench-group renderer', () => {
  it('reuses geometry buffers when animated draws change UV coordinates every frame', () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlAuthoringBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    expect(backend).not.toBeNull();
    const resource = {
      materialId: 'scrolling-environment',
      resolved: { role: 'engine-2d' as const, textures: {}, parameters: {} },
      vertexShaderSource: null,
      fragmentShaderSource: null,
      textures: {},
    };
    const rendererTextures = {
      s_texColor: {
        key: 'white',
        image: null,
        sampling: 'linear' as const,
        fallbackColor: [1, 1, 1, 1] as const,
      },
    };

    for (const x of [0, 0.25, 0.5, 0.75]) {
      const frame = backend!.frame(x);
      frame.beginTarget(320, 180);
      frame.drawMaterial({
        resource,
        geometry: { kind: 'quad', uv: { x, y: x * 0.5, width: 1, height: 1 } },
        rendererTextures,
      });
    }

    expect(gl.createBuffer).toHaveBeenCalledTimes(3);
    expect(gl.bufferSubData).toHaveBeenCalledTimes(4);
  });

  it('uploads author textures as stored and reports their interpretation to the shader', () => {
    const gl = fakeWebGlContext([{ name: 'u_alpha', type: 0x8b52 }]);
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlAuthoringBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const image = document.createElement('canvas');
    const texture = { key: 'packed', image, sampling: 'linear' as const };
    const slot = { address: 'clamp' as const, filter: 'linear' as const };
    const frame = backend!.frame(0);
    frame.beginTarget(32, 32);
    frame.drawMaterial({
      resource: {
        materialId: 'packed',
        resolved: {
          role: 'engine-2d',
          parameters: {},
          textures: {
            s_straight: { ...slot, colorSpace: 'linear', alphaInterpretation: 'straight' },
            s_premultiplied: {
              ...slot,
              colorSpace: 'linear',
              alphaInterpretation: 'premultiplied',
            },
            s_color: { ...slot, colorSpace: 'srgb', alphaInterpretation: 'straight' },
          },
        },
        vertexShaderSource: null,
        fragmentShaderSource: null,
        textures: { s_straight: texture, s_premultiplied: texture, s_color: texture },
        derivedInterface: {
          uniforms: { u_alpha: { type: 'vec4', binding: 'engine.premultiplied_textures' } },
          samplers: {
            s_straight: { stage: 4 },
            s_premultiplied: { stage: 6 },
            s_color: { stage: 7 },
          },
        },
      },
      geometry: { kind: 'quad' },
    });

    const uploads = gl.texImage2D.mock.calls.filter((call) => call.includes(image));
    expect(uploads.map((call) => call[2])).toEqual([gl.RGBA, gl.SRGB8_ALPHA8]);
    expect(gl.pixelStorei).not.toHaveBeenCalledWith(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, true);
    expect(gl.uniform4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_alpha' }),
      [0, 4, 0, 0],
    );
  });

  it.each([
    ['engine-2d', 12],
    ['postprocess', 12],
  ] as const)('binds declared Curves and Gradients as one %s strip', (role, stage) => {
    const gl = fakeWebGlContext([
      { name: 'u_curve', type: 0x8b52 },
      { name: 'u_ramp', type: 0x8b52 },
      { name: 's_paramLut', type: 0x8b5e },
    ]);
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlAuthoringBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const draw = (uniforms: Record<string, { type: 'curve' | 'gradient' }>) => {
      const frame = backend!.frame(0);
      frame.beginTarget(32, 32);
      frame.drawMaterial({
        resource: {
          materialId: 'ramp',
          resolved: {
            role,
            textures: {},
            parameters: {
              u_curve: {
                type: 'curve',
                value: [
                  { t: 0, value: -1, mode: 'linear' },
                  { t: 1, value: 3, mode: 'linear' },
                ],
              },
            },
          },
          vertexShaderSource: null,
          fragmentShaderSource: null,
          textures: {},
          derivedInterface: { uniforms, samplers: {} },
        } as never,
        geometry: { kind: 'quad' },
      });
    };
    draw({ u_curve: { type: 'curve' }, u_ramp: { type: 'gradient' } });

    const strips = gl.texImage2D.mock.calls.filter((call) => call[2] === gl.RGBA16F);
    expect(strips).toHaveLength(1);
    expect(strips[0]!.slice(3, 5)).toEqual([128, 2]);
    expect(gl.uniform1i).toHaveBeenCalledWith(
      expect.objectContaining({ name: 's_paramLut' }),
      stage,
    );
    expect(gl.uniform4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_curve' }),
      [0.25, -1, 3, 1],
    );
    expect(gl.uniform4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_ramp' }),
      [0.75, 0, 1, 1],
    );
  });

  it('bakes the strip exactly as the runtime does', () => {
    const baked = bakeMaterialLut([
      {
        type: 'curve',
        value: [
          { t: 0, value: 2, mode: 'smooth' },
          { t: 1, value: 6, mode: 'linear' },
        ],
      },
      {
        type: 'gradient',
        value: [
          { t: 0, rgba: [0, 0, 0, 1] },
          { t: 1, rgba: [1, 1, 1, 0] },
        ],
      },
      { type: 'curve', value: null },
    ]);
    expect(baked.parameters.map((row) => row.slice(1))).toEqual([
      [2, 6, 1],
      [0, 1, 1],
      [0, 0, 0],
    ]);
    const t = 32 / 127;
    expect(baked.texels[32 * 4]).toBeCloseTo(t * t * (3 - 2 * t), 6);
    // Black to white is a straight line only in linear light.
    expect(baked.texels[(128 + 32) * 4]).toBeCloseTo(t, 6);
    expect(baked.texels[(128 + 32) * 4 + 3]).toBeCloseTo(1 - t, 6);
  });

  it('supplies the compiled quad interface with vertex color and transform', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    expect(backend).not.toBeNull();
    const resources = createResources();
    resources.updateProject(materialProject());
    const base = await resources.getMaterial('panel');
    expect(base).not.toBeNull();
    const resource = {
      ...base!,
      vertexShaderSource: '#version 300 es\nvoid main() {}',
      fragmentShaderSource: '#version 300 es\nvoid main() {}',
    };

    const semanticSurface = surface('panel');
    semanticSurface.parameterOverrides = { u_phase: 9 };
    backend!.render(semanticSurface, resource, 2.5);

    expect(gl.getAttribLocation).toHaveBeenCalledWith(expect.anything(), 'a_color0');
    expect(gl.vertexAttribPointer).toHaveBeenCalledWith(2, 4, gl.FLOAT, false, 0, 0);
    expect(gl.uniformMatrix4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_modelViewProj' }),
      false,
      expect.any(Float32Array),
    );
    expect(gl.getUniformLocation).toHaveBeenCalledWith(expect.anything(), 's_texColor');
    expect(gl.uniform1i).toHaveBeenCalledWith(expect.objectContaining({ name: 's_texColor' }), 0);
    expect(gl.pixelStorei).toHaveBeenCalledWith(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
  });

  it('binds engine semantics by parameter binding rather than uniform name', async () => {
    const gl = fakeWebGlContext([
      { name: 'u_modelViewProj', type: 0x8b5c },
      { name: 'u_phase', type: 0x1406 },
      { name: 'u_paintSize', type: 0x8b50 },
      { name: 'u_worldScale', type: 0x8b50 },
      { name: 'u_contextScale', type: 0x8b50 },
      { name: 'u_viewSize', type: 0x8b50 },
      { name: 'u_pointer', type: 0x8b50 },
      { name: 'u_pointerValid', type: 0x8b56 },
      { name: 'u_mediaResolution', type: 0x1406 },
      { name: 'u_bounds', type: 0x8b52 },
      { name: 'u_hovered', type: 0x8b56 },
      { name: 'u_pressed', type: 0x8b56 },
      { name: 'u_imageSize', type: 0x8b50 },
      { name: 'u_maskSize', type: 0x8b50 },
    ]);
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject());
    const base = await resources.getMaterial('panel');
    expect(base).not.toBeNull();
    const resource: MaterialPreviewResource = {
      ...base!,
      vertexShaderSource: '#version 300 es\nvoid main() {}',
      fragmentShaderSource: '#version 300 es\nvoid main() {}',
      resolved: {
        ...base!.resolved,
        parameters: {
          u_phase: { type: 'float', binding: 'engine.time' },
          u_paintSize: { type: 'vec2', binding: 'engine.paint_dimensions' },
          u_worldScale: { type: 'vec2', binding: 'engine.reference_to_world_raster_scale' },
          u_contextScale: { type: 'vec2', binding: 'engine.context_logical_to_raster_scale' },
          u_viewSize: { type: 'vec2', binding: 'engine.viewport_pixel_dimensions' },
          u_pointer: { type: 'vec2', binding: 'engine.pointer_position' },
          u_pointerValid: { type: 'bool', binding: 'engine.pointer_valid' },
          u_mediaResolution: { type: 'float', binding: 'rmlui.media_query_resolution' },
          u_bounds: { type: 'vec4', binding: 'engine.hotspot_bounds' },
          u_hovered: { type: 'bool', binding: 'engine.hotspot_hovered' },
          u_pressed: { type: 'bool', binding: 'engine.hotspot_pressed' },
          u_imageSize: { type: 'vec2', binding: 'engine.hotspot_image_dimensions' },
          u_maskSize: { type: 'vec2', binding: 'engine.hotspot_mask_dimensions' },
        },
      },
    };

    const semanticSurface = surface('panel');
    semanticSurface.parameterOverrides = { u_phase: 9 };
    backend!.render(semanticSurface, resource, 2.5);

    expect(gl.uniform1f).toHaveBeenCalledWith(expect.objectContaining({ name: 'u_phase' }), 2.5);
    expect(
      vi
        .mocked(gl.uniform1f)
        .mock.calls.filter(([location]) => location.name === 'u_phase')
        .map(([, value]) => value),
    ).toEqual([2.5, 9]);
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_paintSize' }),
      [160, 90],
    );
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_worldScale' }),
      [1, 1],
    );
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_contextScale' }),
      [1, 1],
    );
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_viewSize' }),
      [160, 90],
    );
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_pointer' }),
      [4, 8],
    );
    expect(gl.uniform1i).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_pointerValid' }),
      1,
    );
    expect(gl.uniform1f).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_mediaResolution' }),
      1,
    );
    expect(gl.uniform4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_bounds' }),
      [0, 0, 160, 90],
    );
    expect(gl.uniform1i).toHaveBeenCalledWith(expect.objectContaining({ name: 'u_hovered' }), 1);
    expect(gl.uniform1i).toHaveBeenCalledWith(expect.objectContaining({ name: 'u_pressed' }), 0);
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_imageSize' }),
      [160, 90],
    );
    expect(gl.uniform2fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_maskSize' }),
      [160, 90],
    );
    expect(gl.getUniformLocation).not.toHaveBeenCalledWith(expect.anything(), 'u_time');
  });

  it('restores reflected uniform defaults on every draw instead of leaking shared program state', () => {
    const gl = fakeWebGlContext([
      { name: 'u_modelViewProj', type: 0x8b5c },
      { name: 'u_amount', type: 0x1406 },
    ]);
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlAuthoringBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    expect(backend).not.toBeNull();
    const resource = {
      materialId: 'shared',
      resolved: { role: 'engine-2d' as const, textures: {}, parameters: {} },
      derivedInterface: {
        uniforms: { u_amount: { type: 'float', default: 0.25 } },
      },
      vertexShaderSource: null,
      fragmentShaderSource: null,
      textures: {},
    };
    const frame = backend!.frame(0);
    frame.beginTarget(100, 100);
    frame.drawMaterial({
      resource,
      geometry: { kind: 'quad' },
      parameterOverrides: { u_amount: 0.75 },
    });
    frame.drawMaterial({ resource, geometry: { kind: 'quad' } });

    expect(
      vi
        .mocked(gl.uniform1f)
        .mock.calls.filter(([location]) => location.name === 'u_amount')
        .map(([, value]) => value),
    ).toEqual([0.25, 0.75, 0.25]);
  });

  it('renders ActiveText preview glyphs with R8 distance data and logical cluster metadata', async () => {
    const gl = fakeWebGlContext([
      { name: 'u_time', type: 0x8b52 },
      { name: 'u_modelViewProj', type: 0x8b5c },
      { name: 'u_textStyleParams', type: 0x8b52 },
      { name: 's_textAtlas', type: 0x8b5e },
    ]);
    gl.getAttribLocation.mockImplementation((_program, name) =>
      ['a_position', 'a_texcoord0', 'a_color0', 'a_texcoord1', 'a_texcoord2'].indexOf(name),
    );
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject('wave'));
    const base = await resources.getMaterial('panel');
    expect(base).not.toBeNull();
    const resource = {
      ...base!,
      vertexShaderSource: '#version 300 es\nvoid main() {}',
      fragmentShaderSource: '#version 300 es\nvoid main() {}',
    };
    backend!.render(surface('panel'), resource, 0.5);
    expect(gl.texImage2D).toHaveBeenCalledWith(
      gl.TEXTURE_2D,
      0,
      gl.R8,
      64,
      64,
      0,
      gl.RED,
      gl.UNSIGNED_BYTE,
      expect.any(Uint8Array),
    );
    expect(gl.uniform1i).toHaveBeenCalledWith(expect.objectContaining({ name: 's_textAtlas' }), 0);
    expect(gl.vertexAttrib4f.mock.calls).toEqual([
      [3, 0, 0, 0, 1],
      [3, 1, 0.25, 0, 0.5],
    ]);
    expect(gl.vertexAttribPointer).toHaveBeenCalledWith(4, 4, gl.FLOAT, false, 0, 0);
    expect(gl.drawArrays).toHaveBeenCalledTimes(2);
    expect(gl.blendFunc).toHaveBeenCalledWith(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  });

  it('binds RmlUi decorator renderer inputs from the generated contract', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    expect(backend).not.toBeNull();
    const resources = createResources();
    resources.updateProject(materialProject('rmlui-decorator'));
    const base = await resources.getMaterial('panel');
    expect(base).not.toBeNull();
    const resource = {
      ...base!,
      vertexShaderSource: '#version 300 es\nvoid main() {}',
      fragmentShaderSource: '#version 300 es\nvoid main() {}',
    };

    backend!.render(surface('panel'), resource, 2.5);

    expect(gl.uniformMatrix4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_projection' }),
      false,
      expect.any(Float32Array),
    );
    expect(gl.uniformMatrix4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_transform' }),
      false,
      expect.any(Float32Array),
    );
    expect(gl.uniform4fv).toHaveBeenCalledWith(
      expect.objectContaining({ name: 'u_translate' }),
      [0, 0, 0, 0],
    );
    expect(gl.uniform1i).toHaveBeenCalledWith(expect.objectContaining({ name: 's_texColor' }), 0);
    expect(gl.pixelStorei).toHaveBeenCalledWith(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, true);
    expect(gl.texParameteri).toHaveBeenCalledWith(
      gl.TEXTURE_2D,
      gl.TEXTURE_WRAP_S,
      gl.CLAMP_TO_EDGE,
    );
    expect(gl.texParameteri).toHaveBeenCalledWith(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    expect(gl.blendFunc).toHaveBeenCalledWith(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
  });

  it('binds postprocess source from the renderer contract and uses replacement composition', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject('postprocess-tint'));
    const base = await resources.getMaterial('panel');
    expect(base).not.toBeNull();

    backend!.render(surface('panel'), base!, 0);

    expect(vi.mocked(gl.shaderSource).mock.calls.map(([, source]) => source)).toContainEqual(
      expect.stringContaining('sampled.rgb * u_tint.rgb * u_tint.a'),
    );
    expect(gl.uniform1i).toHaveBeenCalledWith(expect.objectContaining({ name: 's_texColor' }), 0);
    expect(gl.activeTexture).toHaveBeenCalledWith(gl.TEXTURE0);
    expect(gl.disable).toHaveBeenCalledWith(gl.BLEND);
    expect(gl.blendFunc).not.toHaveBeenCalled();
  });

  it('binds hotspot image and mask preview fixtures at their reserved stages', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject('hotspot-overlay-custom'));
    const base = await resources.getMaterial('panel');
    expect(base).not.toBeNull();

    backend!.render(
      surface('panel'),
      {
        ...base!,
        vertexShaderSource: '#version 300 es\nvoid main() {}',
        fragmentShaderSource: '#version 300 es\nvoid main() {}',
      },
      0,
    );

    expect(gl.uniform1i).toHaveBeenCalledWith(
      expect.objectContaining({ name: 's_hotspotImage' }),
      0,
    );
    expect(gl.uniform1i).toHaveBeenCalledWith(
      expect.objectContaining({ name: 's_hotspotMask' }),
      1,
    );
    expect(gl.activeTexture).toHaveBeenCalledWith(gl.TEXTURE0);
    expect(gl.activeTexture).toHaveBeenCalledWith(gl.TEXTURE0 + 1);
  });

  it('normalizes native essl-300 browser payloads into valid WebGL2 shader sources', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject());
    const base = await resources.getMaterial('panel');
    const compiled = {
      ...base!,
      vertexShaderSource:
        '\nuniform mat4 u_modelViewProj;\nlayout(location = 1) in vec2 a_position;\nvoid main() {}',
      fragmentShaderSource:
        'precision mediump float;\nlayout(location = 0) out vec4 bgfx_FragColor;\nvoid main() {}',
    };

    backend!.render(surface('panel'), compiled, 0);

    expect(vi.mocked(gl.shaderSource).mock.calls.map(([, source]) => source)).toEqual([
      expect.stringMatching(/^#version 300 es\n/u),
      expect.stringMatching(/^#version 300 es\n/u),
    ]);
  });

  it('reports an initial WebGL shader failure without rendering an unrelated fallback', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject());
    const base = await resources.getMaterial('panel');
    const broken = {
      ...base!,
      vertexShaderSource: '#version 300 es\nvoid main() {}',
      fragmentShaderSource: 'BROKEN',
    };

    expect(() => backend!.render(surface('panel'), broken, 0)).toThrow('broken preview shader');
    expect(gl.drawArrays).not.toHaveBeenCalled();
  });

  it('reuses each Material’s last good program after resource invalidation and a shared shader failure', async () => {
    const gl = fakeWebGlContext();
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockImplementation(function (type) {
      return type === 'webgl2' ? (gl as unknown as WebGL2RenderingContext) : null;
    } as typeof HTMLCanvasElement.prototype.getContext);
    const backend = createWebGlMaterialPreviewBackend({
      onContextLost: vi.fn(),
      onContextRestored: vi.fn(),
    });
    const resources = createResources();
    resources.updateProject(materialProject());
    const base = await resources.getMaterial('panel');
    const first = {
      ...base!,
      materialId: 'first',
      vertexShaderSource: '#version 300 es\n// first vertex\nvoid main() {}',
      fragmentShaderSource: '#version 300 es\n// first fragment\nvoid main() {}',
    };
    const second = {
      ...base!,
      materialId: 'second',
      vertexShaderSource: '#version 300 es\n// second vertex\nvoid main() {}',
      fragmentShaderSource: '#version 300 es\n// second fragment\nvoid main() {}',
    };
    backend!.render(surface('first'), first, 0);
    backend!.render(surface('second'), second, 0);
    const firstProgram = vi.mocked(gl.useProgram).mock.calls[0]?.[0];
    const secondProgram = vi.mocked(gl.useProgram).mock.calls[1]?.[0];
    expect(firstProgram).not.toBe(secondProgram);

    backend!.invalidateProjectResources();
    expect(gl.deleteProgram).not.toHaveBeenCalled();

    const brokenVertex = '#version 300 es\n// shared broken request\nvoid main() {}';
    const brokenFirst = {
      ...first,
      vertexShaderSource: brokenVertex,
      fragmentShaderSource: 'BROKEN shared failure',
    };
    const brokenSecond = {
      ...second,
      vertexShaderSource: brokenVertex,
      fragmentShaderSource: 'BROKEN shared failure',
    };
    expect(() => backend!.render(surface('first'), brokenFirst, 1)).toThrow(
      'broken preview shader',
    );
    const compileCountAfterFailure = vi.mocked(gl.compileShader).mock.calls.length;
    expect(() => backend!.render(surface('second'), brokenSecond, 1)).toThrow(
      'broken preview shader',
    );

    expect(vi.mocked(gl.useProgram).mock.calls[2]?.[0]).toBe(firstProgram);
    expect(vi.mocked(gl.useProgram).mock.calls[3]?.[0]).toBe(secondProgram);
    expect(gl.drawArrays).toHaveBeenCalledTimes(4);
    expect(gl.createProgram).toHaveBeenCalledTimes(2);
    expect(gl.compileShader).toHaveBeenCalledTimes(compileCountAfterFailure);
  });

  it('shares one backend and scheduler across 64 previews while preserving independent surface state', async () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    await resources.getMaterial('panel');
    const clock = manualScheduler();
    const backend = fakeBackendFactory();
    const { authority, renderer } = materialRendererHarness(resources, backend, clock);

    const first = {
      ...surface('panel'),
      parameterOverrides: { u_tint: [0.2, 0.3, 0.4, 1] as [number, number, number, number] },
    };
    const second = { ...surface('panel'), width: 320, pointer: { x: 20, y: 30, pressed: true } };
    renderer.registerSurface(first);
    renderer.registerSurface(second);
    for (let index = 2; index < 64; index += 1) {
      renderer.registerSurface({ ...surface('panel'), width: 160 + index });
    }
    await Promise.resolve();
    await Promise.resolve();

    expect(backend.factory).toHaveBeenCalledTimes(1);
    expect(clock.pending).toBe(1);
    clock.flush(2500);
    expect(backend.renders).toHaveLength(64);
    expect(new Set(backend.renders.map((entry) => entry.time))).toEqual(new Set([2.5]));
    expect(clock.pending).toBe(1);
    expect(backend.renders[0]?.surface.width).toBe(160);
    expect(backend.renders[0]?.surface.parameterOverrides).toEqual({
      u_tint: [0.2, 0.3, 0.4, 1],
    });
    expect(backend.renders[1]?.surface.parameterOverrides).toBeUndefined();
    expect(backend.renders[1]?.surface.width).toBe(320);
    expect(backend.renders[1]?.surface.pointer.pressed).toBe(true);
    renderer.dispose();
    authority.dispose();
  });

  it('passes effective preview geometry and background metadata to the representative harness', async () => {
    const project = materialProject();
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      preview: { geometry: 'glyphs', background: 'light' },
    };
    const resources = createResources();
    resources.updateProject(project);
    await resources.getMaterial('panel');
    const clock = manualScheduler();
    const backend = fakeBackendFactory();
    const { authority, renderer } = materialRendererHarness(resources, backend, clock);

    renderer.registerSurface(surface('panel'));
    await Promise.resolve();
    await Promise.resolve();
    clock.flush();

    expect(backend.renders[0]?.resourcePreview).toEqual({
      geometry: 'glyphs',
      background: 'light',
    });
    renderer.dispose();
    authority.dispose();
  });

  it('keeps side-by-side groups independent while reusing the same Project resources', async () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    const firstBackend = fakeBackendFactory();
    const secondBackend = fakeBackendFactory();
    const firstClock = manualScheduler();
    const secondClock = manualScheduler();
    const firstHarness = materialRendererHarness(resources, firstBackend, firstClock);
    const secondHarness = materialRendererHarness(resources, secondBackend, secondClock);
    const first = firstHarness.renderer;
    const second = secondHarness.renderer;

    first.registerSurface(surface('panel'));
    second.registerSurface(surface('panel'));
    await Promise.resolve();
    await Promise.resolve();

    expect(firstBackend.factory).toHaveBeenCalledTimes(1);
    expect(secondBackend.factory).toHaveBeenCalledTimes(1);
    expect(resources.getMaterial('panel')).toBe(resources.getMaterial('panel'));
    first.dispose();
    second.dispose();
    firstHarness.authority.dispose();
    secondHarness.authority.dispose();
  });

  it('does not compile or schedule hidden-only surfaces and resumes when one becomes visible', async () => {
    const project = materialProject();
    project.materials.panel!.data = {
      ...defaultMaterialData('Panel'),
      shader: { fragment: { kind: 'project', path: 'shaders/panel.sc' } },
    };
    const compileShaders = vi.fn().mockResolvedValue([]);
    const resources = createResources({ compileShaders });
    resources.updateProject(project);
    const clock = manualScheduler();
    const backend = fakeBackendFactory();
    const { authority, renderer } = materialRendererHarness(resources, backend, clock);
    const registration = renderer.registerSurface(surface('panel', false));
    await Promise.resolve();
    await Promise.resolve();
    expect(clock.pending).toBe(0);
    expect(compileShaders).not.toHaveBeenCalled();

    registration.update(surface('panel', true));
    expect(clock.pending).toBe(1);
    await vi.waitFor(() => expect(compileShaders).toHaveBeenCalledTimes(1));
    renderer.dispose();
    authority.dispose();
  });

  it('keeps shader failure state isolated per preview surface', async () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    await resources.getMaterial('panel');
    const clock = manualScheduler();
    const backend = fakeBackendFactory();
    const renderSurface: MaterialPreviewSurfaceRenderer = vi.fn((_frame, nextSurface) => {
      if (nextSurface.width === 160)
        throw new MaterialPreviewShaderProgramError(true, 'panel compile failed');
    });
    const { authority, renderer } = materialRendererHarness(
      resources,
      backend,
      clock,
      renderSurface,
    );
    const firstStatus = vi.fn();
    const secondStatus = vi.fn();
    renderer.registerSurface({ ...surface('panel'), onShaderProgramStatus: firstStatus });
    renderer.registerSurface({
      ...surface('panel'),
      width: 320,
      onShaderProgramStatus: secondStatus,
    });
    await Promise.resolve();
    await Promise.resolve();
    clock.flush();

    expect(firstStatus).toHaveBeenCalledWith({ stale: true, message: 'panel compile failed' });
    expect(secondStatus).toHaveBeenCalledWith({ stale: false, message: null });
    expect(renderer.status).toEqual({ available: true, code: null, message: null });
    renderer.dispose();
    authority.dispose();
  });

  it('invalidates Project GPU resources without clearing retained shader programs', () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    const clock = manualScheduler();
    const backend = fakeBackendFactory();
    const { authority, renderer } = materialRendererHarness(resources, backend, clock);
    renderer.registerSurface(surface('panel'));

    renderer.invalidateProjectResources();

    expect(backend.backends[0]?.invalidateProjectResources).toHaveBeenCalledTimes(1);
    expect(backend.backends[0]?.reset).not.toHaveBeenCalled();
    renderer.dispose();
    authority.dispose();
  });

  it('does not publish context-loss status when disposal intentionally releases WebGL', () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    const clock = manualScheduler();
    let onContextLost: (() => void) | null = null;
    const authority = new AuthoringWebGlGroupRenderer((options) => {
      onContextLost = options.onContextLost;
      return {
        frame: vi.fn(() => ({
          timeSeconds: 0,
          beginTarget: vi.fn(),
          drawMaterial: vi.fn(),
          copyTargetToCanvas: vi.fn(),
        })),
        invalidateProjectResources: vi.fn(),
        reset: vi.fn(),
        dispose: vi.fn(() => onContextLost?.()),
      };
    }, clock.scheduler);
    const renderer = new MaterialPreviewGroupRenderer(resources, authority, vi.fn());
    renderer.connect();
    const listener = vi.fn();
    renderer.subscribe(listener);
    renderer.registerSurface(surface('panel'));

    renderer.dispose();
    authority.dispose();

    expect(renderer.status).toEqual({ available: true, code: null, message: null });
    expect(listener).not.toHaveBeenCalled();
  });

  it('centralizes context-loss status and recovers the existing group renderer', () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    const clock = manualScheduler();
    const backend = fakeBackendFactory();
    const { authority, renderer } = materialRendererHarness(resources, backend, clock);
    const listener = vi.fn();
    renderer.subscribe(listener);
    renderer.registerSurface(surface('panel'));

    backend.callbacks[0]!.onContextLost();
    expect(renderer.status).toEqual({
      available: false,
      code: 'material-preview.context-lost',
      message: 'Material preview is temporarily unavailable.',
    });
    backend.callbacks[0]!.onContextRestored();
    expect(renderer.status).toEqual({ available: true, code: null, message: null });
    expect(backend.factory).toHaveBeenCalledTimes(1);
    expect(backend.backends[0]?.reset).toHaveBeenCalledTimes(1);
    expect(listener).toHaveBeenCalledTimes(2);
    renderer.dispose();
    authority.dispose();
  });

  it('reports stable WebGL2 unavailability without scheduling any preview work', () => {
    const resources = createResources();
    resources.updateProject(materialProject());
    const clock = manualScheduler();
    const authority = new AuthoringWebGlGroupRenderer(() => null, clock.scheduler);
    const renderer = new MaterialPreviewGroupRenderer(resources, authority, vi.fn());
    renderer.connect();
    renderer.registerSurface(surface('panel'));

    expect(renderer.status).toEqual({
      available: false,
      code: 'material-preview.webgl2-unavailable',
      message: 'Material preview requires WebGL2.',
    });
    expect(clock.pending).toBe(0);
    renderer.dispose();
    authority.dispose();
  });
});
