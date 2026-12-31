/**
 * Displayed-text coordinates for authored Dialogue text.
 *
 * Mirrors `engine/src/core/displayed_text.cpp`, which is authoritative: units are logical graphemes
 * counted per text run, an icon or a `{argument}` is one unit, and markup is none.
 */
export type DisplayedTextMarkup = 'plain' | 'active-text';

export interface CuePosition {
  start: number;
  order: number;
  end?: number;
}

export interface ActiveTextDiagnostic {
  offset: number;
  message: string;
}

export interface ActiveTextProjection {
  /** Displayed text between tags. Icons are separate entries. */
  runs: ({ kind: 'text'; text: string } | { kind: 'icon' })[];
  tags: string[];
  /** Displayed text up to the first unclosed tag. */
  text: string;
  diagnostics: ActiveTextDiagnostic[];
}

const pairedTags = new Set([
  'b',
  'i',
  'u',
  's',
  'font',
  'style',
  'obj',
  'size',
  'color',
  'speed',
  'fx',
  'say',
]);
const beatTags = new Set(['wait', 'fast', 'nw', 'pause', 'page']);

function scanSayTag(
  source: string,
  openBracket: number,
): { endIndex: number; operand?: string; error?: string } {
  let pos = openBracket + 5; // right after "[say="
  if (pos >= source.length || source[pos] !== '"') {
    return { endIndex: source.indexOf(']', pos), error: '[say] operand must be double-quoted.' };
  }
  ++pos;
  let operand = '';
  let error: string | undefined;
  while (pos < source.length) {
    const ch = source[pos];
    if (ch === '\\') {
      if (pos + 1 >= source.length) {
        return { endIndex: -1, error: 'Unclosed quote in [say] tag.' };
      }
      const next = source[pos + 1];
      if (next === '"' || next === '\\') {
        operand += next;
      } else {
        error ??= 'Unknown escape in [say] operand.';
      }
      pos += 2;
      continue;
    }
    if (ch === '"') {
      ++pos;
      if (pos >= source.length) {
        return { endIndex: -1, error: 'Unterminated [say] tag.' };
      }
      if (source[pos] !== ']') {
        return {
          endIndex: source.indexOf(']', pos),
          error: error ?? 'Unexpected characters after [say] operand.',
        };
      }
      if (error) return { endIndex: pos, error };
      if (operand.length === 0) {
        return { endIndex: pos, error: '[say] operand must not be empty.' };
      }
      return { endIndex: pos, operand };
    }
    operand += ch;
    ++pos;
  }
  return { endIndex: -1, error: 'Unclosed quote in [say] tag.' };
}

/** Splits ActiveText into displayed runs and tags. Malformed text keeps its readable runs. */
export function projectActiveText(source: string): ActiveTextProjection {
  const runs: ActiveTextProjection['runs'] = [];
  const tags: string[] = [];
  const diagnostics: ActiveTextDiagnostic[] = [];
  const open: string[] = [];
  let buffer = '';
  let rest = '';
  const flush = () => {
    if (buffer) runs.push({ kind: 'text', text: buffer });
    buffer = '';
  };

  for (let index = 0; index < source.length;) {
    const char = source[index]!;
    if ((char === '[' || char === ']') && source[index + 1] === char) {
      buffer += char;
      index += 2;
      continue;
    }
    if (char !== '[') {
      if (char === ']') diagnostics.push({ offset: index, message: 'Unescaped closing bracket.' });
      buffer += char;
      ++index;
      continue;
    }

    const say = source.startsWith('say=', index + 1) ? scanSayTag(source, index) : null;
    const close = say ? say.endIndex : source.indexOf(']', index + 1);
    if (close < 0) {
      diagnostics.push({
        offset: index,
        message: say?.error ?? 'Unclosed ActiveText markup token.',
      });
      rest = source.slice(index);
      break;
    }
    const token = source.slice(index, close + 1);
    const body = token.slice(1, -1);
    const inSay = open.includes('say');
    const separator = body.search(/[= ]/u);
    const name = separator < 0 ? body : body.slice(0, separator);
    let error: string | null = null;
    if (say) {
      error = inSay ? 'Nested [say] span.' : (say.error ?? null);
      if (!error) open.push('say');
    } else if (body.startsWith('/')) {
      if (open.at(-1) === body.slice(1)) open.pop();
      else error = `Unmatched or misnested closing tag: ${token}`;
    } else if (name === 'icon' && body.startsWith('icon=')) {
      if (inSay) error = '[icon] is not permitted inside [say].';
    } else if (beatTags.has(name)) {
      if (inSay) error = 'Pacing tags and page breaks are not permitted inside [say].';
    } else if (pairedTags.has(name) && name !== 'say') {
      open.push(name);
    } else {
      error = `Unknown tag or invalid operand: ${body}`;
    }
    if (error) diagnostics.push({ offset: index, message: error });
    flush();
    tags.push(token);
    if (name === 'icon' && !error) runs.push({ kind: 'icon' });
    index = close + 1;
  }
  flush();
  const text = runs.map((run) => (run.kind === 'text' ? run.text : '')).join('');
  if (rest) runs.push({ kind: 'text', text: rest });
  if (open.length > 0)
    diagnostics.push({
      offset: source.length,
      message: open.includes('say') ? 'Unclosed [say] span.' : 'Unclosed ActiveText span.',
    });
  return { runs, tags, text, diagnostics };
}

