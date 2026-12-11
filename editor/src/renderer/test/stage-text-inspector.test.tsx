import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { I18nextProvider } from 'react-i18next';
import { createTestI18n } from '@/i18n/test-utils';
import { StageTextInspector } from '@/editors/stages/StageTextInspector';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { stageTextSchema } from '../../shared/project-schema/authoring-spatial';

afterEach(cleanup);

describe('Stage Text inspector', () => {
  it('localizes fields, missing references, and invalid edits across live language changes', async () => {
    const project = createAuthoringProject();
    const text = stageTextSchema.parse({
      content: { markup: 'plain', source: { kind: 'localized', key: 'missing.message' } },
      bounds: { x: 0, y: 0, width: 100, height: 50 },
    });
    const i18n = await createTestI18n('pt-BR');
    const onChange = vi.fn();
    const onError = vi.fn();
    render(
      <I18nextProvider i18n={i18n}>
        <StageTextInspector
          text={text}
          project={project}
          disabled={false}
          onChange={onChange}
          onError={onError}
        />
      </I18nextProvider>,
    );
    expect(screen.getByRole('combobox', { name: 'Chave da mensagem' })).toHaveTextContent(
      'missing.message (ausente)',
    );
    const reveal = screen.getByRole('spinbutton', { name: 'Revelação' });
    fireEvent.change(reveal, { target: { value: '2' } });
    fireEvent.blur(reveal);
    expect(onError).toHaveBeenCalledWith('Anexo de texto inválido.');
    expect(onChange).not.toHaveBeenCalled();
    await act(async () => {
      await i18n.changeLanguage('pseudo');
    });
    expect(screen.getByRole('combobox', { name: '⟦Message key⟧' })).toHaveTextContent(
      '⟦missing.message (missing)⟧',
    );
    expect(screen.getByRole('combobox', { name: '⟦Markup⟧' })).toBeInTheDocument();
  });

  it('uses the shared select to change markup and respects disabled state', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    const text = stageTextSchema.parse({
      content: { markup: 'plain', source: { kind: 'inline', text: 'Hello' } },
      bounds: { x: 0, y: 0, width: 100, height: 50 },
    });
    const onChange = vi.fn();
    const onError = vi.fn();
    const { rerender } = render(
      <StageTextInspector
        text={text}
        project={project}
        disabled={false}
        onChange={onChange}
        onError={onError}
      />,
    );
    await user.click(screen.getByRole('combobox', { name: 'Markup' }));
    await user.click(await screen.findByRole('option', { name: 'Active Text' }));
    expect(onChange).toHaveBeenCalledWith({
      ...text,
      content: { ...text.content, markup: 'active-text' },
    });
    expect(onError).not.toHaveBeenCalled();
    rerender(
      <StageTextInspector
        text={text}
        project={project}
        disabled
        onChange={onChange}
        onError={onError}
      />,
    );
    expect(screen.getByRole('combobox', { name: 'Markup' })).toBeDisabled();
  });
});
