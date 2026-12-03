import { describe, expect, it, vi } from 'vite-plus/test';
import {
  diagnosticCountsForCollection,
  diagnosticSeverityForRecord,
} from '@/diagnostics/project-diagnostic-severity';
import type { ToolDiagnostic } from '../../shared/editor-tooling';

describe('project diagnostic index', () => {
  it('preserves owner precedence, pointer decoding, severity rank and distinct collection counts', () => {
    const diagnostics: ToolDiagnostic[] = [
      { severity: 'info', path: '/rooms/a~1b/data', message: 'info' },
      { severity: 'warning', path: '/rooms/a~1b/data', message: 'warning' },
      {
        severity: 'error',
        path: '/other/ignored',
        ownerPaths: ['/rooms/a~1b', '/rooms/a~1b/data', '/rooms/c~0d', '/stages/stage'],
        message: 'error',
      },
      { severity: 'warning', path: '/rooms', message: 'collection' },
    ];
    expect(diagnosticSeverityForRecord(diagnostics, 'rooms', 'a/b')).toBe('error');
    expect(diagnosticSeverityForRecord(diagnostics, 'rooms', 'c~d')).toBe('error');
    expect(diagnosticSeverityForRecord(diagnostics, 'other', 'ignored')).toBeNull();
    expect(diagnosticCountsForCollection(diagnostics, 'rooms')).toEqual({ warning: 2, error: 1 });
    expect(diagnosticCountsForCollection(diagnostics, 'stages')).toEqual({ warning: 0, error: 1 });
  });

  it('does not revisit diagnostic owners for repeated row lookups until diagnostics change', () => {
    const readOwners = vi.fn(() => ['/rooms/a']);
    const diagnostic: ToolDiagnostic = {
      severity: 'warning',
      path: '/rooms/a',
      message: 'warning',
      get ownerPaths() {
        return readOwners();
      },
    };
    const diagnostics = [diagnostic];
    expect(diagnosticSeverityForRecord(diagnostics, 'rooms', 'a')).toBe('warning');
    const reads = readOwners.mock.calls.length;
    for (let i = 0; i < 5000; i++) {
      diagnosticSeverityForRecord(diagnostics, 'rooms', String(i));
      diagnosticCountsForCollection(diagnostics, 'rooms');
    }
    expect(readOwners).toHaveBeenCalledTimes(reads);
    expect(diagnosticSeverityForRecord([], 'rooms', 'a')).toBeNull();
    expect(diagnosticSeverityForRecord([{ ...diagnostic, severity: 'error' }], 'rooms', 'a')).toBe(
      'error',
    );
  });
});
