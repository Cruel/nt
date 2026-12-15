import type { AuthoringProject } from './project-schema/authoring-project';
import {
  localizationOwnerKey,
  localizationSourceKey,
  localizationTrackingFingerprint,
  type LocalizationSourceCandidate,
  type LocalizationSourceOccurrenceCandidate,
} from './localization-source-tracking';

export interface RmlLocalizationSource {
  readonly sourceKey: string;
  readonly source: LocalizationSourceCandidate;
  readonly layoutId: string;
  readonly text: string;
  readonly localNodes: readonly NtTrNode[];
}

interface AttributeSpan {
  name: string;
  value: string | null;
  start: number;
  end: number;
}

interface NtTrNode {
  start: number;
  openEnd: number;
  contentStart: number;
  contentEnd: number;
  end: number;
  selfClosing: boolean;
  openTag: string;
  content: string;
  attributes: readonly AttributeSpan[];
  nested: boolean;
}

function tagEnd(source: string, start: number): number {
  let quote: '"' | "'" | null = null;
  for (let index = start; index < source.length; index += 1) {
    const character = source[index];
    if (quote) {
      if (character === quote) quote = null;
      continue;
    }
    if (character === '"' || character === "'") quote = character;
    else if (character === '>') return index + 1;
  }
  return -1;
}

function parseAttributes(openTag: string): readonly AttributeSpan[] {
  const attributes: AttributeSpan[] = [];
  const nameEnd = openTag.search(/[\s/>]/u);
  if (nameEnd < 0) return attributes;
  let cursor = nameEnd;
  while (cursor < openTag.length) {
    while (/\s/u.test(openTag[cursor] ?? '')) cursor += 1;
    if (cursor >= openTag.length || openTag[cursor] === '>' || openTag[cursor] === '/') break;
    const start = cursor;
    while (cursor < openTag.length && !/[\s=/>]/u.test(openTag[cursor] ?? '')) cursor += 1;
    const name = openTag.slice(start, cursor);
    while (/\s/u.test(openTag[cursor] ?? '')) cursor += 1;
    let value: string | null = null;
    if (openTag[cursor] === '=') {
      cursor += 1;
      while (/\s/u.test(openTag[cursor] ?? '')) cursor += 1;
      const quote = openTag[cursor];
      if (quote === '"' || quote === "'") {
        cursor += 1;
        const valueStart = cursor;
        while (cursor < openTag.length && openTag[cursor] !== quote) cursor += 1;
        value = openTag.slice(valueStart, cursor);
        if (cursor < openTag.length) cursor += 1;
      } else {
        const valueStart = cursor;
        while (cursor < openTag.length && !/[\s/>]/u.test(openTag[cursor] ?? '')) cursor += 1;
        value = openTag.slice(valueStart, cursor);
      }
    }
    attributes.push({ name, value, start, end: cursor });
  }
  return attributes;
}

function findNtTrNodes(source: string): { nodes: readonly NtTrNode[]; malformed: boolean } {
  const nodes: NtTrNode[] = [];
  const pattern = /<\/?nt-tr(?=[\s/>])/giu;
  let match: RegExpExecArray | null;
  while ((match = pattern.exec(source))) {
    if (match[0].startsWith('</')) continue;
    const start = match.index;
    const openEnd = tagEnd(source, pattern.lastIndex);
    if (openEnd < 0) return { nodes, malformed: true };
    const openTag = source.slice(start, openEnd);
    const selfClosing = /\/\s*>$/u.test(openTag);
    if (selfClosing) {
      nodes.push({
        start,
        openEnd,
        contentStart: openEnd,
        contentEnd: openEnd,
        end: openEnd,
        selfClosing: true,
        openTag,
        content: '',
        attributes: parseAttributes(openTag),
        nested: false,
      });
      pattern.lastIndex = openEnd;
      continue;
    }

    const innerPattern = /<\/?nt-tr(?=[\s/>])/giu;
    innerPattern.lastIndex = openEnd;
    let depth = 1;
    let nested = false;
    let closeStart = -1;
    let closeEnd = -1;
    let inner: RegExpExecArray | null;
    while ((inner = innerPattern.exec(source))) {
      const closing = inner[0].startsWith('</');
      if (closing) {
        depth -= 1;
        if (depth === 0) {
          closeStart = inner.index;
          closeEnd = tagEnd(source, innerPattern.lastIndex);
          break;
        }
      } else {
        nested = true;
        const nestedOpenEnd = tagEnd(source, innerPattern.lastIndex);
        if (nestedOpenEnd < 0) return { nodes, malformed: true };
        if (!/\/\s*>$/u.test(source.slice(inner.index, nestedOpenEnd))) depth += 1;
        innerPattern.lastIndex = nestedOpenEnd;
      }
    }
    if (closeStart < 0 || closeEnd < 0) return { nodes, malformed: true };
    nodes.push({
      start,
      openEnd,
      contentStart: openEnd,
      contentEnd: closeStart,
      end: closeEnd,
      selfClosing: false,
      openTag,
      content: source.slice(openEnd, closeStart),
      attributes: parseAttributes(openTag),
      nested,
    });
    pattern.lastIndex = closeEnd;
  }
  return { nodes, malformed: false };
}

