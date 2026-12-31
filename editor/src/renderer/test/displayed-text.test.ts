import { describe, expect, it } from 'vite-plus/test';
import {
  displayedMessageLength,
  displayedTextLength,
  rebaseCuePlacements,
  validateCuePlacements,
  type DisplayedTextMarkup,
} from '../../shared/project-schema/displayed-text';

describe('displayed text coordinates', () => {
  // Keep these cases equal to tests/core/displayed_text_tests.cpp, which owns the rule.
  it.each<[string, DisplayedTextMarkup, number]>([
    ['', 'plain', 0],
    ['e\u0301tude', 'plain', 5],
    ['👨‍👩‍👧🇧🇷!', 'plain', 3],
    ['a ש\u05C1ל', 'plain', 4],
    ['[b]Hi[/b]', 'plain', 9],
    ['[b]Hi[/b][wait] [[x]]', 'active-text', 6],
    ['A[icon=coin]B', 'active-text', 3],
    ['[say="Doctor"]Dr.[/say] No', 'active-text', 6],
    ['One[page]Two', 'active-text', 6],
    ['Hi {name}!', 'plain', 5],
    ['{{x}} {name}', 'plain', 5],
    ['{{x}}', 'plain', 5],
  ])('measures %j as %s', (source, markup, length) => {
    expect(displayedTextLength(source, markup)).toBe(length);
  });

  it('measures a pattern by its shortest leaf', () => {
    const leaf = (text: string) => ({ kind: 'text', text });
    expect(
      displayedMessageLength(
        {
          text: 'unused',
          pattern: { kind: 'plural', cases: { one: leaf('One {count}'), other: leaf('{count}s') } },
        },
        'plain',
      ),
    ).toBe(2);
  });

  it('separates free Expression spans from ordered events', () => {
    const codes = (cues: [string, number, number?, number?][], ordered = true) =>
      validateCuePlacements(
        cues.map(([kind, start, end, order = 0]) => ({
          kind,
          position: { start, order, ...(end === undefined ? {} : { end }) },
        })),
        10,
        ordered,
      ).map((issue) => issue.code);
    expect(
      codes([
        ['speaker-expression', 6, 9],
        ['stage', 1],
        ['voice', 2, 5],
      ]),
    ).toEqual([]);
    expect(
      codes([
        ['voice', 5, 8],
        ['voice', 0, 4],
      ]),
    ).toEqual(['order']);
    expect(
      codes([
        ['speaker-expression', 0, 5],
        ['speaker-expression', 4, 6],
      ]),
    ).toEqual(['overlap']);
    expect(codes([['stage', 0, 5]])).toEqual(['span-unsupported']);
    expect(codes([['voice', 5, 5]])).toEqual(['span-invalid']);
    expect(codes([['voice', 5, 11]])).toEqual(['out-of-range']);
    expect(
      codes([
        ['stage', 5],
        ['stage', 5],
      ]),
    ).toEqual(['duplicate']);
  });

  it('keeps placements on the same displayed text after an edit', () => {
    const rebase = (before: string, after: string, start: number, end?: number) => {
      const position = { start, order: 0, ...(end === undefined ? {} : { end }) };
      const [cue] = rebaseCuePlacements([{ position }], before, after, 'active-text');
      return [cue!.position.start, cue!.position.end];
    };
    expect(rebase('Hello there', '[b]Hello[/b] there', 6, 11)).toEqual([6, 11]);
    expect(rebase('Dr. No', '[say="Doctor"]Dr.[/say] No', 4)).toEqual([4, undefined]);
    // A tag that is still being typed moves nothing before it.
    expect(rebase('Hello there', 'Hello [bthere', 3)).toEqual([3, undefined]);
    expect(rebase('Hello there', 'Oh, Hello there', 6, 11)).toEqual([10, 15]);
    expect(rebase('Hello there', 'Hello', 6, 11)).toEqual([5, 5]);
  });
});
