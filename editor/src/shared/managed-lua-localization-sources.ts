import { analyzeManagedLuaLocalization } from './authoring-source-downstream';
import {
  collectAuthoringLuaSources,
  type AuthoringLuaSourceDescriptor,
} from './authoring-native-lua-sources';
import type { AuthoringProject } from './project-schema/authoring-project';
import {
  localizationOwnerKey,
  localizationSourceKey,
  localizationTrackingFingerprint,
  type LocalizationSourceCandidate,
  type LocalizationSourceOccurrenceCandidate,
} from './localization-source-tracking';

export interface ManagedLuaLocalizationSource {
  readonly sourceKey: string;
  readonly source: LocalizationSourceCandidate;
  readonly text: string;
  readonly diagnostics: ReturnType<typeof analyzeManagedLuaLocalization>['diagnostics'];
  readonly occurrences: readonly ReturnType<
    typeof analyzeManagedLuaLocalization
  >['occurrences'][number][];
}

function normalizeLuaTrackingText(value: string): string {
  return value
    .replace(/--\[(=*)\[[\s\S]*?\]\1\]/gu, '')
    .replace(/--[^\r\n]*/gu, '')
    .replace(/\s+/gu, '');
}

export function collectManagedLuaLocalizationSources(
  project: AuthoringProject,
  sourceDescriptors: readonly AuthoringLuaSourceDescriptor[] = collectAuthoringLuaSources(project),
  includeSourcesWithoutMessages = true,
): readonly ManagedLuaLocalizationSource[] {
  const result: ManagedLuaLocalizationSource[] = [];
  const seenPaths = new Set<string>();
  for (const descriptor of sourceDescriptors) {
    if (descriptor.sourceKind !== 'lua' || descriptor.inlineText === undefined) continue;
    // The source-view consumer only needs actual managed messages; avoid hashing
    // unrelated Lua sources, while localization sync retains its full inventory.
    if (!includeSourcesWithoutMessages && !descriptor.inlineText.includes('Text')) continue;
    if (seenPaths.has(descriptor.sourcePath)) continue;
    seenPaths.add(descriptor.sourcePath);
    const analyzed = analyzeManagedLuaLocalization(descriptor.inlineText);
    if (!includeSourcesWithoutMessages && analyzed.occurrences.length === 0) continue;
    const ownerKey = localizationOwnerKey(descriptor.semanticOwner);
    const occurrenceCandidates: LocalizationSourceOccurrenceCandidate[] = analyzed.occurrences.map(
      (occurrence, ordinal) => {
        const call = descriptor.inlineText!.slice(
          occurrence.callStartUtf16,
          occurrence.callEndUtf16,
        );
        const structuralEdits = [
          {
            start: occurrence.sourceLiteral.regionStartUtf16 - occurrence.callStartUtf16,
            end: occurrence.sourceLiteral.regionEndUtf16 - occurrence.callStartUtf16,
            replacement: '<source>',
          },
          ...(occurrence.metadataStartUtf16 === undefined ||
          occurrence.metadataEndUtf16 === undefined
            ? []
            : [
                {
                  start: occurrence.metadataStartUtf16 - occurrence.callStartUtf16,
                  end: occurrence.metadataEndUtf16 - occurrence.callStartUtf16,
                  replacement: '<metadata>',
                },
              ]),
        ].sort((left, right) => right.start - left.start);
        let structural = call;
        for (const edit of structuralEdits)
          structural = `${structural.slice(0, edit.start)}${edit.replacement}${structural.slice(edit.end)}`;
        const before = descriptor.inlineText!.slice(
          Math.max(0, occurrence.callStartUtf16 - 96),
          occurrence.callStartUtf16,
        );
        const after = descriptor.inlineText!.slice(
          occurrence.callEndUtf16,
          Math.min(descriptor.inlineText!.length, occurrence.callEndUtf16 + 96),
        );
        return {
          ordinal,
          structuralFingerprint: localizationTrackingFingerprint(
            `${occurrence.kind}|${normalizeLuaTrackingText(structural)}`,
          ),
          anchorFingerprint: localizationTrackingFingerprint(
            `${normalizeLuaTrackingText(before)}|<message>|${normalizeLuaTrackingText(after)}`,
          ),
          sourceFingerprint: localizationTrackingFingerprint(occurrence.source),
          sourceSnapshot: occurrence.source,
          ...(occurrence.context === undefined ? {} : { contextSnapshot: occurrence.context }),
          ...(occurrence.translatorNote === undefined
            ? {}
            : { translatorNoteSnapshot: occurrence.translatorNote }),
        };
      },
    );
    const source: LocalizationSourceCandidate = {
      family: 'lua',
      ownerKey,
      sourcePath: descriptor.sourcePath,
      sourceSnapshotFingerprint: localizationTrackingFingerprint(descriptor.inlineText),
      occurrences: Object.freeze(occurrenceCandidates),
    };
    result.push({
      sourceKey: localizationSourceKey('lua', ownerKey, descriptor.sourcePath),
      source,
      text: descriptor.inlineText,
      diagnostics: analyzed.diagnostics,
      occurrences: analyzed.occurrences,
    });
  }
  return Object.freeze(result.sort((a, b) => a.sourceKey.localeCompare(b.sourceKey)));
}