function attribute(node: NtTrNode, name: string): AttributeSpan | undefined {
  return node.attributes.find((candidate) => candidate.name.toLowerCase() === name);
}

function normalizeRmlTrackingMarkup(value: string): string {
  return value
    .replace(/>([^<]+)</gu, (_match, text: string) => `>${text.trim() === '' ? '' : '<text>'}<`)
    .replace(/\s+/gu, ' ')
    .trim();
}

export function collectRmlLocalizationSources(
  project: AuthoringProject,
): readonly RmlLocalizationSource[] {
  const result: RmlLocalizationSource[] = [];
  for (const [layoutId, record] of Object.entries(project.layouts).sort(([left], [right]) =>
    left.localeCompare(right),
  )) {
    const data = record.data;
    if (!data || typeof data !== 'object' || !('rml' in data)) continue;
    const rml = (data as { rml?: { sourceMode?: string; sourceText?: string } }).rml;
    if (rml?.sourceMode !== 'inline' || typeof rml.sourceText !== 'string') continue;
    const parsed = findNtTrNodes(rml.sourceText);
    if (parsed.malformed) continue;
    const localNodes = parsed.nodes.filter((node) => !attribute(node, 'key')?.value?.trim());
    const ownerKey = localizationOwnerKey({ kind: 'record', collection: 'layouts', id: layoutId });
    const sourcePath = `/layouts/${layoutId}/data/rml/sourceText`;
    const occurrences: LocalizationSourceOccurrenceCandidate[] = localNodes.map((node, ordinal) => {
      const openTag = node.openTag.replace(/\s+/gu, ' ').trim();
      const before = rml.sourceText!.slice(Math.max(0, node.start - 128), node.start);
      const after = rml.sourceText!.slice(
        node.end,
        Math.min(rml.sourceText!.length, node.end + 128),
      );
      return {
        ordinal,
        structuralFingerprint: localizationTrackingFingerprint(
          `${openTag}|${normalizeRmlTrackingMarkup(node.content)}`,
        ),
        anchorFingerprint: localizationTrackingFingerprint(
          `${normalizeRmlTrackingMarkup(before)}|<nt-tr>|${normalizeRmlTrackingMarkup(after)}`,
        ),
        sourceFingerprint: localizationTrackingFingerprint(node.content),
        sourceSnapshot: node.content,
      };
    });
    const source: LocalizationSourceCandidate = {
      family: 'rml',
      ownerKey,
      sourcePath,
      sourceSnapshotFingerprint: localizationTrackingFingerprint(rml.sourceText),
      occurrences: Object.freeze(occurrences),
    };
    result.push({
      sourceKey: localizationSourceKey('rml', ownerKey, sourcePath),
      source,
      layoutId,
      text: rml.sourceText,
      localNodes: Object.freeze(localNodes),
    });
  }
  return Object.freeze(result.sort((a, b) => a.sourceKey.localeCompare(b.sourceKey)));
}
