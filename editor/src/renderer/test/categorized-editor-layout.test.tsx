import { fireEvent, render, screen } from '@testing-library/react';
import { Circle } from 'lucide-react';
import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { CategorizedEditorLayout } from '@/components/CategorizedEditorLayout';
import { usePreferencesStore } from '@/stores/preferences-store';

describe('CategorizedEditorLayout', () => {
  beforeEach(() => {
    usePreferencesStore.setState({ categorizedEditorSidebarCollapsed: false });
  });
  it('persists the user sidebar preference without changing category navigation', () => {
    render(
      <CategorizedEditorLayout
        categories={[{ id: 'general', label: 'General', icon: Circle }]}
        activeCategory="general"
        onCategoryChange={() => undefined}
        navigationLabel="Editor categories"
        header={<h1>Editor</h1>}
      >
        <p>Category content</p>
      </CategorizedEditorLayout>,
    );

    fireEvent.click(screen.getByRole('button', { name: 'Collapse sidebar' }));
    expect(usePreferencesStore.getState().categorizedEditorSidebarCollapsed).toBe(true);
    expect(screen.getByRole('button', { name: 'General' })).toHaveAttribute('aria-current', 'page');
    expect(screen.getByRole('button', { name: 'Expand sidebar' })).toBeInTheDocument();
  });
});
