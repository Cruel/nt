import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { I18nextProvider } from 'react-i18next';
import userEvent from '@testing-library/user-event';
import { installNativeValidationFixture } from '../test-support/native-validation-fixture';
import {
  currentNativeProjectDiagnostics,
  refreshNativeProjectDiagnostics,
} from '@/project/native-project-diagnostics';
import { createTestI18n } from '@/i18n/test-utils';
import { TypographyEditor, eligibleStyleParents } from '@/editors/typography/TypographyEditor';
import { TypographyPreviewControls } from '@/editors/typography/TypographyPreviewControls';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { buildTypographyTab } from '@/workbench/editor-registry';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import {
  nativeSaveUnitForPath,
  nativeOwnersForChangedSources,
} from '@/project/native-external-projection';

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: () => <div>Native Typography preview</div>,
}));

afterEach(() => {
  cleanup();
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
});

describe('Typography workspace', () => {
  it('uses shared controls to edit the default style and effects', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.typography = {
      fontFamilies: {},
      styles: { body: { size: 24 } },
      fallbackFontStack: [],
    };
    admitNativeRendererCommandFixture(project);
    render(<TypographyEditor tab={buildTypographyTab()} />);
    await user.click(screen.getByRole('combobox', { name: 'Default Text Style' }));
    await user.click(await screen.findByRole('option', { name: 'body' }));
    const typography = () => useProjectStore.getState().admittedProject?.typography;
    await waitFor(() => expect(typography()?.defaultStyle).toBe('body'));
    await user.click(screen.getByRole('switch', { name: 'outline' }));
    await waitFor(() =>
      expect(typography()?.styles.body?.outline).toEqual({ color: '#000000', size: 1 }),
    );
    act(() => useCommandStore.setState({ nativeMutationPending: true }));
    expect(screen.getByRole('switch', { name: 'outline' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );
    await user.click(screen.getByRole('switch', { name: 'outline' }));
    expect(typography()?.styles.body?.outline).toEqual({ color: '#000000', size: 1 });
  });

  it('leaves ordinary native validation findings to the shared diagnostics surface', async () => {
    const project = createAuthoringProject();
    project.typography = {
      fontFamilies: {},
      styles: { body: { size: 24 } },
      fallbackFontStack: [],
    };
    admitNativeRendererCommandFixture(project);
    const finding = {
      code: 'typography.test',
      severity: 'warning' as const,
      path: '/typography/styles/body',
      category: 'Typography',
      message: 'A project validation witness.',
    };
    const previous = Object.getOwnPropertyDescriptor(window.noveltea, 'nativeProjectValidate');
    installNativeValidationFixture(vi.fn().mockResolvedValue({ diagnostics: [finding] }));
    try {
      await act(async () => {
        await refreshNativeProjectDiagnostics(true);
      });
      expect(currentNativeProjectDiagnostics()).toEqual([
        { ...finding, observedAgainst: 'working' },
      ]);
      render(<TypographyEditor tab={buildTypographyTab()} />);
      expect(screen.queryByText(finding.message)).not.toBeInTheDocument();
    } finally {
      if (previous) Object.defineProperty(window.noveltea, 'nativeProjectValidate', previous);
      else Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
    }
  });

  it('updates typography labels when the editor language changes', async () => {
    const project = createAuthoringProject();
    project.typography = {
      fontFamilies: {},
      styles: { body: { size: 24 } },
      fallbackFontStack: [],
    };
    admitNativeRendererCommandFixture(project);
    const i18n = await createTestI18n('pt-BR');
    render(
      <I18nextProvider i18n={i18n}>
        <TypographyEditor tab={buildTypographyTab()} />
        <TypographyPreviewControls lease={null} generation={undefined} onError={vi.fn()} />
      </I18nextProvider>,
    );
    expect(screen.getByLabelText('Tamanho (px)')).toBeInTheDocument();
    expect(
      screen.getAllByRole('button', { name: i18n.t('typographyEditor.play', { ns: 'workspace' }) })
        .length,
    ).toBeGreaterThan(0);
    await act(async () => {
      await i18n.changeLanguage('pseudo');
    });
    expect(screen.getByLabelText('⟦Size (px)⟧')).toBeInTheDocument();
  });

  it('excludes descendants and existing cycles from the extends selector', () => {
    expect(
      eligibleStyleParents(
        {
          base: {},
          child: { extends: 'base' },
          leaf: { extends: 'child' },
          independent: {},
          cycleA: { extends: 'cycleB' },
          cycleB: { extends: 'cycleA' },
        },
        'base',
      ),
    ).toEqual(['independent']);
  });

  it('authors, undoes and redoes a Text Style under the Typography save unit', async () => {
    const project = createAuthoringProject();
    project.typography = {
      fontFamilies: {},
      styles: { body: { size: 24 } },
      fallbackFontStack: [],
    };
    const { patch } = admitNativeRendererCommandFixture(project);
    render(<TypographyEditor tab={buildTypographyTab()} />);
    const size = screen.getByLabelText('Size (px)');
    fireEvent.change(size, { target: { value: '32' } });
    fireEvent.blur(size);
    const typography = () => useProjectStore.getState().admittedProject?.typography;
    await waitFor(() => expect(typography()?.styles.body?.size).toBe(32));
    expect(patch).toHaveBeenCalledTimes(1);
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'project:typography',
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(typography()?.styles.body?.size).toBe(24);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(typography()?.styles.body?.size).toBe(32);
  });

  it('routes external Typography source changes to the same manual save owner', () => {
    expect(nativeSaveUnitForPath('/typography/styles/body/size')).toBe('project:typography');
    expect(nativeOwnersForChangedSources(['typography.yaml'])).toContain('typography');
  });

  it('creates the optional Typography source and undoes the first style creation', async () => {
    admitNativeRendererCommandFixture(createAuthoringProject());
    render(<TypographyEditor tab={buildTypographyTab()} />);
    fireEvent.change(screen.getByLabelText('New Text Style ID'), { target: { value: 'body' } });
    const add = screen
      .getAllByRole('button', { name: 'Add' })
      .find((button) => !button.hasAttribute('disabled'))!;
    fireEvent.click(add);
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject?.typography?.styles.body).toEqual({}),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject?.typography).toBeUndefined();
  });

  it('sends playback controls to the acknowledged generation without editing authoring state', async () => {
    const sample = vi.fn().mockResolvedValue(undefined);
    const lease = {
      send: (command: (controller: unknown) => Promise<unknown>) =>
        command({ setFocusedPreviewSampleTime: sample }),
    } as unknown as PreviewHostLease;
    const error = vi.fn();
    const { rerender } = render(
      <TypographyPreviewControls lease={lease} generation={undefined} onError={error} />,
    );
    expect(screen.getByRole('button', { name: 'Click / Continue' })).toBeDisabled();
    rerender(<TypographyPreviewControls lease={lease} generation={7} onError={error} />);
    fireEvent.click(screen.getByRole('button', { name: 'Pause' }));
    fireEvent.change(screen.getByRole('spinbutton'), { target: { value: '250' } });
    fireEvent.click(screen.getByRole('button', { name: 'Click / Continue' }));
    expect(sample.mock.calls.slice(-2)).toEqual([
      [7, expect.any(Number), 250, 'sample'],
      [7, expect.any(Number), 250, 'click'],
    ]);
    fireEvent.click(screen.getByRole('button', { name: 'Replay' }));
    expect(sample.mock.calls.at(-1)).toEqual([7, expect.any(Number), 0, 'replay']);
    rerender(<TypographyPreviewControls lease={lease} generation={undefined} onError={error} />);
    expect(screen.getByRole('button', { name: 'Click / Continue' })).toBeDisabled();
    expect(error).not.toHaveBeenCalled();
  });
});
