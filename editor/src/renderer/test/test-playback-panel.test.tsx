import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { render, screen } from '@testing-library/react';
import { TestPlaybackPanel } from '@/workbench/TestPlaybackPanel';
import { useWorkspaceStore } from '@/stores/workspace-store';

beforeEach(() => {
  useWorkspaceStore.getState().setLastPlaybackReport(null);
});

describe('TestPlaybackPanel', () => {
  it('displays inconclusive and provisional spatial warnings without failing a passing report', () => {
    const inconclusive = {
      verdict: 'inconclusive',
      warning: { code: 'test.spatial.inconclusive', message: 'Verify in a rendered test.' },
    };
    const provisional = {
      verdict: 'verified',
      warning: { code: 'test.spatial.provisional', message: 'Raster coverage unavailable.' },
    };
    useWorkspaceStore.getState().setLastPlaybackReport({
      id: 'spatial',
      passed: true,
      steps: [
        {
          index: 0,
          handled: true,
          diagnostics: [],
          preActionSpatial: inconclusive,
          expectations: [{ id: 'hit', passed: true, spatial: provisional }],
        },
      ],
      finalExpectations: [{ id: 'final-hit', passed: true, spatial: inconclusive }],
    });
    render(<TestPlaybackPanel />);
    expect(screen.getAllByText('Spatial verification inconclusive')).toHaveLength(2);
    expect(screen.getByText('Spatial verification provisional (verified)')).toBeInTheDocument();
    expect(screen.getByText('Raster coverage unavailable.')).toBeInTheDocument();
    expect(screen.queryByText('failed')).not.toBeInTheDocument();
  });
  it('renders an empty state without a report', () => {
    render(<TestPlaybackPanel />);
    expect(screen.getByText('No playback report yet.')).toBeInTheDocument();
  });

  it('renders pass/fail status, diagnostics, observations, events, and final state', () => {
    useWorkspaceStore.getState().setLastPlaybackReport({
      id: 'smoke',
      passed: false,
      failures: ['Expected mode dialogue'],
      diagnostics: [
        {
          severity: 'warning',
          category: 'Test playback',
          message: 'Conversion missing',
          path: '/tests/smoke',
        },
      ],
      final_state: {
        loaded: true,
        running: false,
        mode: 'room',
        title: 'Opening',
        current_room: 'foyer',
      },
      observations: [
        {
          step_index: 1,
          input: 'continue',
          handled: true,
          passed: false,
          assertion_failures: ['mode mismatch'],
          diagnostics: [
            {
              severity: 'error',
              category: 'assertion',
              message: 'mode mismatch',
              path: '/steps/1',
            },
          ],
        },
      ],
      events: [{ type: 'state', step_index: 1 }],
    });

    render(<TestPlaybackPanel />);

    expect(screen.getAllByText('failed').length).toBeGreaterThanOrEqual(1);
    expect(screen.getByText('smoke')).toBeInTheDocument();
    expect(screen.getByText('Expected mode dialogue')).toBeInTheDocument();
    expect(screen.getByText('Final state')).toBeInTheDocument();
    expect(screen.getByText('foyer')).toBeInTheDocument();
    expect(screen.getByText('continue')).toBeInTheDocument();
    expect(screen.getAllByText('mode mismatch').length).toBeGreaterThanOrEqual(1);
    expect(screen.getByText('Conversion missing')).toBeInTheDocument();
    expect(screen.getByText('state @1')).toBeInTheDocument();
  });

  it('renders typed step and final expectation results from native playback reports', () => {
    useWorkspaceStore.getState().setLastPlaybackReport({
      schema: 'noveltea.editor.playback-report',
      version: 1,
      id: 'typed-expectations',
      passed: false,
      steps: [
        {
          index: 0,
          handled: true,
          events: [{ type: 'notification', message: 'ready' }],
          diagnostics: [],
          expectations: [
            { id: 'room', passed: true, message: 'Expectation passed.' },
            { id: 'visible', passed: false, message: 'Entity state did not match.' },
          ],
        },
      ],
      finalExpectations: [{ id: 'saved', passed: true, message: 'Expectation passed.' }],
      finalPublication: { revision: 3 },
    });

    render(<TestPlaybackPanel />);

    expect(screen.getByText('typed-expectations')).toBeInTheDocument();
    expect(screen.getByText('room')).toBeInTheDocument();
    expect(screen.getByText('visible')).toBeInTheDocument();
    expect(screen.getByText('Entity state did not match.')).toBeInTheDocument();
    expect(screen.getByText('Final expectations')).toBeInTheDocument();
    expect(screen.getByText('saved')).toBeInTheDocument();
    expect(screen.getByText('Final publication')).toBeInTheDocument();
  });

  it('shows structured audio mismatch operands without requiring the raw report', () => {
    useWorkspaceStore.getState().setLastPlaybackReport({
      id: 'audio',
      passed: false,
      steps: [
        {
          index: 0,
          handled: true,
          expectations: [
            {
              id: 'filter',
              passed: false,
              details: { parameterDiff: { cutoffHz: { expected: 400, actual: 800 } } },
            },
          ],
        },
      ],
      finalExpectations: [
        {
          id: 'loop',
          passed: false,
          details: { actual: { physicalAsset: 'radio-fr', locale: 'fr' } },
        },
      ],
    });
    render(<TestPlaybackPanel />);
    expect(screen.getByText(/"parameterDiff"/)).toHaveTextContent('"actual": 800');
    expect(screen.getByText(/"physicalAsset"/)).toHaveTextContent('"radio-fr"');
  });
});
