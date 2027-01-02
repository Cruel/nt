import { describe, expect, it } from 'vite-plus/test';
import { lowerLayoutContractForWire } from '../../shared/layout-contract-lowering';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import {
  defaultLayoutData,
  hudValueMatchesShape,
  isSystemLayoutCompatible,
  layoutStateShapeSchema,
  MAX_HUD_CONTRACT_EVENTS,
  MAX_HUD_CONTRACT_FIELDS,
  MAX_HUD_SHAPE_DEPTH,
  persistableValueLogicalBytes,
  resolveLayoutScalePolicy,
  validateLayoutData,
  validateSystemLayoutSettings,
  type LayoutHudShapeData,
} from '../../shared/project-schema/authoring-layouts';
import {
  buildLayoutPreviewDocumentData,
  layoutPreviewRevision,
} from '../../shared/project-schema/layout-project';

describe('authoring layouts schema', () => {
  it('provides valid default layout data and preview documents', () => {
    const project = createAuthoringProject();
    project.layouts.main = { id: 'main', label: 'Main UI', data: defaultLayoutData('Main UI') };

    const defaults = defaultLayoutData('Main UI');
    expect(defaults.preview).toEqual({ background: 'dark' });
    expect(defaults.contract).toEqual({ inputs: {}, signals: {} });
    expect(defaults.rcss.sourceText).not.toContain('pointer-events');
    expect(defaults.rcss.sourceText).toContain('.noveltea-layout-preview {\n  margin: 48px;');
    const documentDefaults = defaultLayoutData('Main UI', 'document');
    expect(documentDefaults.rml.sourceText).toContain(
      'onshow="layout_preview.on_show(event, element, document)"',
    );
    expect(documentDefaults.rml.sourceText).toContain('Lua global: 0');
    expect(documentDefaults.rml.sourceText).toContain('Saved Layout State: 0');
    expect(documentDefaults.lua.sourceText).toContain("mount:state('session')");
    expect(documentDefaults.lua.sourceText).toContain("mount:commit_state('session'");
    expect(documentDefaults.contract.state).toMatchObject({
      type: 'object',
      defaultValue: { saved_count: 0 },
    });
    expect(documentDefaults.sampleState).toEqual({ state: { saved_count: 0 } });
    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual([]);
    expect(layoutPreviewRevision(project, 'main')).toContain('main');
    expect(buildLayoutPreviewDocumentData(project, 'main')).toMatchObject({
      schema: 'noveltea.layout-preview',
      layoutId: 'main',
      label: 'Main UI',
      layoutKind: 'fragment',
      target: 'default-ui',
      scalePolicy: { ui: 'inherit', text: 'inherit' },
      contract: { inputs: [], signals: [], state: null, hud: null },
      rml: { sourceMode: 'inline' },
      rcss: { sourceMode: 'inline' },
      lua: { sourceMode: 'inline' },
      dependencies: { scripts: [] },
      preview: { background: 'dark' },
      internalTemplates: {
        hostRml: '/editor-assets/internal-preview/layout-fragment-host.rml',
        hostRcss: '/editor-assets/internal-preview/layout-fragment-host.rcss',
      },
    });
  });

  it('admits registered JSON data dependencies and rejects other Asset kinds', () => {
    const project = createAuthoringProject();
    const data = defaultLayoutData('Catalog');
    project.assets.catalog = {
      id: 'catalog',
      label: 'Catalog',
      data: {
        kind: 'data',
        source: { type: 'project-file', path: 'assets/data/Catalog.JSON' },
        aliases: [],
        extension: '.json',
        imageMetadata: null,
      },
    };
    project.layouts.main = {
      id: 'main',
      label: 'Main',
      data: {
        ...data,
        dependencies: {
          ...data.dependencies,
          data: [{ $ref: { collection: 'assets', id: 'catalog' } }],
        },
      },
    };
    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual([]);
    expect(buildLayoutPreviewDocumentData(project, 'main')).toMatchObject({
      dependencies: { data: [{ id: 'catalog', path: 'assets/data/Catalog.JSON' }] },
    });
    (project.assets.catalog.data as { kind: string }).kind = 'text';
    expect(validateLayoutData(project, 'main', project.layouts.main)).toContainEqual(
      expect.objectContaining({
        severity: 'error',
        path: '/layouts/main/data/dependencies/data/0/$ref',
      }),
    );
  });

  it('validates direct RCSS image cursors against the Layout image dependency closure', () => {
    const project = createAuthoringProject();
    project.assets.pointer = {
      id: 'pointer',
      label: 'Pointer',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/pointer.png' },
        aliases: [],
        sampling: 'nearest',
        extension: '.png',
        imageMetadata: { width: 256, height: 64, hasAlpha: true, orientation: 1 },
      },
    };
    project.assets.notes = {
      id: 'notes',
      label: 'Notes',
      data: {
        kind: 'text',
        source: { type: 'project-file', path: 'assets/text/notes.txt' },
        aliases: [],
        extension: '.txt',
        imageMetadata: null,
      },
    };
    const data = defaultLayoutData('Cursor UI');
    data.dependencies.images = [{ $ref: { collection: 'assets', id: 'pointer' } }];
    data.rcss.sourceText = `
      #quoted { cursor: image("assets/images/pointer.png"); }
      #unquoted { cursor: image(project:/assets/images/pointer.png); }
      #native { cursor: pointer; }
      #automatic { cursor: auto; }
      #dynamic { cursor: var(--cursor); }
    `;
    project.layouts.main = { id: 'main', label: 'Cursor UI', data };

    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual([]);

    data.dependencies.images = [];
    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/layouts/main/data/rcss/sourceText',
          message: expect.stringContaining('image dependency'),
        }),
      ]),
    );

    data.dependencies.images = [{ $ref: { collection: 'assets', id: 'pointer' } }];
    data.rcss.sourceText = `
      #wrong-kind { cursor: image(project:/assets/text/notes.txt); }
      #malformed { cursor: image("assets/images/pointer.png", pointer); }
      #unknown { cursor: poitner; }
    `;
    const diagnostics = validateLayoutData(project, 'main', project.layouts.main);
    expect(diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ message: expect.stringContaining('not an Image Asset') }),
        expect.objectContaining({ message: expect.stringContaining('exactly one image source') }),
        expect.objectContaining({ message: expect.stringContaining("Unknown cursor 'poitner'") }),
      ]),
    );
  });

  it('reserves the built-in Inventory fallback Layout ID', () => {
    const project = createAuthoringProject();
    project.layouts['builtin-inventory'] = {
      id: 'builtin-inventory',
      label: 'Collision',
      data: defaultLayoutData('Collision'),
    };

    expect(
      validateLayoutData(project, 'builtin-inventory', project.layouts['builtin-inventory']),
    ).toContainEqual(
      expect.objectContaining({
        path: '/layouts/builtin-inventory',
        message: expect.stringContaining('reserved'),
      }),
    );
  });

  it('validates Layout contract input defaults against declared types', () => {
    const project = createAuthoringProject();
    const valid = defaultLayoutData('Main UI');
    valid.contract = {
      inputs: { count: { type: 'integer', nullable: false, defaultValue: 3 } },
      signals: {
        confirm: {
          fields: { accepted: { type: 'boolean', nullable: false, required: true } },
        },
      },
    };
    project.layouts.main = { id: 'main', label: 'Main UI', data: valid };
    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual([]);

    project.layouts.main.data = {
      ...valid,
      contract: {
        ...valid.contract,
        inputs: { count: { type: 'integer', nullable: false, defaultValue: 'three' } },
      },
    };
    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: expect.stringContaining('/contract/inputs/count/defaultValue'),
          category: 'Layouts',
        }),
      ]),
    );
  });

  it('validates recursive Layout State Shapes and defaults', () => {
    const project = createAuthoringProject();
    const data = defaultLayoutData('Stateful UI');
    data.contract.state = {
      type: 'object',
      nullable: false,
      fields: {
        page: { required: true, shape: { type: 'integer', nullable: false } },
        filters: {
          required: false,
          shape: {
            type: 'array',
            nullable: false,
            items: { type: 'string', nullable: false },
          },
        },
      },
      defaultValue: { page: 1, filters: ['all'] },
    };
    project.layouts.stateful = { id: 'stateful', label: 'Stateful UI', data };
    expect(validateLayoutData(project, 'stateful', project.layouts.stateful)).toEqual([]);

    project.layouts.stateful.data = {
      ...data,
      contract: {
        ...data.contract,
        state: { ...data.contract.state, defaultValue: { page: 'one' } },
      },
    };
    expect(validateLayoutData(project, 'stateful', project.layouts.stateful)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: expect.stringContaining('/contract/state/defaultValue') }),
      ]),
    );
  });

  it('resolves omitted scale policy from the authored target', () => {
    expect(resolveLayoutScalePolicy('scene-overlay', undefined)).toEqual({
      ui: 'ignore',
      text: 'inherit',
    });
    expect(resolveLayoutScalePolicy('room-overlay', undefined)).toEqual({
      ui: 'ignore',
      text: 'inherit',
    });
    expect(resolveLayoutScalePolicy('custom-overlay', undefined)).toEqual({
      ui: 'ignore',
      text: 'inherit',
    });
    expect(resolveLayoutScalePolicy('default-ui', undefined)).toEqual({
      ui: 'inherit',
      text: 'inherit',
    });
    expect(resolveLayoutScalePolicy('scene-overlay', { ui: 'inherit', text: 'ignore' })).toEqual({
      ui: 'inherit',
      text: 'ignore',
    });
  });

  it('reports missing dependency refs', () => {
    const project = createAuthoringProject();
    project.layouts.main = {
      id: 'main',
      label: 'Main UI',
      data: {
        ...defaultLayoutData('Main UI'),
        dependencies: {
          images: [{ $ref: { collection: 'assets', id: 'missing-image' } }],
          fonts: [],
          stylesheets: [],
          scripts: [],
          materials: [emptyMaterialApplication('missing-material')],
        },
      },
    };

    expect(validateLayoutData(project, 'main', project.layouts.main)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/layouts/main/data/dependencies/images/0/$ref' }),
        expect.objectContaining({
          path: '/layouts/main/data/dependencies/materials/0/material/$ref',
        }),
      ]),
    );
  });

  it('warns when fragment RML contains full document tags', () => {
    const project = createAuthoringProject();
    project.layouts.widget = {
      id: 'widget',
      label: 'Widget',
      data: {
        ...defaultLayoutData('Widget', 'fragment'),
        rml: {
          sourceMode: 'inline',
          sourceText: '<rml><body><button>Bad fragment</button></body></rml>',
          sourceAsset: null,
        },
      },
    };

    expect(validateLayoutData(project, 'widget', project.layouts.widget)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          path: '/layouts/widget/data/rml/sourceText',
          severity: 'warning',
        }),
      ]),
    );
  });

  it('validates contract.hud, HUD-only any, limits, logical bytes, and sampleState.hud', () => {
    // Deterministic logical byte accounting shared with native core::persistable_value_logical_bytes.
    expect(persistableValueLogicalBytes(null)).toBe(1);
    expect(persistableValueLogicalBytes(true)).toBe(1);
    expect(persistableValueLogicalBytes(42)).toBe(8);
    expect(persistableValueLogicalBytes('hé')).toBe(4 + 3);
    expect(persistableValueLogicalBytes([null, true])).toBe(4 + 1 + 1);
    expect(persistableValueLogicalBytes({ a: 1 })).toBe(4 + (4 + 1 + 8));

    // Persisted State Shape rejects `any` at root and nested inside object/array.
    expect(layoutStateShapeSchema.safeParse({ type: 'any', nullable: false }).success).toBe(false);
    expect(
      layoutStateShapeSchema.safeParse({
        type: 'array',
        nullable: false,
        items: { type: 'any', nullable: true },
      }).success,
    ).toBe(false);

    const project = createAuthoringProject();
    const baseData = defaultLayoutData('Minimap HUD', 'fragment');
    const nestedShape = (depth: number): LayoutHudShapeData =>
      depth === 1
        ? { type: 'integer', nullable: false, defaultValue: 0 }
        : { type: 'array', nullable: false, items: nestedShape(depth - 1) };

    const validHud = {
      fields: {
        markers: {
          type: 'array' as const,
          nullable: false,
          items: {
            type: 'object' as const,
            nullable: false,
            fields: {
              id: { required: true, shape: { type: 'string' as const, nullable: false } },
              meta: { required: false, shape: { type: 'any' as const, nullable: true } },
            },
          },
          defaultValue: [{ id: 'door', meta: { open: false } }],
        },
        payload: { type: 'any' as const, nullable: false, defaultValue: { x: 1, label: 'ok' } },
        deep_ok: nestedShape(MAX_HUD_SHAPE_DEPTH),
      },
      events: {
        select_marker: {
          fields: {
            marker_id: { required: true, shape: { type: 'string' as const, nullable: false } },
            extra: { required: false, shape: { type: 'any' as const, nullable: true } },
          },
        },
      },
    };
    validHud.fields.deep_ok.defaultValue = Array.from({ length: MAX_HUD_SHAPE_DEPTH - 1 }).reduce<
      number | unknown[]
    >((acc) => [acc], 1) as never;

    project.layouts.minimap = {
      id: 'minimap',
      label: 'Minimap HUD',
      data: {
        ...baseData,
        contract: { inputs: {}, signals: {}, hud: validHud },
        sampleState: { hud: { payload: [1, 2, 3] } },
      },
    };
    expect(validateLayoutData(project, 'minimap', project.layouts.minimap)).toEqual([]);
    expect(isSystemLayoutCompatible(project.layouts.minimap.data)).toBe(false);
    expect(buildLayoutPreviewDocumentData(project, 'minimap')).toMatchObject({
      contract: {
        hud: {
          fields: expect.arrayContaining([
            expect.objectContaining({ id: 'markers' }),
            expect.objectContaining({ id: 'payload' }),
          ]),
          events: [expect.objectContaining({ id: 'select_marker' })],
        },
      },
      sampleState: { hud: { payload: [1, 2, 3] } },
    });

    // Missing default, depth 17, 65 fields, and 65 events are rejected with field-level paths.
    const missingDefault = validateLayoutData(project, 'minimap', {
      id: 'minimap',
      label: 'Minimap HUD',
      data: {
        ...baseData,
        contract: {
          inputs: {},
          signals: {},
          hud: { fields: { hp: { type: 'integer', nullable: false } }, events: {} },
        },
      },
    });
    expect(missingDefault).toContainEqual(
      expect.objectContaining({
        path: expect.stringContaining('/contract/hud/fields/hp/defaultValue'),
      }),
    );

    const tooDeep = validateLayoutData(project, 'minimap', {
      id: 'minimap',
      label: 'Minimap HUD',
      data: {
        ...baseData,
        contract: {
          inputs: {},
          signals: {},
          hud: {
            fields: { too_deep: { ...nestedShape(MAX_HUD_SHAPE_DEPTH + 1), defaultValue: [] } },
            events: {},
          },
        },
      },
    });
    expect(tooDeep).toContainEqual(
      expect.objectContaining({ path: expect.stringContaining('/contract/hud/fields/too_deep') }),
    );

    const fields64: Record<string, LayoutHudShapeData> = {};
    for (let i = 0; i < MAX_HUD_CONTRACT_FIELDS; i += 1)
      fields64[`f_${i}`] = { type: 'integer', nullable: false, defaultValue: i };
    const events64: Record<string, { fields: Record<string, never> }> = {};
    for (let i = 0; i < MAX_HUD_CONTRACT_EVENTS; i += 1) events64[`e_${i}`] = { fields: {} };
    expect(
      validateLayoutData(project, 'minimap', {
        id: 'minimap',
        label: 'Minimap HUD',
        data: {
          ...baseData,
          contract: { inputs: {}, signals: {}, hud: { fields: fields64, events: events64 } },
        },
      }),
    ).toEqual([]);
    expect(
      validateLayoutData(project, 'minimap', {
        id: 'minimap',
        label: 'Minimap HUD',
        data: {
          ...baseData,
          contract: {
            inputs: {},
            signals: {},
            hud: {
              fields: {
                ...fields64,
                f_extra: { type: 'integer', nullable: false, defaultValue: 0 },
              },
              events: { ...events64, e_extra: { fields: {} } },
            },
          },
        },
      }),
    ).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/layouts/minimap/data/contract/hud/fields' }),
        expect.objectContaining({ path: '/layouts/minimap/data/contract/hud/events' }),
      ]),
    );

    // sampleState.hud rejects undeclared fields and values incompatible with shape.
    expect(
      validateLayoutData(project, 'minimap', {
        id: 'minimap',
        label: 'Minimap HUD',
        data: {
          ...project.layouts.minimap.data,
          sampleState: { hud: { unknown: 1, payload: null } },
        },
      }),
    ).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/layouts/minimap/data/sampleState/hud/unknown' }),
        expect.objectContaining({ path: '/layouts/minimap/data/sampleState/hud/payload' }),
      ]),
    );
    expect(hudValueMatchesShape({ type: 'any', nullable: false }, Number.NaN)).toBe(false);
  });

  it('validates camera feed ports, <nt-camera-feed> markup, and unsupported contexts', () => {
    const project = createAuthoringProject();
    const baseData = defaultLayoutData('Evidence Viewer', 'document');
    project.layouts.viewer = {
      id: 'viewer',
      label: 'Evidence Viewer',
      data: {
        ...baseData,
        target: 'default-ui',
        contract: {
          inputs: {},
          signals: {},
          feeds: { evidence_cam: { forwardInput: true }, backdrop: {} },
        },
        rml: {
          sourceMode: 'inline',
          sourceText:
            '<rml><body><nt-camera-feed port="evidence_cam" fit="contain"/><nt-camera-feed port="evidence_cam" fit="cover" crop-x="0.25" crop-width="0.5" flip-x="true"/></body></rml>',
          sourceAsset: null,
        },
        sampleState: {},
      },
    };
    expect(validateLayoutData(project, 'viewer', project.layouts.viewer)).toEqual([]);
    // A port that does not ask for input is display only, and the runtime always sees which.
    expect(lowerLayoutContractForWire(project.layouts.viewer.data.contract).feeds).toEqual([
      { id: 'backdrop', forwardInput: false },
      { id: 'evidence_cam', forwardInput: true },
    ]);

    // Undeclared literal port, bad fit, out-of-bounds crop, and WorldOverlay target fail.
    const badMarkup = validateLayoutData(project, 'viewer', {
      id: 'viewer',
      label: 'Evidence Viewer',
      data: {
        ...project.layouts.viewer.data,
        target: 'room-overlay',
        rml: {
          sourceMode: 'inline',
          sourceText:
            '<rml><body><nt-camera-feed port="missing_cam" fit="zoom" crop-x="0.8" crop-width="0.5"/></body></rml>',
          sourceAsset: null,
        },
      },
    });
    expect(badMarkup).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/layouts/viewer/data/target' }),
        expect.objectContaining({
          path: '/layouts/viewer/data/rml/sourceText',
          message: expect.stringContaining('missing_cam'),
        }),
        expect.objectContaining({
          path: '/layouts/viewer/data/rml/sourceText',
          message: expect.stringContaining('fit'),
        }),
        expect.objectContaining({
          path: '/layouts/viewer/data/rml/sourceText',
          message: expect.stringContaining('horizontal crop'),
        }),
      ]),
    );

    // Feed-bearing Layouts cannot be assigned to fixed system roles.
    expect(isSystemLayoutCompatible(project.layouts.viewer.data)).toBe(false);
    project.settings.ui = {
      systemLayouts: { title: { $ref: { collection: 'layouts', id: 'viewer' } } },
    };
    expect(validateSystemLayoutSettings(project)).toEqual(
      expect.arrayContaining([
        expect.objectContaining({ path: '/settings/ui/systemLayouts/title/$ref' }),
      ]),
    );
  });
});
