import { isAuthoringCollectionKey } from './project-schema/authoring-collections';
import { isSpeechOwner } from './project-schema/authoring-speech';

/** Map physical observer hints to the native structured reconciliation lane.
 * The native owner, not this mapping, admits the actual disk bytes. */
export function nativeOwnersForChangedSources(paths: readonly string[]): string[] {
  const owners = new Set<string>();
  for (const path of paths) {
    if (path === 'project.yaml') owners.add('project');
    else if (path === 'editor.yaml') owners.add('editor');
    else if (path === 'traits.yaml') owners.add('traits');
    else if (path === 'typography.yaml') owners.add('typography');
    else if (/^i18n\/(?:project|messages|usage-notes|tracking|orphans)\.yaml$/.test(path))
      owners.add(path);
    else if (/^i18n\/(?:locales|assets)\/[^/]+\.yaml$/.test(path)) owners.add(path);
    else {
      const layout = /^records\/layouts\/([^/]+)\/layout\.yaml$/.exec(path);
      const speech = /^(speech\/[^/]+)\.json$/.exec(path);
      const record = /^records\/([^/]+)\/([^/]+)\.yaml$/.exec(path);
      if (speech) {
        if (isSpeechOwner(speech[1]!)) owners.add(speech[1]!);
      } else if (layout) owners.add(`layouts/${layout[1]}`);
      else if (record && isAuthoringCollectionKey(record[1]))
        owners.add(`${record[1]}/${record[2]}`);
    }
  }
  return [...owners].sort();
}

/** Only native-staged text can have a working baseline to reconcile. This
 * maps eligible paths; actual admission is checked by the native owner. */
export function nativeTextReconciliationOwner(path: string): string | null {
  if (
    /^(?:scripts|assets)\/(?:[a-zA-Z0-9_.-]+\/)*[a-zA-Z0-9_.-]+\.(?:lua|rml|rcss)$/u.test(path) ||
    /^records\/layouts\/[a-z][a-z0-9-]*\/layout\.(?:lua|rml|rcss)$/u.test(path) ||
    /^shaders\/(?:[a-zA-Z0-9_.-]+\/)*[a-zA-Z0-9_.-]+\.sc$/u.test(path)
  )
    return `source:${path}`;
  return null;
}
