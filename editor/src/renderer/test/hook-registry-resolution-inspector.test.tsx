import { render, screen } from '@testing-library/react';
import { describe, expect, it } from 'vite-plus/test';
import { HookRegistryResolutionInspector } from '@/components/HookRegistryResolutionInspector';
import { analyzeHookRegistry } from '../../shared/hook-registry-analysis';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';

function addScript(project: ReturnType<typeof createAuthoringProject>, id: string) {
  project.scripts[id] = {
    id,
    label: id,
    data: {
      kind: 'script-module',
      source: { kind: 'project-file', path: `scripts/${id}.lua` },
    },
  };
}

function addRoom(project: ReturnType<typeof createAuthoringProject>, id: string) {
  project.rooms[id] = { id, label: id, data: defaultRoomData(id) };
  return project.rooms[id].data;
}

describe('HookRegistryResolutionInspector', () => {
  it('shows the exact Room mapping and source uncertainty', () => {
    const project = createAuthoringProject();
    addScript(project, 'exact-hooks');
    const room = addRoom(project, 'chapter.foyer');
    room.scriptHooks.push({
      hook: 'before-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'exact-hooks' } },
        export: 'handler',
      },
    });

    render(
      <HookRegistryResolutionInspector
        analysis={analyzeHookRegistry(project)}
        hook="before-enter"
        target="chapter.foyer"
      />,
    );

    expect(screen.getByText('exact-hooks.handler')).toBeInTheDocument();
    expect(screen.getByText('Room definition')).toBeInTheDocument();
    expect(screen.getByText('gameplay-effect')).toBeInTheDocument();
    expect(screen.getAllByText('chapter.foyer').length).toBeGreaterThanOrEqual(1);
    expect(screen.getByText('Static result may be incomplete')).toBeInTheDocument();
  });

  it('surfaces ambiguous competing registrations', () => {
    const project = createAuthoringProject();
    addScript(project, 'direct-hooks');
    addScript(project, 'other-hooks');
    const room = addRoom(project, 'foyer');
    room.scriptHooks.push({
      hook: 'can-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'direct-hooks' } },
        export: 'handler',
      },
    });

    room.scriptHooks.push({
      hook: 'can-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'other-hooks' } },
        export: 'handler',
      },
    });
    render(
      <HookRegistryResolutionInspector
        analysis={analyzeHookRegistry(project)}
        hook="can-enter"
        target="foyer"
      />,
    );

    expect(screen.getByText('Ambiguous static resolution')).toBeInTheDocument();
    expect(screen.getAllByTestId('hook-registry-conflict')).toHaveLength(2);
    expect(screen.getByText('direct-hooks.handler')).toBeInTheDocument();
    expect(screen.getByText('other-hooks.handler')).toBeInTheDocument();
    expect(screen.getAllByText('synchronous-expression')).toHaveLength(2);
  });

  it('warns when dynamic Bootstrap behavior makes static resolution incomplete', () => {
    const project = createAuthoringProject();
    addScript(project, 'room-hooks');
    addRoom(project, 'foyer');

    render(
      <HookRegistryResolutionInspector
        analysis={analyzeHookRegistry(project)}
        hook="after-enter"
        target="foyer"
      />,
    );

    expect(screen.getAllByText('Static result may be incomplete')).toHaveLength(2);
    expect(
      screen.getByText(/dynamic Bootstrap registration or import behavior/i),
    ).toBeInTheDocument();
  });
});
