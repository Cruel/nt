import { assetDataFromImportMetadata } from './authoring-assets';
import { defaultLayoutData } from './authoring-layouts';
import { emptyMaterialApplication } from './authoring-material-applications';
import { defaultMaterialData } from './authoring-materials';
import { createAuthoringProject } from './authoring-project';
import { defaultRoomData, roomAssetRef, roomRoomRef } from './authoring-rooms';
export const PLATFORM_EXPORT_ACCEPTANCE_FIXTURE_REVISION = '2026-10-09.1' as const;
export const PLATFORM_EXPORT_ACCEPTANCE_FIXTURE_SHADER_PATH = 'shaders/fixture.fs.sc' as const;
export const PLATFORM_EXPORT_ACCEPTANCE_FIXTURE_SHADER_SOURCE = `$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

SAMPLER2D(s_texColor, 0);

void main()
{
    vec4 color = v_color0 * texture2D(s_texColor, v_texcoord0);
    gl_FragColor = noveltea_premultiply_alpha(color);
}
`;

export function createPlatformExportAcceptanceFixture() {
  const project = createAuthoringProject({
    id: 'platform-export-acceptance',
    name: 'Platform Export Acceptance',
    version: PLATFORM_EXPORT_ACCEPTANCE_FIXTURE_REVISION,
  });
  const assets = [
    ['app-icon', 'image', 'assets/images/app-icon.png'],
    ['backdrop', 'image', 'assets/images/backdrop.png'],
    ['body-font', 'font', 'assets/fonts/body.ttf'],
    ['theme-music', 'audio', 'assets/audio/theme.wav'],
    ['startup-lua', 'text', 'assets/scripts/startup.lua'],
  ] as const;
  for (const [id, kind, assetPath] of assets) {
    const metadata =
      kind === 'image'
        ? {
            kind,
            projectRelativePath: assetPath,
            imageMetadata: { width: 1024, height: 1024, hasAlpha: true, orientation: 1 as const },
          }
        : { kind, projectRelativePath: assetPath, imageMetadata: null };
    project.assets[id] = {
      id,
      label: id,
      data: assetDataFromImportMetadata(metadata),
    };
  }

  project.materials['fixture-material'] = {
    id: 'fixture-material',
    label: 'Fixture Material',
    data: {
      ...defaultMaterialData('Fixture Material', 'engine-2d'),
      shader: {
        fragment: { kind: 'project', path: PLATFORM_EXPORT_ACCEPTANCE_FIXTURE_SHADER_PATH },
      },
    },
  };
  const layout = defaultLayoutData('Fixture HUD');
  layout.rml.sourceText = '<rml><body><p id="save-status">Ready</p></body></rml>';
  layout.rcss.sourceText = "body { font-family: 'Liberation Sans'; }";
  layout.lua.sourceText =
    'function save_and_reload() Game.save("fixture"); Game.load("fixture") end';
  layout.dependencies.fonts = [{ $ref: { collection: 'assets', id: 'body-font' } }];
  project.layouts['fixture-hud'] = { id: 'fixture-hud', label: 'Fixture HUD', data: layout };

  const foyer = defaultRoomData('Foyer');
  foyer.description.source = { kind: 'inline', text: 'A fixture with [b]rich text[/b].' };
  foyer.stages = [
    {
      inline: {
        id: 'default',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'background',
            plane: 'world-background',
            visual: { kind: 'image', image: roomAssetRef('backdrop') },
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
            materialApplication: emptyMaterialApplication('fixture-material'),
          },
        ],
      },
    },
  ];
  foyer.scriptHooks = [
    {
      hook: 'after-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'bootstrap' } },
        export: 'fixture_after_enter',
      },
    },
  ];
  foyer.exits = [
    {
      id: 'continue',
      label: 'Continue',
      direction: 'east',
      target: roomRoomRef('gallery'),
      condition: { kind: 'always' },
      onRejected: [],
    },
  ];
  const foyerMount = foyer.stages[0]!;
  if (!('inline' in foyerMount)) throw new Error('Fixture requires an Inline Stage.');
  foyerMount.inline.nodes.push({
    id: 'hud',
    plane: 'world-overlay',
    canvasLayout: {
      layout: { $ref: { collection: 'layouts', id: 'fixture-hud' } },
      mode: 'screen',
      condition: { kind: 'always' },
      order: 0,
    },
  });
  const gallery = defaultRoomData('Gallery');
  gallery.description.source = { kind: 'inline', text: 'Navigation reached the gallery.' };
  project.rooms.foyer = { id: 'foyer', label: 'Foyer', traits: [], data: foyer };
  project.rooms.gallery = {
    id: 'gallery',
    label: 'Gallery',
    traits: [],
    data: gallery,
  };
  project.entrypoint = { kind: 'room', id: 'foyer' };
  project.scripts.bootstrap!.data = {
    kind: 'script-module',
    source: {
      kind: 'inline-lua',
      source:
        'fixture_started = true\nreturn { fixture_after_enter = function() fixture_visited = true end }\n',
    },
  };
  project.editor.recordMetadata.assets = Object.fromEntries(
    assets.map(([id]) => [id, { tags: ['export-fixture'] }]),
  );
  project.typography = {
    defaultFontFamily: 'body-font',
    fontFamilies: {
      'body-font': {
        regular: { $ref: { collection: 'assets', id: 'body-font' } },
        syntheticStyles: true,
      },
    },
    fallbackFontStack: [],
    styles: {},
  };
  const app = project.settings.app as Record<string, unknown>;
  app.icon = { $ref: { collection: 'assets', id: 'app-icon' } };
  app.applicationId = 'org.noveltea.platformexportacceptance';
  app.saveNamespace = 'org.noveltea.platformexportacceptance';
  app.displayName = 'Platform Export Acceptance';
  app.shortName = 'Export Acceptance';
  app.versionName = PLATFORM_EXPORT_ACCEPTANCE_FIXTURE_REVISION;
  return project;
}
