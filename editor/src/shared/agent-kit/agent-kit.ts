import { loadDocExamples } from './doc-examples';
import { createHash } from 'node:crypto';
import { z } from 'zod';
import { systemLayoutRoleValues, type SystemLayoutRole } from '../project-schema/authoring-layouts';
import {
  createNovelTeaRawSchemaFiles,
  createNovelTeaCompactReferenceFiles,
} from '../project-schema/schema-reference';
import { renderLuaApiStubs } from '../project-schema/lua-api-reference';
import { renderStageControllerApiStubs } from '../project-schema/stage-controller-api-reference';
export {
  createNovelTeaCompactReferenceFiles,
  createNovelTeaRawSchemaFiles,
  createNovelTeaWebsiteSchemaReference,
} from '../project-schema/schema-reference';
import { PROJECT_WORKSPACE_SCHEMA_VERSION } from '../project-workspace/project-workspace-contracts';
import { NOVELTEA_VERSION } from '../product-version';
import {
  docExamplesRoot,
  loadAgentKitProvenance,
  loadAgentKitSourceFiles,
  loadAgentKitSystemLayoutSourceFiles,
} from './source';

export const NOVELTEA_AGENT_KIT_SCHEMA = 'noveltea.agent-kit.manifest' as const;

const provenanceSourceIdSchema = z.string().regex(/^[a-z][a-z0-9]*(?:[.-][a-z0-9]+)*$/);
const provenanceSourceSchema = z.discriminatedUnion('kind', [
  z
    .object({
      kind: z.literal('repository'),
      repository: z.string().min(1),
      revision: z.string().min(1),
      version: z.string().min(1).optional(),
    })
    .strict(),
  z
    .object({
      kind: z.literal('web'),
      url: z.string().min(1),
      version: z.string().min(1).optional(),
    })
    .strict(),
]);
const provenanceWatchSchema = z
  .object({
    input: z
      .string()
      .min(1)
      .refine(
        (value) => !/\.(?:cpp|cc|cxx|c|h|hpp)(?:$|[# ])/i.test(value),
        'Agent-kit provenance watches must never reference C/C++ implementation files.',
      ),
    sha256: z.string().regex(/^[0-9a-f]{64}$/),
  })
  .strict();
const provenanceDocumentSchema = z
  .object({
    reviewed: z.string().regex(/^\d{4}-\d{2}-\d{2}$/),
    strategy: z.string().min(1),
    sources: z
      .array(
        z
          .object({
            source: provenanceSourceIdSchema,
            areas: z.array(z.string().min(1)).min(1),
          })
          .strict(),
      )
      .min(1),
    watches: z.array(provenanceWatchSchema).min(1),
  })
  .strict();
const agentKitProvenanceSchema = z
  .object({
    sources: z.record(provenanceSourceIdSchema, provenanceSourceSchema),
    documents: z.record(z.string().min(1), provenanceDocumentSchema),
  })
  .strict();

export type NovelTeaAgentKitProvenance = z.infer<typeof agentKitProvenanceSchema>;

const systemLayoutReferenceByRole: Readonly<
  Record<
    SystemLayoutRole,
    {
      readonly document: string | null;
      readonly supportingFiles: readonly string[];
    }
  >
> = {
  title: {
    document: 'ui/title/default-title.rml',
    supportingFiles: ['ui/title/default-title.rcss'],
  },
  'game-hud': {
    document: 'ui/runtime/runtime_game.rml',
    supportingFiles: ['ui/runtime/runtime_game.rcss'],
  },
  'pause-menu': {
    document: 'ui/menu/pause-menu.rml',
    supportingFiles: ['ui/menu/pause-menu.rcss'],
  },
  'save-menu': {
    document: 'ui/menu/save-menu.rml',
    supportingFiles: ['ui/menu/system-menu.rcss'],
  },
  'load-menu': {
    document: 'ui/menu/load-menu.rml',
    supportingFiles: ['ui/menu/system-menu.rcss'],
  },
  'settings-menu': {
    document: 'ui/menu/settings-menu.rml',
    supportingFiles: ['ui/menu/system-menu.rcss'],
  },
  'text-log': {
    document: 'ui/menu/text-log.rml',
    supportingFiles: ['ui/menu/system-menu.rcss'],
  },
  modal: {
    document: 'ui/menu/modal.rml',
    supportingFiles: ['ui/menu/system-menu.rcss'],
  },
  'debug-overlay': { document: null, supportingFiles: [] },
  'command-builder': {
    document: 'ui/runtime/command-builder.rml',
    supportingFiles: ['ui/runtime/command-builder.rcss'],
  },
  'scene-text': {
    document: 'ui/runtime/scene-text.rml',
    supportingFiles: ['ui/runtime/scene-presentation.rcss'],
  },
  'scene-choice': {
    document: 'ui/runtime/scene-choice.rml',
    supportingFiles: ['ui/runtime/scene-presentation.rcss'],
  },
  dialogue: {
    document: 'ui/runtime/dialogue.rml',
    supportingFiles: ['ui/runtime/runtime_game.rcss', 'ui/runtime/vn-buttons.rml'],
  },
  licenses: {
    document: 'ui/menu/licenses.rml',
    supportingFiles: ['ui/menu/system-menu.rcss', 'ui/menu/licenses.rcss'],
  },
};

function compareCodePoints(left: string, right: string): number {
  return left < right ? -1 : left > right ? 1 : 0;
}

function canonicalizeJson(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(canonicalizeJson);
  if (!value || typeof value !== 'object') return value;
  return Object.fromEntries(
    Object.entries(value as Readonly<Record<string, unknown>>)
      .sort(([left], [right]) => compareCodePoints(left, right))
      .map(([key, nested]) => [key, canonicalizeJson(nested)]),
  );
}

function jsonText(value: unknown): string {
  return `${JSON.stringify(canonicalizeJson(value), null, 2)}\n`;
}

function systemLayoutManifestText(
  systemLayoutSourceFiles: Readonly<Record<string, string>>,
): string {
  const indexed = new Set<string>();
  function layoutEntry(
    id: string,
    reference: { readonly document: string | null; readonly supportingFiles: readonly string[] },
  ) {
    for (const relativePath of [reference.document, ...reference.supportingFiles]) {
      if (relativePath === null) continue;
      if (!Object.hasOwn(systemLayoutSourceFiles, relativePath))
        throw new Error(
          `Built-in Layout reference for '${id}' requires missing source '${relativePath}'.`,
        );
      indexed.add(relativePath);
    }
    return {
      builtinFallback: reference.document !== null,
      document: reference.document,
      authoringUrl: reference.document === null ? null : `system|/${reference.document}`,
      supportingFiles: reference.supportingFiles,
    };
  }

  const roles = Object.fromEntries(
    systemLayoutRoleValues.map((role) => [
      role,
      layoutEntry(role, systemLayoutReferenceByRole[role]),
    ]),
  );
  const contextual = {
    'verb-menu': layoutEntry('verb-menu', {
      document: 'ui/runtime/verb-menu.rml',
      supportingFiles: ['ui/runtime/verb-menu.rcss', 'ui/runtime/verb-menu.lua'],
    }),
    inventory: layoutEntry('inventory', {
      document: 'ui/runtime/inventory.rml',
      supportingFiles: ['ui/runtime/inventory.rcss', 'ui/runtime/inventory.lua'],
    }),
    'vn-controls': layoutEntry('vn-controls', {
      document: 'ui/runtime/vn-controls.rml',
      supportingFiles: ['ui/runtime/runtime_game.rcss', 'ui/runtime/vn-buttons.rml'],
    }),
  };

  const baselineLayers = [
    {
      id: 'rmlui-html4',
      path: 'ui/baseline/rmlui-html4.rcss',
      authoringUrl: 'system|/ui/baseline/rmlui-html4.rcss',
    },
    {
      id: 'noveltea',
      path: 'ui/baseline/noveltea.rcss',
      authoringUrl: 'system|/ui/baseline/noveltea.rcss',
    },
  ] as const;
  for (const layer of baselineLayers) {
    if (!Object.hasOwn(systemLayoutSourceFiles, layer.path))
      throw new Error(`Universal RCSS baseline requires missing source '${layer.path}'.`);
    indexed.add(layer.path);
  }

  for (const relativePath of Object.keys(systemLayoutSourceFiles)) {
    if (!indexed.has(relativePath))
      throw new Error(`Unindexed built-in Layout source '${relativePath}'.`);
  }

  return jsonText({
    schema: 'noveltea.agent-kit.system-layouts',
    baselines: {
      implicit: true,
      appliesTo: [
        'built-in-system-layouts',
        'project-layouts',
        'fragments',
        'focused-previews',
        'runtime-ui-utility-documents',
      ],
      cascade: [...baselineLayers, { id: 'template-rcss' }, { id: 'document-rcss' }],
    },
    roles,
    contextual,
  });
}

export interface NovelTeaAgentKitPayload {
  readonly manifestText: string;
  readonly files: Readonly<Record<string, string>>;
}

function normalizeAgentKitProvenance(
  value: unknown,
  sourceFiles: Readonly<Record<string, string>>,
): NovelTeaAgentKitProvenance {
  const provenance = agentKitProvenanceSchema.parse(value);
  const sourcePaths = Object.keys(sourceFiles).sort(compareCodePoints);
  const documentPaths = Object.keys(provenance.documents).sort(compareCodePoints);
  if (
    sourcePaths.length !== documentPaths.length ||
    sourcePaths.some((sourcePath, index) => sourcePath !== documentPaths[index])
  )
    throw new Error(
      'Agent-kit provenance must declare exactly one entry for every hand-authored agent-kit source file.',
    );

  for (const [documentPath, document] of Object.entries(provenance.documents)) {
    for (const reference of document.sources) {
      if (!Object.hasOwn(provenance.sources, reference.source))
        throw new Error(
          `Agent-kit provenance for '${documentPath}' references unknown source '${reference.source}'.`,
        );
    }
  }

  return canonicalizeJson(provenance) as NovelTeaAgentKitProvenance;
}

export function createNovelTeaAgentKitPayload(
  sourceFiles: Readonly<Record<string, string>> = loadAgentKitSourceFiles(),
  provenanceSource: unknown = loadAgentKitProvenance(),
  systemLayoutSourceFiles: Readonly<Record<string, string>> = loadAgentKitSystemLayoutSourceFiles(),
): NovelTeaAgentKitPayload {
  const files: Record<string, string> = { ...sourceFiles };
  for (const [relativePath, text] of Object.entries(createNovelTeaRawSchemaFiles()))
    files[`schemas/${relativePath}`] = text;
  for (const [relativePath, text] of Object.entries(createNovelTeaCompactReferenceFiles()))
    files[`reference/${relativePath}`] = text;
  files['types/noveltea.lua'] = renderLuaApiStubs(undefined, [renderStageControllerApiStubs()]);
  for (const { id, title, excerpts } of loadDocExamples(docExamplesRoot())) {
    files[`examples/${id}.md`] =
      [
        `# ${title}`,
        `Source: \`tests/doc-examples/${id}/\``,
        ...excerpts.map(
          ({ file, language, text }) => `## \`${file}\`\n\n~~~${language}\n${text.trimEnd()}\n~~~`,
        ),
      ].join('\n\n') + '\n';
  }
  for (const [relativePath, text] of Object.entries(systemLayoutSourceFiles))
    files[`system-layouts/${relativePath}`] = text;
  files['system-layouts/manifest.json'] = systemLayoutManifestText(systemLayoutSourceFiles);

  const sortedFiles = Object.fromEntries(
    Object.entries(files).sort(([left], [right]) => compareCodePoints(left, right)),
  );
  const hashes = Object.fromEntries(
    Object.entries(sortedFiles).map(([relativePath, text]) => [
      relativePath,
      `sha256:${createHash('sha256').update(text, 'utf8').digest('hex')}`,
    ]),
  );
  const manifest = {
    schema: NOVELTEA_AGENT_KIT_SCHEMA,
    cliVersion: NOVELTEA_VERSION,
    projectWorkspaceVersion: PROJECT_WORKSPACE_SCHEMA_VERSION,
    files: hashes,
    provenance: normalizeAgentKitProvenance(provenanceSource, sourceFiles),
  };
  return {
    manifestText: `${JSON.stringify(manifest, null, 2)}\n`,
    files: Object.freeze(sortedFiles),
  };
}
