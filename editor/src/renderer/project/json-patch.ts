import { buildJsonPointer, parseJsonPointer, type JsonPointer } from './json-pointer';
import { isJsonObject, type JsonValue } from './json-value';

export type JsonPatchOperation =
  | { op: 'add'; path: JsonPointer; value: JsonValue }
  | { op: 'replace'; path: JsonPointer; value: JsonValue }
  | { op: 'remove'; path: JsonPointer };

export interface JsonPatchApplyResult {
  document: JsonValue;
  inversePatches: JsonPatchOperation[];
  touchedPaths: JsonPointer[];
}

export class JsonPatchError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'JsonPatchError';
  }
}

// Patch values belong to the caller. Copy only the incoming subtree, never the
// rest of the document, before making the newly published objects immutable.
function immutableCopy(value: JsonValue): JsonValue {
  if (Array.isArray(value)) return Object.freeze(value.map(immutableCopy)) as JsonValue;
  if (isJsonObject(value))
    return Object.freeze(
      Object.fromEntries(Object.entries(value).map(([key, child]) => [key, immutableCopy(child)])),
    );
  return value;
}

export function applyJsonPatchOperation(
  document: JsonValue,
  operation: JsonPatchOperation,
): JsonPatchApplyResult {
  const segments = parseJsonPointer(operation.path);
  if (segments.length === 0) {
    if (operation.op === 'remove') throw new JsonPatchError('Cannot remove the document root.');
    return {
      document: immutableCopy(operation.value),
      inversePatches: [{ op: 'replace', path: '', value: immutableCopy(document) }],
      touchedPaths: [''],
    };
  }

  const actualSegments: string[] = [];
  let inverse!: JsonPatchOperation;
  let touchedPath!: JsonPointer;

  function visit(value: JsonValue, depth: number): JsonValue {
    const key = segments[depth]!;
    const leaf = depth === segments.length - 1;
    if (Array.isArray(value)) {
      const index = key === '-' && leaf && operation.op === 'add' ? value.length : Number(key);
      const adding = leaf && operation.op === 'add';
      if (!Number.isInteger(index) || index < 0 || index > value.length)
        throw new JsonPatchError(`Invalid array index '${key}' for ${operation.path}.`);
      if (!adding && index >= value.length)
        throw new JsonPatchError(`Array index does not exist for ${operation.path}.`);
      actualSegments.push(String(index));
      const next = value.slice();
      const path = buildJsonPointer(actualSegments);
      if (!leaf) next[index] = visit(value[index]!, depth + 1);
      else if (operation.op === 'add') {
        next.splice(index, 0, immutableCopy(operation.value));
        inverse = { op: 'remove', path };
      } else if (operation.op === 'replace') {
        next[index] = immutableCopy(operation.value);
        inverse = { op: 'replace', path, value: immutableCopy(value[index]!) };
      } else {
        next.splice(index, 1);
        inverse = { op: 'add', path, value: immutableCopy(value[index]!) };
      }
      // Insertions/removals shift sibling indices, so the array is the affected
      // subtree, including an append followed by its inverse removal.
      if (leaf)
        touchedPath =
          operation.op === 'replace' ? path : buildJsonPointer(actualSegments.slice(0, -1));
      return Object.freeze(next) as JsonValue;
    }

    if (isJsonObject(value)) {
      const hadKey = Object.hasOwn(value, key);
      if (leaf && operation.op === 'add' ? hadKey : !hadKey) {
        throw new JsonPatchError(
          hadKey
            ? `Object key already exists for add operation: ${operation.path}`
            : `Object key does not exist for ${operation.op} operation: ${operation.path}`,
        );
      }
      actualSegments.push(key);
      const next = { ...value };
      if (!leaf) {
        Object.defineProperty(next, key, {
          value: visit(value[key]!, depth + 1),
          enumerable: true,
          writable: true,
          configurable: true,
        });
      } else {
        const path = buildJsonPointer(actualSegments);
        touchedPath = path;
        if (operation.op === 'remove') {
          inverse = { op: 'add', path, value: immutableCopy(value[key]!) };
          delete next[key];
        } else {
          inverse =
            operation.op === 'add'
              ? { op: 'remove', path }
              : { op: 'replace', path, value: immutableCopy(value[key]!) };
          Object.defineProperty(next, key, {
            value: immutableCopy(operation.value),
            enumerable: true,
            writable: true,
            configurable: true,
          });
        }
      }
      return Object.freeze(next);
    }
    throw new JsonPatchError(
      `Parent path is not an object or array: ${buildJsonPointer(actualSegments)}`,
    );
  }

  const next = visit(document, 0);
  return { document: next, inversePatches: [inverse], touchedPaths: [touchedPath] };
}

export function applyJsonPatch(
  document: JsonValue,
  patches: readonly JsonPatchOperation[],
): JsonPatchApplyResult {
  let current = document;
  const inversePatches: JsonPatchOperation[] = [];
  const touchedPaths = new Set<JsonPointer>();
  for (const patch of patches) {
    const applied = applyJsonPatchOperation(current, patch);
    current = applied.document;
    inversePatches.unshift(...applied.inversePatches);
    for (const path of applied.touchedPaths) touchedPaths.add(path);
  }
  return {
    document: current,
    inversePatches,
    touchedPaths: [...touchedPaths].sort((a, b) => a.localeCompare(b)),
  };
}
