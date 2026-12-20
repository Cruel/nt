import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useCommandStore } from '@/commands/command-store';
import { flushStructuralCommandPersistence } from '@/commands/command-store';
import { ProjectCommentConfirmationDialog } from '@/project/project-comment-confirmation';
import { useProjectStore } from '@/project/project-store';
import {
  createAuthoringProject,
  type AuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import {
  defaultArchetypeData,
  resolveGameplayInstanceRecord,
} from '../../shared/project-schema/authoring-archetypes';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { ProjectExplorer } from '@/workspace/ProjectExplorer';
import { useRecentProjectsStore } from '@/workspace/recent-projects-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import {
  dispatchWorkspaceToolbarCommand,
  WORKSPACE_TOOLBAR_COMMAND_EVENT,
  type WorkspaceToolbarCommandDetail,
} from '@/workspace/workspace-toolbar-events';
import { useProjectExplorerStore } from '@/workspace/project-explorer-store';
import { startAuthoringDependencyGraphService } from '@/project/authoring-dependency-graph-runtime';
import { publishNativeViewGraphFixture } from '../test-support/native-renderer-graph-fixture';
import { nativeRendererGraphService } from '@/project/native-authoring-graph-runtime';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { useWorkspaceStore } from '@/stores/workspace-store';

function loadProject(project: AuthoringProject = createAuthoringProject()) {
  admitNativeRendererCommandFixture(project);
}

