import { existsSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadDocExamples } from '../../../editor/src/shared/agent-kit/doc-examples';

function resolveDocExamplesRoot(): string {
  const candidates = [
    path.resolve(process.cwd(), '../tests/doc-examples'),
    path.resolve(process.cwd(), 'tests/doc-examples'),
    fileURLToPath(new URL('../../../tests/doc-examples', import.meta.url)),
  ];
  const found = candidates.find((candidate) => existsSync(candidate));
  if (!found) {
    throw new Error(`Could not locate tests/doc-examples (checked: ${candidates.join(', ')}).`);
  }
  return found;
}

const cached = loadDocExamples(resolveDocExamplesRoot());

export function getDocExampleExcerpt(projectId: string, file: string) {
  const project = cached.find((entry) => entry.id === projectId);
  if (!project) throw new Error(`Unknown doc example project '${projectId}'.`);
  const excerpt = project.excerpts.find((entry) => entry.file === file);
  if (!excerpt) throw new Error(`Unknown excerpt '${file}' in doc example '${projectId}'.`);
  return excerpt;
}
