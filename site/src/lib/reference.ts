import {
  createNovelTeaSharedReference,
  createNovelTeaWebsiteSchemaReference,
  type NovelTeaSchemaReferenceDocument,
} from '../../../editor/src/shared/project-schema/schema-reference';

export interface RmlUiContractField {
  readonly kind: string;
  readonly type?: string;
  readonly ref?: string;
  readonly enum?: readonly (string | number)[];
  readonly items?: {
    readonly kind: string;
    readonly type?: string;
    readonly ref?: string;
  };
  readonly fields?: Readonly<Record<string, RmlUiContractField>>;
  readonly description?: string;
}

export function getDocsChannel() {
  const isLatest = import.meta.env.NOVELTEA_DOCS_RENDER_CHANNEL === 'latest';
  const releaseVersion = import.meta.env.NOVELTEA_DOCS_RELEASE_VERSION?.trim() || undefined;
  const docsRoot = isLatest ? '/docs' : '/docs/dev';
  return { isLatest, releaseVersion, docsRoot };
}

export function getReferenceData() {
  const reference = createNovelTeaWebsiteSchemaReference();
  const shared = createNovelTeaSharedReference();
  const workspaceDocuments: NovelTeaSchemaReferenceDocument[] = [];
  const recordDocuments: NovelTeaSchemaReferenceDocument[] = [];
  for (const document of reference.documents) {
    if (document.id.startsWith('records/')) recordDocuments.push(document);
    else workspaceDocuments.push(document);
  }
  return { reference, shared, workspaceDocuments, recordDocuments };
}

export function formatRmlUiFieldType(field: RmlUiContractField): string {
  if (field.kind === 'scalar') {
    if (field.enum?.length) return field.enum.map((value) => JSON.stringify(value)).join(' | ');
    return field.type ?? 'scalar';
  }
  if (field.kind === 'object') return field.ref ?? 'object';
  if (field.kind === 'dynamic-object') return 'object (dynamic)';
  if (field.kind === 'array' && field.items) {
    return `${field.items.kind === 'scalar' ? field.items.type : field.items.ref}[]`;
  }
  return field.kind;
}

export function formatParams(
  params: readonly { readonly name: string; readonly type: string; readonly optional?: boolean }[],
): string {
  return params
    .map((param) => `${param.name}${param.optional ? '?' : ''}: ${param.type}`)
    .join(', ');
}

export function slugifyHeading(value: string): string {
  return value
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '');
}

export function contractTopicLinks(docsRoot: string) {
  return [
    {
      href: `${docsRoot}/reference/materials/`,
      title: 'Materials',
      description: 'Shader roles, reserved renderer inputs, presets, default parameters, and sampler policies.',
    },
    {
      href: `${docsRoot}/reference/stage-attachments/`,
      title: 'Stage Node attachments',
      description: '2D/3D coordinate-space rules, exclusivity groups, conflicts, requirements, and overlay pairings.',
    },
    {
      href: `${docsRoot}/reference/rmlui-data-model/`,
      title: 'RmlUi data model & callbacks',
      description: 'Read-only noveltea model roots, projection types, data-rml allowlist, callbacks, and nt-* elements.',
    },
    {
      href: `${docsRoot}/reference/lua-api/`,
      title: 'Runtime Lua API',
      description: 'Return conventions, capability profiles, handle types, namespaces, and internal helpers.',
    },
    {
      href: `${docsRoot}/reference/stage-controller-api/`,
      title: 'Stage Controller API',
      description: 'Execution rules, resource budgets, authority profiles, lifecycle exports, handles, events, and options.',
    },
    {
      href: `${docsRoot}/reference/cli/`,
      title: 'CLI commands',
      description: 'Standalone noveltea CLI syntax, flags, validation, playback, formatting, and export commands.',
    },
  ];
}
