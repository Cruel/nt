import { describe, expect, it, vi } from 'vite-plus/test';
import { render, screen, fireEvent } from '@testing-library/react';
import {
  DiagnosticList,
  diagnosticDetailsText,
  type EditorDiagnosticItem,
} from '../diagnostics/DiagnosticList';

describe('Problems diagnostic source origin (#629)', () => {
  it('mounts and prepares only the visible portion of a large Problems list', () => {
    const items: EditorDiagnosticItem[] = Array.from({ length: 24_000 }, (_, index) => ({
      severity: 'error',
      message: `Finding ${index}`,
    }));
    const prepareItem = vi.fn((item: EditorDiagnosticItem) => item);
    // Supply layout dimensions for the existing JSDOM virtualizer.
    const height = vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(250);
    const width = vi.spyOn(HTMLElement.prototype, 'offsetWidth', 'get').mockReturnValue(900);
    try {
      const { container } = render(
        <div data-bottom-panel-scroll>
          <DiagnosticList compact virtualize items={items} prepareItem={prepareItem} />
        </div>,
      );
      const rows = () => container.querySelectorAll('[data-diagnostic-index]');
      expect(rows().length).toBeGreaterThan(0);
      expect(rows().length).toBeLessThan(50);
      expect(prepareItem.mock.calls.length).toBeLessThan(100);
      expect(screen.getByText('Finding 0')).toBeInTheDocument();
      const viewport = container.querySelector<HTMLElement>('[data-bottom-panel-scroll]')!;
      viewport.scrollTop = 25 * 1000;
      fireEvent.scroll(viewport);
      expect(screen.getByText('Finding 1000')).toBeInTheDocument();
      expect(screen.queryByText('Finding 0')).not.toBeInTheDocument();
      expect(rows().length).toBeLessThan(50);
    } finally {
      height.mockRestore();
      width.mockRestore();
    }
  });

  it.each([false, true])(
    'keeps large grouped findings virtualized (multiple categories: %s)',
    (multiple) => {
      const items: EditorDiagnosticItem[] = Array.from({ length: 24_000 }, (_, index) => ({
        severity: 'error',
        code: 'localization.font_coverage',
        message: `Missing glyph ${index}`,
      }));
      if (multiple) {
        // Preserve the first 24,000 glyphs and add a second genuine subgroup.
        items.push(
          ...Array.from(
            { length: 5 },
            (_, index): EditorDiagnosticItem => ({
              severity: 'warning',
              code: 'test.reference',
              message: `Reference warning ${index}`,
            }),
          ),
        );
      }
      const prepareItem = vi.fn((item: EditorDiagnosticItem) => item);
      const groupByRecord = () => ({
        key: '/dialogues/stress-text',
        label: 'stress-text',
        collection: 'dialogues' as const,
      });
      const height = vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(250);
      const width = vi.spyOn(HTMLElement.prototype, 'offsetWidth', 'get').mockReturnValue(900);
      try {
        const { container } = render(
          <div data-bottom-panel-scroll>
            <DiagnosticList
              compact
              virtualize
              items={items}
              prepareItem={prepareItem}
              groupByRecord={groupByRecord}
            />
          </div>,
        );
        const rows = () => container.querySelectorAll('[data-diagnostic-index]');
        expect(rows()).toHaveLength(1);
        expect(prepareItem).not.toHaveBeenCalled();
        const group = screen.getByRole('button', { name: /stress-text 24,000 errors/u });
        expect(group.querySelector('[data-diagnostic-group-summary]')).toHaveTextContent(
          multiple ? 'Font coverage, test.reference' : 'Font coverage',
        );
        fireEvent.click(group);
        if (multiple) {
          expect(rows()).toHaveLength(3);
          expect(prepareItem).not.toHaveBeenCalled();
          fireEvent.click(screen.getByRole('button', { name: /Font coverage 24,000 errors/u }));
        } else {
          expect(container.querySelectorAll('[data-diagnostic-group="code"]')).toHaveLength(0);
        }
        expect(screen.getByText('Missing glyph 0')).toBeInTheDocument();
        expect(rows().length).toBeLessThan(50);
        expect(prepareItem.mock.calls.length).toBeLessThan(100);
        const viewport = container.querySelector<HTMLElement>('[data-bottom-panel-scroll]')!;
        viewport.scrollTop = 25 * (multiple ? 1002 : 1001);
        fireEvent.scroll(viewport);
        expect(screen.getByText('Missing glyph 1000')).toBeInTheDocument();
        expect(rows().length).toBeLessThan(50);
      } finally {
        height.mockRestore();
        width.mockRestore();
      }
    },
  );

  it('virtualizes large inspector card lists and prepares only mounted diagnostics', () => {
    const items: EditorDiagnosticItem[] = Array.from({ length: 23_850 }, (_, index) => ({
      severity: 'error',
      message: `Missing glyph ${index}`,
      path: '/dialogues/stress-text/data',
      sourcePath: 'records/dialogues/stress-text.yaml',
    }));
    const prepareItem = vi.fn((item: EditorDiagnosticItem) => item);
    const height = vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(320);
    const width = vi.spyOn(HTMLElement.prototype, 'offsetWidth', 'get').mockReturnValue(320);
    try {
      const { container } = render(<DiagnosticList items={items} prepareItem={prepareItem} />);
      const viewport = container.querySelector<HTMLElement>('[data-diagnostic-card-scroll]')!;
      expect(viewport).not.toBeNull();
      const rows = () => container.querySelectorAll('[data-diagnostic-index]');
      expect(rows().length).toBeGreaterThan(0);
      expect(rows().length).toBeLessThan(30);
      expect(prepareItem.mock.calls.length).toBeLessThan(100);
      expect(screen.getByText('Missing glyph 0')).toBeInTheDocument();
      viewport.scrollTop = 128 * 1000;
      fireEvent.scroll(viewport);
      expect(screen.queryByText('Missing glyph 0')).not.toBeInTheDocument();
      expect(rows().length).toBeGreaterThan(0);
      expect(rows().length).toBeLessThan(30);
      viewport.scrollTop = 10_000_000;
      fireEvent.scroll(viewport);
      expect(rows().length).toBeLessThan(30);
    } finally {
      height.mockRestore();
      width.mockRestore();
    }
  });

  it('shows an external working path without claiming the unsaved owner caused the failure', () => {
    render(
      <DiagnosticList
        compact
        items={[
          {
            severity: 'error',
            path: '/rooms/hall/data/name',
            sourcePath: 'records/rooms/hall.yaml',
            message: 'Unparseable Room',
            observedAgainst: 'working-file',
            dirtyOwner: true,
          },
        ]}
      />,
    );
    expect(screen.getByText('External working file')).toBeInTheDocument();
    expect(screen.getByLabelText('Owner has unsaved edits')).toBeInTheDocument();
    expect(
      screen.getByText('.noveltea/editor/working/files/records/rooms/hall.yaml'),
    ).toBeInTheDocument();
    expect(screen.queryByText(/caused by unsaved edits/i)).not.toBeInTheDocument();
  });

  it('keeps native working and saved provenance in details instead of cluttering compact rows', () => {
    render(
      <DiagnosticList
        compact
        items={[
          {
            severity: 'warning',
            path: '/rooms/hall',
            message: 'Saved Room warning',
            observedAgainst: 'disk',
          },
          {
            severity: 'error',
            path: '/rooms/studio',
            message: 'Working Room error',
            observedAgainst: 'working',
          },
        ]}
      />,
    );
    expect(screen.queryByText('Saved disk')).not.toBeInTheDocument();
    expect(screen.queryByText('Working state')).not.toBeInTheDocument();
    expect(
      diagnosticDetailsText({
        severity: 'error',
        message: 'Working Room error',
        observedAgainst: 'working',
      }),
    ).toContain('Observed against: working');
  });

  it('keeps record labels readable next to an unsaved marker and hides physical paths by default', () => {
    render(
      <DiagnosticList
        compact
        showPath={false}
        items={[
          {
            severity: 'warning',
            message: 'Room description is empty.',
            path: '/rooms/director/data/description',
            sourcePath: 'records/rooms/director.yaml',
            observedAgainst: 'working',
            dirtyOwner: true,
            target: {
              tab: {
                id: 'tab:room-detail:rooms:director',
                title: 'Director Dialogue Tail',
                editorType: 'room-detail',
                resource: {
                  kind: 'record',
                  stableId: 'record:rooms:director',
                  collection: 'rooms',
                  entityId: 'director',
                },
              },
            },
          },
        ]}
      />,
    );

    expect(screen.getByText('Director Dialogue Tail')).toHaveClass('truncate');
    expect(screen.getByText('Room description is empty.')).toHaveClass('truncate');
    expect(screen.getByLabelText('Owner has unsaved edits')).toBeInTheDocument();
    expect(screen.queryByText('Working state')).not.toBeInTheDocument();
    expect(screen.queryByText('records/rooms/director.yaml')).not.toBeInTheDocument();
    expect(screen.getByText('Director Dialogue Tail').parentElement).toHaveClass('min-w-0');
  });
});
