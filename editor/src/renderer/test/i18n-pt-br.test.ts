import { describe, expect, it } from 'vite-plus/test';
import { createTestI18n } from '@/i18n/test-utils';
import { resolveEditorLanguage } from '@/i18n';
import { localizedDiagnosticMessage } from '@/diagnostics/diagnostic-i18n';
import {
  buildCommandPaletteItems,
  searchCommandPaletteItems,
} from '@/workspace/command-palette-search';

describe('pt-BR editor localization', () => {
  it('resolves Brazilian Portuguese system preferences', () => {
    expect(resolveEditorLanguage('system', ['pt-BR'])).toBe('pt-BR');
  });

  it('loads Brazilian Portuguese resource strings', async () => {
    const i18n = await createTestI18n('pt-BR');
    expect(i18n.t('settings:page.title')).toBe('Configurações');
    expect(i18n.t('menu:menus.file')).toBe('Arquivo');
    expect(
      localizedDiagnosticMessage(
        {
          code: 'hotspot.authoring.target.none',
          message: 'Hotspot has no target and will not be interactive.',
        },
        i18n.getFixedT('pt-BR', 'workspace'),
      ),
    ).toBe('O hotspot não tem alvo e não será interativo.');
  });

  it('uses localized command palette metadata while keeping English aliases searchable', async () => {
    const i18n = await createTestI18n('pt-BR');
    const items = buildCommandPaletteItems(null, i18n.t.bind(i18n));
    expect(items.map((item) => item.id)).toEqual([
      'action:settings',
      'action:keyboard-shortcuts',
      'action:reset-settings',
      'action:new-project',
      'action:open-project',
      'action:comfyui-workflows',
    ]);
    expect(items.find((item) => item.id === 'action:settings')?.title).toBe('Configurações');
    expect(items.find((item) => item.id === 'action:keyboard-shortcuts')?.title).toBe(
      'Atalhos de teclado',
    );
    expect(items.find((item) => item.id === 'action:reset-settings')?.title).toBe(
      'Redefinir todas as configurações',
    );
    expect(searchCommandPaletteItems(items, 'settings')[0]?.item.id).toBe('action:settings');
    expect(searchCommandPaletteItems(items, 'hotkeys')[0]?.item.id).toBe(
      'action:keyboard-shortcuts',
    );
    expect(searchCommandPaletteItems(items, 'workflow manager')[0]?.item.id).toBe(
      'action:comfyui-workflows',
    );
  });
});
