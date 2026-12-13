import { z } from 'zod';
import {
  authoringLocalizationSchema,
  localizationAssetTargetSchema,
} from '../project-schema/authoring-localization';
import { authoringRecordSchemas } from '../project-schema/authoring-records';
import { authoringTypographySchema } from '../project-schema/authoring-typography';
import { convertYamlReferences } from './sparse-record-yaml-source';
import { workspaceManifestSchema } from './workspace-manifest-schema';

const localizedAssets = z.record(z.string(), localizationAssetTargetSchema);

/** A working-source import owns physical YAML, not normalized editor patch values. */
export function assertWorkspaceYamlReferences(path: string, source: unknown): void {
  const record = /^records\/([^/]+)\//.exec(path);
  let schema: z.ZodType | undefined;
  if (record && Object.hasOwn(authoringRecordSchemas, record[1]!))
    schema = authoringRecordSchemas[record[1] as keyof typeof authoringRecordSchemas];
  else if (path === 'project.yaml') schema = workspaceManifestSchema;
  else if (path === 'typography.yaml') schema = authoringTypographySchema;
  else if (path === 'i18n/project.yaml') schema = authoringLocalizationSchema;
  else if (/^i18n\/assets\/[^/]+\.yaml$/.test(path)) schema = localizedAssets;
  if (schema)
    convertYamlReferences(
      schema,
      source,
      'read',
      path === 'project.yaml' || path === 'typography.yaml'
        ? path
        : path.startsWith('i18n/assets/')
          ? 'i18n/assets/*.yaml'
          : 'root',
    );
}