const argumentAtom = '\uFDD0';
const messageTokenPattern = /\{\{|\}\}|\{([A-Za-z_][A-Za-z0-9_-]*)\}/gu;

/** Braces are Message syntax only when the Message declares arguments. */
function atomizeArguments(source: string): string {
  let found = false;
  const atomized = source.replace(messageTokenPattern, (token, name: string | undefined) => {
    if (name === undefined) return token[0]!;
    found = true;
    return argumentAtom;
  });
  return found ? atomized : source;
}

let segmenter: Intl.Segmenter | undefined;
function graphemes(text: string): string[] {
  segmenter ??= new Intl.Segmenter('und', { granularity: 'grapheme' });
  return Array.from(segmenter.segment(text), (part) => part.segment);
}

function units(source: string, markup: DisplayedTextMarkup, lenient: boolean): string[] {
  const text = atomizeArguments(source);
  if (markup === 'plain') return graphemes(text);
  const projection = projectActiveText(text);
  // The runtime shows malformed ActiveText literally.
  if (projection.diagnostics.length > 0 && !lenient) return graphemes(text);
  return projection.runs.flatMap((run) => (run.kind === 'icon' ? ['\uFFFC'] : graphemes(run.text)));
}

export function displayedTextUnits(source: string, markup: DisplayedTextMarkup): string[] {
  return units(source, markup, false);
}

export function displayedTextLength(source: string, markup: DisplayedTextMarkup): number {
  return displayedTextUnits(source, markup).length;
}

/** One readable label per displayed unit, for showing clean prose with cue placements. */
export function displayedTextLabels(source: string, markup: DisplayedTextMarkup): string[] {
  const names = Array.from(source.matchAll(messageTokenPattern), (match) => match[1]).filter(
    (name) => name !== undefined,
  );
  return displayedTextUnits(source, markup).map((unit) => {
    if (unit === '\uFFFC') return '\u25A3';
    return unit.startsWith(argumentAtom)
      ? `{${names.shift() ?? ''}}${unit.slice(argumentAtom.length)}`
      : unit;
  });
}

interface TextPattern {
  kind: string;
  text?: string;
  cases?: Record<string, TextPattern>;
}

/** A pattern has the length of its shortest leaf, so its coordinates exist in every realization. */
export function displayedMessageLength(
  message: { text: string; pattern?: TextPattern },
  markup: DisplayedTextMarkup,
): number {
  const shortest = (pattern: TextPattern): number =>
    pattern.cases
      ? Math.min(...Object.values(pattern.cases).map(shortest))
      : displayedTextLength(pattern.text ?? '', markup);
  return message.pattern ? shortest(message.pattern) : displayedTextLength(message.text, markup);
}

/** Labels of the text placements are measured against: the shortest leaf of a pattern. */
export function displayedMessageLabels(
  message: { text: string; pattern?: TextPattern },
  markup: DisplayedTextMarkup,
): string[] {
  const shortest = (pattern: TextPattern): string[] =>
    pattern.cases
      ? Object.values(pattern.cases)
          .map(shortest)
          .reduce((best, labels) => (labels.length < best.length ? labels : best))
      : displayedTextLabels(pattern.text ?? '', markup);
  return message.pattern ? shortest(message.pattern) : displayedTextLabels(message.text, markup);
}

