import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { I18nextProvider } from 'react-i18next';
import { createTestI18n } from '@/i18n/test-utils';
import { StageVisualFocusFields } from '@/components/hotspots/StageVisualFocusFields';
import type { StageVisualRegion } from '@/components/hotspots/stage-visual-focus-session';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

afterEach(cleanup);

describe('Stage Visual Focus fields', () => {
  it('reports non-Nearest indexed masks inline without modifying the Image Asset', async () => {
    const project = createAuthoringProject();
    project.assets.mask = {
      id: 'mask',
      label: 'Mask',
      data: {
        kind: 'image',
        aliases: [],
        source: { type: 'project-file', path: 'assets/mask.png' },
        sampling: 'linear',
        imageMetadata: { width: 10, height: 10, hasAlpha: true, orientation: 1 },
      },
    };
    const region: StageVisualRegion = {
      id: 'hit',
      shape: 'bounds',
      alphaMask: { $ref: { collection: 'assets', id: 'mask' } },
      maskMode: 'indexed',
      maskIndex: 4,
    };
    const onChange = vi.fn();
    const i18n = await createTestI18n('en-US');
    render(
      <I18nextProvider i18n={i18n}>
        <StageVisualFocusFields
          project={project}
          regions={[region]}
          selectedId="hit"
          onSelect={vi.fn()}
          onChange={onChange}
          onDelete={vi.fn()}
        />
      </I18nextProvider>,
    );
    expect(screen.getByRole('alert')).toHaveTextContent(
      'Indexed masks require Nearest Image sampling',
    );
    expect(onChange).not.toHaveBeenCalled();
    fireEvent.change(screen.getByRole('spinbutton', { name: 'Mask index (1–255)' }), {
      target: { value: '7' },
    });
    expect(onChange).toHaveBeenCalledWith({ ...region, maskIndex: 7 });
    expect(project.assets.mask.data.sampling).toBe('linear');
  });
});