describe('ProjectExplorer', () => {
  let stopGraphService: (() => void) | null = null;
  let viewportHeight = 1000;
  afterEach(() => {
    stopGraphService?.();
    stopGraphService = null;
    vi.restoreAllMocks();
  });
  beforeEach(() => {
    viewportHeight = 1000;
    vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockImplementation(
      function (this: HTMLElement) {
        return this.hasAttribute('data-explorer-scroll-viewport') ? viewportHeight : 0;
      },
    );
    vi.spyOn(Element.prototype, 'clientHeight', 'get').mockImplementation(function (this: Element) {
      return this.hasAttribute('data-explorer-scroll-viewport') ? viewportHeight : 0;
    });
    vi.spyOn(Element.prototype, 'scrollHeight', 'get').mockImplementation(function (this: Element) {
      return this.hasAttribute('data-explorer-scroll-viewport')
        ? Math.max(
            viewportHeight,
            Number.parseFloat(
              (this.firstElementChild as HTMLElement | null)?.style.height ?? '0',
            ) || 0,
          )
        : 0;
    });
    // JSDOM has no layout or element scrolling; model the actual scroll event
    // consumed by the virtualizer rather than replacing the virtualizer.
    if (!HTMLElement.prototype.scrollTo) HTMLElement.prototype.scrollTo = function () {};
    vi.spyOn(HTMLElement.prototype, 'scrollTo').mockImplementation(function (
      this: HTMLElement,
      options: ScrollToOptions | number,
      y?: number,
    ) {
      this.scrollTop = typeof options === 'number' ? (y ?? 0) : (options.top ?? this.scrollTop);
      this.dispatchEvent(new Event('scroll'));
      this.dispatchEvent(new Event('scrollend'));
    } as typeof HTMLElement.prototype.scrollTo);
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
    useWorkbenchStore.getState().resetWorkbench();
    useProjectExplorerStore.getState().hydrate(undefined, undefined);
    useRecentProjectsStore.setState({ recentProjects: [] });
    useWorkspaceStore.getState().setDiagnostics([]);
  });

  it('mounts only a bounded range of a large expanded collection and reveals a distant active record', async () => {
    viewportHeight = 280;
    const project = createAuthoringProject();
    for (let i = 0; i < 500; i++) {
      const id = `room-${String(i).padStart(3, '0')}`;
      project.rooms[id] = { id, label: id, data: defaultRoomData(id) };
    }
    loadProject(project);
    const { container } = render(<ProjectExplorer />);
    act(() => {
      useProjectExplorerStore.getState().setExpanded('collection:rooms', true);
    });
    const viewport = container.querySelector<HTMLElement>('[data-explorer-scroll-viewport]')!;
    expect(viewport.querySelectorAll('[data-explorer-node-id]').length).toBeLessThan(40);
    expect(screen.queryByText('room-499')).not.toBeInTheDocument();
    act(() => {
      useWorkbenchStore.getState().openTab({
        id: 'room:room-499',
        title: 'room-499',
        editorType: 'room-detail',
        resource: {
          kind: 'record',
          collection: 'rooms',
          entityId: 'room-499',
          stableId: 'record:rooms:room-499',
        },
      });
    });
    await waitFor(() => expect(screen.getByText('room-499')).toBeInTheDocument());
    expect(viewport.querySelectorAll('[data-explorer-node-id]').length).toBeLessThan(40);
  });

  it('offers Animation import alongside empty manual creation and uses the active Project session', async () => {
    const project = createAuthoringProject();
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    vi.mocked(window.noveltea.importAssets).mockResolvedValueOnce({
      ok: false,
      success: false,
      assets: [],
      diagnostics: [],
    });
    render(<ProjectExplorer />);
    fireEvent.contextMenu(screen.getByRole('button', { name: /^animations/i }));
    expect(screen.getByRole('button', { name: 'Create Animation' })).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Import Animation…' }));
    expect(window.noveltea.importAssets).toHaveBeenCalledWith(
      '11111111-1111-4111-8111-111111111111',
      { allowMultiple: true, animation: { frameDurationMs: 100 } },
    );
  });

  it('shows warning and error counts on collection categories', () => {
    const project = createAuthoringProject();
    project.rooms.bedroom = {
      id: 'bedroom',
      label: 'Bedroom',
      data: defaultRoomData('Bedroom'),
    };
    project.rooms.home = { id: 'home', label: 'Home', data: defaultRoomData('Home') };
    loadProject(project);
    useWorkspaceStore.getState().setDiagnostics([
      {
        severity: 'warning',
        path: '/rooms/home/data/description',
        message: 'Room description is empty.',
      },
      {
        severity: 'warning',
        path: '/rooms/bedroom/data/description',
        message: 'Room description is empty.',
      },
      {
        severity: 'error',
        path: '/interactableInstances/key/localProperties',
        ownerPaths: ['/rooms/home'],
        message: 'Instance Property is missing a required Value.',
      },
    ]);

    render(<ProjectExplorer />);

    const rooms = screen.getByRole('button', { name: /^rooms/i });
    expect(rooms).toHaveTextContent('2');
    expect(rooms.querySelector('[aria-label="2 warnings"]')).toBeInTheDocument();
    expect(rooms.querySelector('[aria-label="1 errors"]')).toBeInTheDocument();
  });

  it('shows recent projects in the sidebar when no project is open', () => {
    useRecentProjectsStore.setState({
      recentProjects: [
        {
          projectPath: '/projects/demo',
          projectFilePath: '/projects/demo/game.json',
          label: 'Demo Project',
          openedAt: 1,
        },
      ],
    });
    const listener = vi.fn<(event: Event) => void>();
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);

    render(<ProjectExplorer />);

    expect(screen.queryByRole('button', { name: /^new$/i })).not.toBeInTheDocument();
    expect(screen.getByText('Open Project')).toBeInTheDocument();
    expect(screen.getByText('Recent Projects')).toBeInTheDocument();
    expect(screen.getByText('Demo Project')).toBeInTheDocument();

    fireEvent.click(screen.getByText('Demo Project'));

    expect(listener).toHaveBeenCalledOnce();
    const event = listener.mock.calls[0]?.[0];
    expect(event).toBeInstanceOf(CustomEvent);
    if (!(event instanceof CustomEvent)) throw new Error('Expected a workspace toolbar event.');
    expect((event as CustomEvent<WorkspaceToolbarCommandDetail>).detail).toEqual({
      command: 'open-project',
      projectPath: '/projects/demo',
    });
    window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
  });

  it('opens the generic wizard and auto-generates IDs until manually edited', async () => {
    const user = userEvent.setup();
    loadProject();
    render(<ProjectExplorer />);

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));

    const labelInput = screen.getByLabelText('Entity label');
    const idInput = screen.getByLabelText('Entity ID');
    await user.clear(labelInput);
    await user.type(labelInput, 'Entry Hall');
    expect(idInput).toHaveValue('entry-hall');

    await user.clear(idInput);
    await user.type(idInput, 'custom-id');
    await user.clear(labelInput);
    await user.type(labelInput, 'Changed Label');
    expect(idInput).toHaveValue('custom-id');
  });

  it('opens a collection-specific wizard from the explorer context menu', async () => {
    const user = userEvent.setup();
    loadProject();
    render(<ProjectExplorer />);

    fireEvent.contextMenu(screen.getByRole('button', { name: /characters/i }));
    await user.click(screen.getByRole('button', { name: /create character/i }));

    expect(screen.getByRole('button', { name: 'Character', current: 'page' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /create character/i })).toBeInTheDocument();
  });

  it.each([
    {
      category: 'Stages',
      singular: 'Stage',
      collection: 'stages',
      editor: 'stage-detail',
      kind: 'stage',
    },
    {
      category: 'Compositions',
      singular: 'Composition',
      collection: 'compositions',
      editor: 'composition-detail',
      kind: 'composition',
    },
  ] as const)(
    'creates a $singular from the correct Explorer collection',
    async ({ category, singular, collection, editor, kind }) => {
      const user = userEvent.setup();
      loadProject();
      render(<ProjectExplorer />);
      fireEvent.contextMenu(screen.getByRole('button', { name: new RegExp(`^${category}`, 'i') }));
      await user.click(screen.getByRole('button', { name: `Create ${singular}` }));
      if (kind === 'stage')
        expect(screen.getByRole('button', { name: 'Stage', current: 'page' })).toBeInTheDocument();
      const id = `new-${kind}`;
      expect(screen.getByLabelText('Entity ID')).toHaveValue(id);
      await user.click(screen.getByRole('button', { name: `Create ${singular}` }));
      await waitFor(() =>
        expect(
          (useProjectStore.getState().document as AuthoringProject)[collection][id],
        ).toMatchObject({ id, data: { kind } }),
      );
      expect(
        useWorkbenchStore.getState().tabsById[`tab:${editor}:${collection}:${id}`],
      ).toMatchObject({ editorType: editor, resource: { collection, entityId: id } });
      expect((useProjectStore.getState().document as AuthoringProject).rooms[id]).toBeUndefined();
    },
  );

  it('persists the hide-empty-categories explorer option from the menu', async () => {
    const user = userEvent.setup();
    loadProject();
    render(<ProjectExplorer />);

    fireEvent.keyDown(screen.getByRole('button', { name: /project explorer menu/i }), {
      key: 'ArrowDown',
    });
    await user.click(await screen.findByText('Hide Empty Categories'));

    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        editor: { explorer: { hideEmptyCategories: true } },
      }),
    );
    expect(await screen.findByText('Empty Content')).toBeInTheDocument();
  });

  it('preserves search and tag filters when toggling explorer options', async () => {
    const user = userEvent.setup();
    loadProject();
    render(<ProjectExplorer />);

    await user.type(screen.getByPlaceholderText('Search project'), 'needle');
    act(() => {
      useProjectExplorerStore.getState().setShowTagFilter(true);
      useProjectExplorerStore.getState().setFilterTags(['important']);
    });

    fireEvent.keyDown(screen.getByRole('button', { name: /project explorer menu/i }), {
      key: 'ArrowDown',
    });
    await user.click(await screen.findByText('Hide Empty Categories'));

    expect(screen.getByPlaceholderText('Search project')).toHaveValue('needle');
    await waitFor(() =>
      expect(useProjectExplorerStore.getState()).toMatchObject({
        searchQuery: 'needle',
        showTagFilter: true,
        filterTags: ['important'],
        hideEmptyCategories: true,
      }),
    );
  });

  it('renders create command diagnostics for duplicate IDs', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    loadProject(project);
    render(<ProjectExplorer />);

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));
    const labelInput = screen.getByLabelText('Entity label');
    await user.clear(labelInput);
    await user.type(labelInput, 'Foyer');
    await user.click(screen.getByRole('button', { name: /create room/i }));

    expect(await screen.findByText('A record with this ID already exists.')).toBeInTheDocument();
  });

  it('creates typed Interactables and opens their editor tab', async () => {
    const user = userEvent.setup();
    loadProject();
    render(<ProjectExplorer />);

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));
    await user.click(screen.getByRole('button', { name: /^interactable/i }));
    const labelInput = screen.getByLabelText('Entity label');
    await user.clear(labelInput);
    await user.type(labelInput, 'Silver Key');
    await user.click(screen.getByRole('button', { name: /create interactable/i }));

    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as AuthoringProject).interactables['silver-key'],
      ).toMatchObject({
        id: 'silver-key',
        label: 'Silver Key',
        data: { kind: 'interactable' },
      }),
    );
    const document = useProjectStore.getState().document as AuthoringProject;
    expect(document.interactableInstances['silver-key']).toBeUndefined();
    expect(
      useWorkbenchStore.getState().tabsById['tab:interactable-detail:interactables:silver-key'],
    ).toMatchObject({
      editorType: 'interactable-detail',
      resource: { collection: 'interactables', entityId: 'silver-key' },
    });
  });

  it('creates an Interactable from only identity, Archetype, and sprite choices', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.traits.tracked = {
      id: 'tracked',
      label: 'Tracked',
      ownerKinds: ['interactable'],
      properties: [{ id: 'serial', type: 'string', nullable: false }],
    };
    project.archetypes['prop-template'] = {
      id: 'prop-template',
      label: 'Prop Template',
      data: {
        ...defaultArchetypeData('interactable'),
        overrides: {
          '/traits': ['tracked'],
          '/defaultProperties': [
            {
              id: 'serial',
              label: 'Serial',
              type: 'string',
              nullable: false,
              defaultValue: 'template-serial',
            },
          ],
          '/data/displayName': 'Template Prop',
          '/data/inventories': [{ id: 'pocket', label: 'Pocket' }],
          '/data/presentation/visual': {
            kind: 'image',
            image: { $ref: { collection: 'assets', id: 'template-sprite' } },
          },
          '/data/presentation/inputRegions': [
            {
              ...defaultHotspotBehavior('Template Hotspot'),
              id: 'template-hotspot',
              shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
            },
          ],
        },
      },
    };
    project.assets['template-sprite'] = {
      id: 'template-sprite',
      label: 'Template Sprite',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/template.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1,
        contentHash: `sha256:${'b'.repeat(64)}`,
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    project.assets['key-sprite'] = {
      id: 'key-sprite',
      label: 'Key Sprite',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/key.png' },
        aliases: [],
        sampling: 'linear',
        byteSize: 1,
        contentHash: `sha256:${'a'.repeat(64)}`,
        imageMetadata: { width: 32, height: 32, hasAlpha: true, orientation: 1 },
      },
    };
    loadProject(project);
    render(<ProjectExplorer />);

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));
    await user.click(screen.getByRole('button', { name: /^interactable/i }));

    expect(screen.queryByPlaceholderText('Add tag')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Entity color')).not.toBeInTheDocument();
    expect(screen.queryByPlaceholderText('Optional description')).not.toBeInTheDocument();

    await user.click(screen.getByRole('button', { name: 'Interactable archetype' }));
    await user.click(screen.getByRole('button', { name: /Prop Template/ }));
    await user.click(screen.getByRole('button', { name: 'Interactable sprite' }));
    await user.click(screen.getByRole('button', { name: /Key Sprite/ }));

    const labelInput = screen.getByLabelText('Entity label');
    await user.clear(labelInput);
    await user.type(labelInput, 'Silver Key');
    await user.click(screen.getByRole('button', { name: /create interactable/i }));
    await waitFor(() => expect(screen.queryByRole('dialog')).not.toBeInTheDocument());
    expect(useCommandStore.getState().history.activeTransaction).toBeNull();

    const document = useProjectStore.getState().document as AuthoringProject;
    expect(document.interactables['silver-key']).toMatchObject({
      archetype: { $ref: { collection: 'archetypes', id: 'prop-template' } },
      data: {
        displayName: 'Template Prop',
        inventories: [{ id: 'pocket', label: 'Pocket' }],
        presentation: {
          visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'key-sprite' } } },
          inputRegions: [expect.objectContaining({ id: 'template-hotspot' })],
        },
      },
    });
    const created = document.interactables['silver-key']!;
    expect(created.archetypeOverrides).not.toHaveProperty('/traits');
    expect(created.archetypeOverrides).not.toHaveProperty('/defaultProperties');
    expect(resolveGameplayInstanceRecord(document, 'interactable', created)).toMatchObject({
      traits: ['tracked'],
      defaultProperties: [
        expect.objectContaining({ id: 'serial', defaultValue: 'template-serial' }),
      ],
    });

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));
    await user.click(screen.getByRole('button', { name: /^interactable/i }));
    await user.click(screen.getByRole('button', { name: 'Interactable archetype' }));
    await user.click(screen.getByRole('button', { name: /Prop Template/ }));
    expect(screen.getByRole('button', { name: 'Interactable sprite' })).toHaveTextContent(
      'From archetype',
    );
    const inheritedLabelInput = screen.getByLabelText('Entity label');
    await user.clear(inheritedLabelInput);
    await user.type(inheritedLabelInput, 'Brass Key');
    await user.click(screen.getByRole('button', { name: /create interactable/i }));

    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as AuthoringProject).interactables['brass-key'],
      ).toBeDefined(),
    );
    const updatedDocument = useProjectStore.getState().document as AuthoringProject;
    const inherited = updatedDocument.interactables['brass-key']!;
    expect(inherited.archetypeOverrides).not.toHaveProperty('/data/presentation/visual');
    expect(resolveGameplayInstanceRecord(updatedDocument, 'interactable', inherited)).toMatchObject(
      {
        data: {
          presentation: {
            visual: {
              kind: 'image',
              image: { $ref: { collection: 'assets', id: 'template-sprite' } },
            },
            inputRegions: [expect.objectContaining({ id: 'template-hotspot' })],
          },
        },
      },
    );
  });

  it('creates a room and can set it as the project entrypoint', async () => {
    const user = userEvent.setup();
    loadProject();
    render(<ProjectExplorer />);

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));
    const labelInput = screen.getByLabelText('Entity label');
    await user.clear(labelInput);
    await user.type(labelInput, 'Entry Room');
    await user.click(screen.getByLabelText(/set as project entrypoint/i));
    await user.click(screen.getByRole('button', { name: /create room/i }));

    await waitFor(() =>
      expect((useProjectStore.getState().document as AuthoringProject).entrypoint).toEqual({
        kind: 'room',
        id: 'entry-room',
      }),
    );
  });

  it('opens the wizard from the new-entity toolbar command used by Ctrl+N', async () => {
    loadProject();
    render(<ProjectExplorer />);

    act(() => dispatchWorkspaceToolbarCommand('new-entity'));

    expect(await screen.findByRole('dialog', { name: 'New Record' })).toBeInTheDocument();
    const user = userEvent.setup();
    await user.click(screen.getByRole('button', { name: 'Animation' }));
    await user.click(screen.getByRole('button', { name: 'Create Animation' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as AuthoringProject).animations['new-animation']?.data,
      ).toMatchObject({ kind: 'animation' }),
    );
  });

  it('shows graph-only blockers and Force Delete in the delete dialog', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.rooms.target = {
      id: 'target',
      label: 'Target',
      data: defaultRoomData('Target'),
    };
    const layout = defaultLayoutData('HUD');
    layout.script.additionalDependencies = {
      targets: [{ kind: 'record', collection: 'rooms', id: 'target' }],
    };
    project.layouts.hud = { id: 'hud', label: 'HUD', data: layout };
    loadProject(project);
    const publication = useProjectStore.getState().lastMutationPublication;
    if (!publication) throw new Error('Expected a project mutation publication.');
    await publishNativeViewGraphFixture({
      edges: [
        {
          id: 'native-explicit-lua:target',
          source: { kind: 'record', collection: 'layouts', id: 'hud' },
          target: { kind: 'record', collection: 'rooms', id: 'target' },
          sourcePath: '/layouts/hud/data/script/additionalDependencies/targets/0',
          targetPath: '/rooms/target',
          role: 'lua-explicit-reference',
          facets: ['tooling-reference', 'reference-integrity'],
          targetImpactPaths: ['/rooms/target'],
          repair: {
            kind: 'blocked',
            reason: 'Explicit Lua dependency fallback must be updated manually.',
          },
        },
      ],
    });

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Expected the target Room explorer button.');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));

    expect(await screen.findByText(/lua-explicit-reference:/i)).toBeInTheDocument();
    const forceDelete = screen.getByLabelText(
      /force delete and let validation report missing references/i,
    );
    expect(forceDelete).toBeInTheDocument();
    expect(
      screen.getByText('Explicit Lua dependency fallback must be updated manually.'),
    ).toBeInTheDocument();
    await user.click(forceDelete);
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();
  });

  it('rechecks references on confirmation and refuses to delete if new repairs need review', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    project.rooms.other = { id: 'other', label: 'Other', data: defaultRoomData('Other') };
    loadProject(project);
    await publishNativeViewGraphFixture();

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();

    const graph = await window.noveltea.nativeProjectSemanticGraph(
      useProjectStore.getState().projectSessionId!,
      useCommandStore.getState().nativeWorkingRevision!,
    );
    const read = vi.fn(async () => ({
      ...graph,
      edges: [
        {
          id: 'new-incoming-ref',
          source: { kind: 'record' as const, collection: 'rooms', id: 'other' },
          target: { kind: 'record' as const, collection: 'rooms', id: 'target' },
          sourcePath: '/rooms/other/data/exits/0/destination',
          targetPath: '/rooms/target',
          role: 'explicit-ref',
          facets: ['reference-integrity'],
          targetImpactPaths: ['/rooms/target'],
          repair: { kind: 'blocked' as const, reason: 'Manual repair required.' },
        },
      ],
    }));
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: read,
    });
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(read).toHaveBeenCalled();
    expect(screen.getByText(/References changed. Review the updated repairs/)).toBeInTheDocument();
    expect(screen.getByText(/Referenced by 1 semantic usage/)).toBeInTheDocument();
    expect((useProjectStore.getState().document as AuthoringProject).rooms.target).toBeDefined();
    expect(window.noveltea.nativeProjectSaveUnit).not.toHaveBeenCalled();
  });

  it('keeps a delete dialog reference summary stable during a native graph refresh, then updates inline', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    project.rooms.other = { id: 'other', label: 'Other', data: defaultRoomData('Other') };
    loadProject(project);
    await publishNativeViewGraphFixture();

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();

    const currentGraph = await window.noveltea.nativeProjectSemanticGraph(
      useProjectStore.getState().projectSessionId!,
      useCommandStore.getState().nativeWorkingRevision!,
    );
    if (currentGraph.mode !== 'full') throw new Error('Expected a full native graph fixture.');
    type FullGraph = Extract<typeof currentGraph, { mode: 'full' }>;
    let resolveGraph!: (value: FullGraph) => void;
    const pending = new Promise<FullGraph>((resolve) => {
      resolveGraph = resolve;
    });
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: vi.fn(() => pending),
    });
    let refresh!: Promise<void>;
    await act(async () => {
      refresh = nativeRendererGraphService.refresh();
      await Promise.resolve();
    });
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    expect(screen.queryByText(/Dependency analysis is updating or incomplete/)).toBeNull();
    expect(screen.queryByText('Checking references…')).toBeNull();
    // A routine background requery must not disable the reviewed action.
    // Click-time revalidation still guards the actual native command.
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();

    await act(async () => {
      resolveGraph({
        ...currentGraph,
        edges: [
          {
            id: 'native-refresh:target',
            source: { kind: 'record', collection: 'rooms', id: 'other' },
            target: { kind: 'record', collection: 'rooms', id: 'target' },
            sourcePath: '/rooms/other/data/exits/0/destination',
            targetPath: '/rooms/target',
            role: 'explicit-ref',
            facets: ['reference-integrity'],
            targetImpactPaths: ['/rooms/target'],
            repair: { kind: 'blocked', reason: 'Reference must be repaired manually.' },
          },
        ],
      });
      await refresh;
    });
    expect(screen.getByText(/Referenced by 1 semantic usage/)).toBeInTheDocument();
    expect(screen.queryByText('No references point to this record.')).toBeNull();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeDisabled();
  });

  it('preserves the reference summary and explains a real graph failure without flickering on retry', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    loadProject(project);
    await publishNativeViewGraphFixture();

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();

    const graph = await window.noveltea.nativeProjectSemanticGraph(
      useProjectStore.getState().projectSessionId!,
      useCommandStore.getState().nativeWorkingRevision!,
    );
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: vi.fn(async () => ({
        ...graph,
        complete: false,
        incompleteOwners: ['i18n/messages.yaml'],
      })),
    });
    await act(async () => {
      await nativeRendererGraphService.refresh();
    });
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    expect(screen.queryByText(/Reference analysis is unavailable/)).toBeNull();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();

    let resolveGraph!: (value: typeof graph) => void;
    const pending = new Promise<typeof graph>((resolve) => {
      resolveGraph = resolve;
    });
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: vi.fn(() => pending),
    });
    let refresh!: Promise<void>;
    await act(async () => {
      refresh = nativeRendererGraphService.refresh();
      await Promise.resolve();
    });
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    expect(screen.queryByText(/Reference analysis is unavailable/)).toBeNull();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();

    await act(async () => {
      resolveGraph(graph);
      await refresh;
    });
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    expect(screen.queryByText(/Reference analysis is unavailable/)).toBeNull();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();
  });

  it('deletes an invalid record when it is the only incomplete dependency owner', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    loadProject(project);
    await publishNativeViewGraphFixture({
      complete: false,
      incompleteOwners: ['rooms/target'],
    });

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
    const deleteButton = screen.getByRole('button', { name: /^delete$/i });
    expect(deleteButton).toBeEnabled();
    await user.click(deleteButton);
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as AuthoringProject).rooms.target,
      ).toBeUndefined(),
    );
    await waitFor(() => expect(screen.queryByRole('dialog')).not.toBeInTheDocument());
  });

  it('deletes an invalid Room with a dirty localized-key edit instead of rejecting its own unsaved changes', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    loadProject(project);
    const edit = await useCommandStore.getState().executeCommandAsync({
      type: 'project.replaceAtPath',
      payload: {
        path: '/rooms/target/data/description',
        value: { markup: 'active-text', source: { kind: 'localized', key: '' } },
      },
      originSaveUnitId: 'record:rooms:target',
      persistencePolicy: 'manual-save',
    });
    expect(edit.ok, JSON.stringify(edit.diagnostics)).toBe(true);
    await publishNativeViewGraphFixture({ complete: false, incompleteOwners: ['rooms/target'] });

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as AuthoringProject).rooms.target,
      ).toBeUndefined(),
    );
    expect(window.noveltea.nativeProjectSaveUnit).toHaveBeenCalled();
    let undo: Awaited<ReturnType<ReturnType<typeof useCommandStore.getState>['undoAsync']>>;
    await act(async () => {
      undo = await useCommandStore.getState().undoAsync();
    });
    expect(undo!.ok, JSON.stringify(undo!.diagnostics)).toBe(true);
    expect((useProjectStore.getState().document as AuthoringProject).rooms.target).toMatchObject({
      data: { description: project.rooms.target!.data.description },
    });
    await act(async () => {
      const redo = await useCommandStore.getState().redoAsync();
      expect(redo.ok, JSON.stringify(redo.diagnostics)).toBe(true);
    });
    expect((useProjectStore.getState().document as AuthoringProject).rooms.target).toBeUndefined();
  });

  it('offers explicit Force Delete when a different invalid record may hold unknown references', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    loadProject(project);
    await publishNativeViewGraphFixture({
      complete: false,
      incompleteOwners: ['rooms/unrelated'],
    });

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByText(/Another record is invalid/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeDisabled();
    await user.click(
      screen.getByLabelText(/Force delete and let validation report missing references/),
    );
    expect(screen.getByText(/Invalid records may still reference this record/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeEnabled();
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as AuthoringProject).rooms.target,
      ).toBeUndefined(),
    );
  });

  it('keeps Force Delete blocked when incomplete evidence is not record-scoped', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    loadProject(project);
    await publishNativeViewGraphFixture({
      complete: false,
      incompleteOwners: ['i18n/messages.yaml'],
    });

    render(<ProjectExplorer />);
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target Room');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(screen.getByRole('button', { name: /^delete$/i })).toBeDisabled();
    expect(
      screen.queryByLabelText(/Force delete and let validation report missing references/),
    ).toBeNull();
  });

  it.each(['rooms', 'layouts'] as const)(
    'closes the delete dialog when native %s auto-commit has already finished',
    async (collection) => {
      const user = userEvent.setup();
      stopGraphService = startAuthoringDependencyGraphService();
      const project = createAuthoringProject();
      if (collection === 'rooms') {
        project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
      } else {
        project.layouts.target = {
          id: 'target',
          label: 'Target',
          data: defaultLayoutData('Target'),
        };
      }
      loadProject(project);
      await publishNativeViewGraphFixture();
      render(<ProjectExplorer />);
      await user.click(screen.getByRole('button', { name: new RegExp(`^${collection}`, 'i') }));
      const target = screen.getByText('Target').closest('button');
      if (!target) throw new Error('Expected target record in explorer.');
      fireEvent.contextMenu(target);
      await user.click(screen.getByRole('button', { name: /^delete$/i }));
      expect(screen.getByText('No references point to this record.')).toBeInTheDocument();
      await user.click(screen.getByRole('button', { name: /^delete$/i }));
      await waitFor(() => expect(window.noveltea.nativeProjectSaveUnit).toHaveBeenCalled());
      expect(useCommandStore.getState().lastDiagnostics).toEqual([]);
      await waitFor(() =>
        expect(
          (useProjectStore.getState().document as AuthoringProject)[collection].target,
        ).toBeUndefined(),
      );
      expect(window.noveltea.nativeProjectSaveUnit).toHaveBeenCalled();
      await waitFor(() => expect(screen.queryByRole('dialog')).not.toBeInTheDocument());
    },
  );

  it('reviews attached YAML comments inside the existing record deletion dialog', async () => {
    const user = userEvent.setup();
    stopGraphService = startAuthoringDependencyGraphService();
    const project = createAuthoringProject();
    project.rooms.target = { id: 'target', label: 'Target', data: defaultRoomData('Target') };
    loadProject(project);
    await publishNativeViewGraphFixture();
    const baseSave = window.noveltea.nativeProjectSaveUnit;
    Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
      configurable: true,
      value: vi.fn(async (...args: Parameters<typeof baseSave>) => {
        if (args[3]?.comments === 'keep')
          return {
            accepted: false,
            error: 'Deleting commented records requires explicit Remove Comments approval.',
            commentImpacts: [
              {
                file: 'records/rooms/target.yaml',
                path: '/label',
                comment: ' author note',
                kind: 'deleted' as const,
              },
            ],
          } as Awaited<ReturnType<typeof baseSave>>;
        return baseSave(...args);
      }),
    });
    render(
      <>
        <ProjectCommentConfirmationDialog />
        <ProjectExplorer />
      </>,
    );
    await user.click(screen.getByRole('button', { name: /^rooms/i }));
    const target = screen.getByText('Target').closest('button');
    if (!target) throw new Error('Missing target');
    fireEvent.contextMenu(target);
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    act(() => {
      useWorkbenchStore.getState().openTab({
        id: 'tab:target',
        title: 'Target',
        editorType: 'room-detail',
        resource: {
          kind: 'record',
          stableId: 'record:rooms:target',
          collection: 'rooms',
          entityId: 'target',
        },
      });
      useDraftDirtyStore.getState().setDraftDirty('target-draft', {
        tabId: 'tab:target',
        dirty: true,
        label: 'Uncommitted draft',
      });
    });
    await user.click(screen.getByRole('button', { name: /^delete$/i }));
    expect(await screen.findByText('author note')).toBeInTheDocument();
    expect(screen.getAllByRole('dialog')).toHaveLength(1);
    await user.keyboard('{Escape}');
    await flushStructuralCommandPersistence();
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { target: { id: 'target' } },
    });
    expect(useDraftDirtyStore.getState().entriesByKey['target-draft']).toMatchObject({
      dirty: true,
    });
    expect(window.noveltea.nativeProjectSaveUnit).toHaveBeenCalledTimes(1);
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
  });
});