export function compareCuePositions(left: CuePosition, right: CuePosition): number {
  return left.start - right.start || left.order - right.order;
}

/** Text that identifies one placement in a source fingerprint. */
export function cuePlacementFingerprint(cue: { id: string; position: CuePosition }): string {
  const { start, order, end } = cue.position;
  return `${cue.id}:${start}${end === undefined ? '' : `-${end}`}:${order}`;
}

export interface CuePlacementIssue {
  index: number;
  code: 'span-unsupported' | 'span-invalid' | 'out-of-range' | 'duplicate' | 'overlap' | 'order';
  message: string;
}

export function supportsCueSpan(kind: string): boolean {
  return kind === 'voice' || kind === 'speaker-expression';
}

/** With `sourceOrdered`, cues are in source order and every durable event must keep it. */
export function validateCuePlacements(
  cues: readonly { kind: string; position: CuePosition }[],
  length: number | null,
  sourceOrdered: boolean,
): CuePlacementIssue[] {
  const issues: CuePlacementIssue[] = [];
  let previousEvent: CuePosition | null = null;
  cues.forEach((cue, index) => {
    const { start, end } = cue.position;
    if (end !== undefined && !supportsCueSpan(cue.kind))
      issues.push({
        index,
        code: 'span-unsupported',
        message: 'Only speaker Expression and Voice cues support spans.',
      });
    if (end !== undefined && end <= start)
      issues.push({
        index,
        code: 'span-invalid',
        message: 'Cue span end must be greater than its start.',
      });
    if (length !== null && Math.max(start, end ?? 0) > length)
      issues.push({
        index,
        code: 'out-of-range',
        message: `Cue position ${Math.max(start, end ?? 0)} exceeds the displayed text length ${length}.`,
      });
    let duplicate = false;
    for (const other of cues.slice(0, index)) {
      duplicate ||= compareCuePositions(other.position, cue.position) === 0;
      if (
        end !== undefined &&
        other.position.end !== undefined &&
        other.kind === cue.kind &&
        supportsCueSpan(cue.kind) &&
        start < other.position.end &&
        other.position.start < end
      )
        issues.push({
          index,
          code: 'overlap',
          message: `${cue.kind === 'voice' ? 'Voice' : 'Speaker Expression'} spans must not overlap.`,
        });
    }
    if (duplicate)
      issues.push({
        index,
        code: 'duplicate',
        message: 'Two cues share the same start and order.',
      });
    // Temporary Expression spans carry no durable event, so translations may move them freely.
    if (cue.kind === 'speaker-expression' && end !== undefined) return;
    if (
      sourceOrdered &&
      !duplicate &&
      previousEvent &&
      compareCuePositions(cue.position, previousEvent) < 0
    )
      issues.push({
        index,
        code: 'order',
        message: 'Point and Voice cues must keep their source order.',
      });
    previousEvent = cue.position;
  });
  return issues;
}

/** Keeps placements on the same displayed text after an edit. Formatting edits move nothing. */
export function rebaseCuePlacements<T extends { position: CuePosition }>(
  cues: readonly T[],
  before: string,
  after: string,
  markup: DisplayedTextMarkup,
): T[] {
  // Lenient units keep placements steady while a tag is still being typed.
  const old = units(before, markup, true);
  const next = units(after, markup, true);
  const limit = Math.min(old.length, next.length);
  let prefix = 0;
  while (prefix < limit && old[prefix] === next[prefix]) ++prefix;
  let suffix = 0;
  while (suffix < limit - prefix && old.at(-1 - suffix) === next.at(-1 - suffix)) ++suffix;
  if (prefix === old.length && prefix === next.length) return [...cues];
  const move = (boundary: number) => {
    if (boundary <= prefix) return boundary;
    if (boundary >= old.length - suffix) return boundary + next.length - old.length;
    return Math.min(boundary, next.length - suffix);
  };
  return cues.map((cue) => {
    const start = move(cue.position.start);
    const position: CuePosition = { ...cue.position, start };
    // Deleting a whole phrase leaves an empty span for validation to report, not a guess.
    if (cue.position.end !== undefined) position.end = move(cue.position.end);
    return { ...cue, position };
  });
}
