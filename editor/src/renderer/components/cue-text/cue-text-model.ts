import type { CuePosition } from '../../../shared/project-schema/displayed-text';

/** A cue as the text view shows it. Payloads stay with the owning editor. */
export interface PlacedCue {
  id: string;
  kind: string;
  position: CuePosition;
}

/** Displayed-text boundaries. `anchor` stays put while the selection grows. */
export interface CueTextSelection {
  anchor: number;
  focus: number;
}

export function selectionRange(selection: CueTextSelection): { start: number; end: number } {
  return {
    start: Math.min(selection.anchor, selection.focus),
    end: Math.max(selection.anchor, selection.focus),
  };
}

export type CueEdge = 'start' | 'end' | 'move';

/**
 * Moves one edge, or the whole cue, by displayed characters. A span keeps at least one character
 * and stops at the neighboring spans of its kind.
 */
export function moveCueEdge(
  cue: PlacedCue,
  edge: CueEdge,
  delta: number,
  cues: readonly PlacedCue[],
  length: number,
): CuePosition {
  const { start, end } = cue.position;
  if (end === undefined)
    return { ...cue.position, start: Math.min(Math.max(start + delta, 0), length) };
  let lower = 0;
  let upper = length;
  for (const other of cues) {
    if (other.id === cue.id || other.kind !== cue.kind || other.position.end === undefined)
      continue;
    if (other.position.end <= start) lower = Math.max(lower, other.position.end);
    else if (other.position.start >= end) upper = Math.min(upper, other.position.start);
  }
  if (edge === 'move') {
    const shift = Math.min(Math.max(delta, lower - start), Math.max(upper - end, lower - start));
    return { ...cue.position, start: start + shift, end: end + shift };
  }
  if (edge === 'start')
    return {
      ...cue.position,
      start: Math.max(Math.min(start + delta, Math.min(end, upper) - 1), lower),
    };
  return { ...cue.position, end: Math.min(Math.max(end + delta, start + 1), upper) };
}

/** The word around a boundary, for double-click and Ctrl+Arrow. */
export function wordAt(units: readonly string[], boundary: number): { start: number; end: number } {
  const isWord = (index: number) => /[\p{L}\p{N}\p{M}'’_-]/u.test(units[index] ?? '');
  let start = boundary;
  let end = boundary;
  while (start > 0 && isWord(start - 1)) --start;
  while (end < units.length && isWord(end)) ++end;
  return { start, end };
}

export function nextWordBoundary(units: readonly string[], from: number, step: 1 | -1): number {
  const inWord = (at: number) => {
    const word = wordAt(units, at);
    return step > 0 ? word.end > at : word.start < at;
  };
  let at = from;
  while (at + step >= 0 && at + step <= units.length && !inWord(at)) at += step;
  const word = wordAt(units, at);
  return step > 0 ? word.end : word.start;
}

export interface CueLayout {
  /** Row above the text for each cue icon. */
  iconRows: Map<string, number>;
  iconRowCount: number;
  /** Row below the text for each span highlight. */
  spanRows: Map<string, number>;
  spanRowCount: number;
  /** Text split wherever a highlight, icon or the selection starts or ends. */
  segments: { start: number; end: number }[];
}

function firstFreeRow(rows: number[], start: number, end: number): number {
  const free = rows.findIndex((occupied) => occupied <= start);
  const row = free < 0 ? rows.length : free;
  rows[row] = end;
  return row;
}

export function layoutCues(
  cues: readonly PlacedCue[],
  length: number,
  extraBoundaries: readonly number[] = [],
): CueLayout {
  const clamp = (value: number) => Math.min(Math.max(value, 0), length);
  const ordered = [...cues].sort(
    (left, right) =>
      left.position.start - right.position.start || left.position.order - right.position.order,
  );
  const iconRows = new Map<string, number>();
  const spanRows = new Map<string, number>();
  const iconEnds: number[] = [];
  const spanEnds: number[] = [];
  const boundaries = new Set([0, length, ...extraBoundaries.map(clamp)]);
  for (const cue of ordered) {
    const start = clamp(cue.position.start);
    // An icon is about two characters wide.
    iconRows.set(cue.id, firstFreeRow(iconEnds, start, start + 2));
    boundaries.add(start);
    if (cue.position.end === undefined) continue;
    const end = clamp(cue.position.end);
    boundaries.add(end);
    if (end > start) spanRows.set(cue.id, firstFreeRow(spanEnds, start, end));
  }
  const sorted = [...boundaries].sort((left, right) => left - right);
  return {
    iconRows,
    iconRowCount: iconEnds.length,
    spanRows,
    spanRowCount: spanEnds.length,
    segments: sorted.slice(1).map((end, index) => ({ start: sorted[index]!, end })),
  };
}
