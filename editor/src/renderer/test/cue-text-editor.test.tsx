import { fireEvent, render, screen } from '@testing-library/react';
import { useState } from 'react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';

import { CueTextEditor } from '@/components/cue-text/CueTextEditor';
import {
  layoutCues,
  moveCueEdge,
  nextWordBoundary,
  wordAt,
  type CueTextSelection,
  type PlacedCue,
} from '@/components/cue-text/cue-text-model';
import { displayedTextLabels } from '../../shared/project-schema/displayed-text';

const span = (id: string, start: number, end: number, kind = 'speaker-expression'): PlacedCue => ({
  id,
  kind,
  position: { start, end, order: 0 },
});
const point = (id: string, start: number, kind = 'camera'): PlacedCue => ({
  id,
  kind,
  position: { start, order: 0 },
});

describe('cue text model', () => {
  it('stops spans at neighbors of their kind and at the text', () => {
    const cues = [span('a', 2, 4), span('b', 6, 8), span('voice', 0, 10, 'voice'), point('p', 9)];
    const move = (index: number, edge: 'start' | 'end' | 'move', delta: number) => {
      const { start, end } = moveCueEdge(cues[index]!, edge, delta, cues, 10);
      return [start, end];
    };
    expect(move(0, 'end', 9)).toEqual([2, 6]);
    expect(move(0, 'end', -9)).toEqual([2, 3]);
    expect(move(1, 'start', -9)).toEqual([4, 8]);
    expect(move(0, 'move', 9)).toEqual([4, 6]);
    expect(move(0, 'move', -9)).toEqual([0, 2]);
    expect(move(3, 'move', 9)).toEqual([10, undefined]);
  });

  it('stacks overlapping cues in rows and splits text at their boundaries', () => {
    const layout = layoutCues([span('a', 0, 5), span('v', 2, 8, 'voice'), span('b', 5, 8)], 10);
    expect([...layout.spanRows.values()]).toEqual([0, 1, 0]);
    expect(layout.segments.map((segment) => segment.start)).toEqual([0, 2, 5, 8]);
    expect(layoutCues([point('p', 3), point('q', 3)], 10).iconRowCount).toBe(2);
  });

  it('finds words and labels icons and arguments without markup', () => {
    const units = displayedTextLabels('[b]Hi[/b] {name} [icon=key]', 'active-text');
    expect(units).toEqual(['H', 'i', ' ', '{name}', ' ', '\u25A3']);
    const words = Array.from('one two');
    expect(wordAt(words, 5)).toEqual({ start: 4, end: 7 });
    expect(nextWordBoundary(words, 0, 1)).toBe(3);
    expect(nextWordBoundary(words, 3, 1)).toBe(7);
    expect(nextWordBoundary(words, 7, -1)).toBe(4);
  });
});

function Harness({
  cues,
  onPlace,
  onRemove,
}: {
  cues: PlacedCue[];
  onPlace: (id: string, position: PlacedCue['position']) => void;
  onRemove?: (id: string) => void;
}) {
  const [selection, setSelection] = useState<CueTextSelection>({ anchor: 0, focus: 0 });
  return (
    <CueTextEditor
      label="Text"
      units={Array.from('Hello brave world')}
      cues={cues}
      issues={[{ cueId: cues[0]!.id, message: 'Broken' }]}
      selection={selection}
      selectedCueId={null}
      onSelectionChange={setSelection}
      onSelectCue={() => {}}
      onPlace={onPlace}
      onRemove={onRemove}
    />
  );
}

describe('CueTextEditor', () => {
  afterEach(() => {
    Reflect.deleteProperty(document, 'caretPositionFromPoint');
  });

  it('selects words by keyboard, moves boundaries and repairs a placement', () => {
    const onPlace = vi.fn();
    const onRemove = vi.fn();
    render(
      <Harness
        cues={[span('smile', 6, 11), point('p', 2)]}
        onPlace={onPlace}
        onRemove={onRemove}
      />,
    );
    const text = screen.getByRole('textbox', { name: 'Text' });
    expect(text.textContent).toBe('Hello brave world');
    expect(text.querySelector('[data-cue-spans="smile"]')?.textContent).toBe('brave');

    const end = screen.getByRole('slider', { name: 'End of Expression cue smile' });
    fireEvent.keyDown(end, { key: 'ArrowRight' });
    expect(onPlace).toHaveBeenLastCalledWith('smile', { start: 6, end: 12, order: 0 });
    fireEvent.keyDown(screen.getByRole('button', { name: 'Camera cue p' }), { key: 'ArrowLeft' });
    expect(onPlace).toHaveBeenLastCalledWith('p', { start: 1, order: 0 });

    expect(
      (screen.getByRole('button', { name: 'Use selection' }) as HTMLButtonElement).disabled,
    ).toBe(true);
    fireEvent.keyDown(text, { key: 'ArrowRight', ctrlKey: true, shiftKey: true });
    fireEvent.click(screen.getByRole('button', { name: 'Use selection' }));
    expect(onPlace).toHaveBeenLastCalledWith('smile', { start: 0, end: 5, order: 0 });
    fireEvent.click(screen.getByRole('button', { name: 'Remove cue' }));
    expect(onRemove).toHaveBeenCalledWith('smile');
  });

  it('commits one placement for a whole boundary drag', () => {
    const onPlace = vi.fn();
    render(<Harness cues={[span('smile', 6, 11)]} onPlace={onPlace} />);
    const text = screen.getByRole('textbox', { name: 'Text' });
    // The pointer x coordinate stands in for a character offset.
    Object.assign(document, {
      caretPositionFromPoint: (x: number) => {
        const segment = [...text.querySelectorAll<HTMLElement>('[data-cue-text-start]')].find(
          (item) => {
            const start = Number(item.dataset.cueTextStart);
            return x >= start && x <= start + (item.textContent?.length ?? 0);
          },
        )!;
        return {
          offsetNode: segment.firstChild!,
          offset: x - Number(segment.dataset.cueTextStart),
        };
      },
    });
    const end = screen.getByRole('slider', { name: 'End of Expression cue smile' });
    fireEvent.pointerDown(end, { button: 0, clientX: 11 });
    fireEvent.pointerMove(text, { clientX: 13 });
    fireEvent.pointerMove(text, { clientX: 16 });
    expect(onPlace).not.toHaveBeenCalled();
    fireEvent.pointerUp(text, { clientX: 16 });
    expect(onPlace).toHaveBeenCalledTimes(1);
    expect(onPlace).toHaveBeenCalledWith('smile', { start: 6, end: 16, order: 0 });
  });
});
