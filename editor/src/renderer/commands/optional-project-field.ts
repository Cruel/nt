import type { CommandRequest } from './command-types';
import { nativeFieldJsonPatches } from './native-field-json-patches';
import { getJsonAtPointer, hasJsonAtPointer } from '@/project/json-pointer';
import type { JsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';

/** UI absence is represented by null in the field scheduler, but these optional
 * authored properties are omitted on the wire rather than serialized as null. */
export function optionalProjectFieldCommand(
  saveUnitId: string,
  path: string,
  label: string,
  value: JsonValue,
): CommandRequest {
  const document = useProjectStore.getState().document;
  if (!document) throw new Error('No Project is open.');
  const exists = hasJsonAtPointer(document, path);
  return {
    type: 'project.applyPatch',
    label,
    payload:
      value === null
        ? exists
          ? [{ op: 'remove', path }]
          : []
        : exists
          ? nativeFieldJsonPatches(getJsonAtPointer(document, path), value, path)
          : [{ op: 'add', path, value }],
    originSaveUnitId: saveUnitId,
    persistencePolicy: 'manual-save',
  };
}
