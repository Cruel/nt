import { describe, expect, it, vi } from 'vite-plus/test';
import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import {
  InteractableDefinitionPropertiesEditor,
  InteractableInstancePropertiesEditor,
} from '@/components/properties/InteractablePropertyEditors';
import { useEntityUsagesStore } from '@/project/entity-usages-store';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

describe('Interactable Property editors', () => {
  it('treats a compatible formerly-local key as an inherited override and resets it to the inherited Default', async () => {
    const user = userEvent.setup();
    const onChange = vi.fn();
    const project = createAuthoringProject();
    project.interactables.key = {
      id: 'key',
      label: 'Key',
      defaultProperties: [
        {
          id: 'quality',
          label: 'Quality',
          type: 'string',
          nullable: false,
          defaultValue: 'definition',
        },
      ],
      data: defaultInteractableData('Key'),
    };
    const instance = defaultInteractableInstanceData('key-instance', 'key');
    instance.localProperties.push({
      id: 'quality',
      label: 'Old local Quality',
      type: 'string',
      nullable: false,
      value: 'instance',
    });

    render(
      <InteractableInstancePropertiesEditor
        project={project}
        instanceId="key-instance"
        instance={instance}
        onChange={onChange}
      />,
    );

    expect(screen.getByText('"instance"')).toBeInTheDocument();
    expect(screen.queryByText('override')).not.toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Actions for Quality' }));
    await user.click(screen.getByRole('menuitem', { name: 'Reset quality' }));

    expect(onChange).toHaveBeenCalledWith({
      ...instance,
      localProperties: [],
    });
  });

  it('counts/navigates exact Instance references and reports standalone rename repair metadata', async () => {
    const user = userEvent.setup();
    const onChange = vi.fn();
    const project = createAuthoringProject();
    project.interactables.key = {
      id: 'key',
      label: 'Key',
      data: defaultInteractableData('Key'),
    };
    const instance = defaultInteractableInstanceData('key-instance', 'key');
    instance.localProperties.push({
      id: 'condition',
      label: 'Condition',
      type: 'string',
      nullable: false,
      value: 'ready',
    });
    project.interactableInstances['key-instance'] = instance;
    project.scenes.references = {
      id: 'references',
      label: 'References',
      data: {
        operation: {
          kind: 'set-property',
          owner: {
            kind: 'interactable',
            interactable: { $ref: { registry: 'interactableInstances', id: 'key-instance' } },
          },
          property: { key: 'condition' },
          value: 'used',
        },
      } as never,
    };
    useEntityUsagesStore.getState().clearUsages();

    render(
      <InteractableInstancePropertiesEditor
        project={project}
        instanceId="key-instance"
        instance={instance}
        onChange={onChange}
      />,
    );

    await user.click(screen.getByRole('button', { name: '1 usage for condition' }));
    expect(useEntityUsagesStore.getState().result).toEqual(
      expect.objectContaining({
        displayLabel: 'interactable-instance/key-instance · condition',
        usages: [
          expect.objectContaining({
            sourceCollection: 'scenes',
            sourceId: 'references',
            path: '/scenes/references/data/operation/property/key',
          }),
        ],
      }),
    );

    await user.click(screen.getByText('Condition'));
    const idInput = screen.getByDisplayValue('condition');
    await user.clear(idInput);
    await user.type(idInput, 'state');
    await user.click(screen.getByRole('button', { name: 'Save changes' }));

    expect(onChange).toHaveBeenCalledWith(
      {
        ...instance,
        localProperties: [
          {
            id: 'state',
            label: 'Condition',
            type: 'string',
            nullable: false,
            value: 'ready',
          },
        ],
      },
      { kind: 'rename', fromId: 'condition', toId: 'state' },
    );
  });

  it('treats an Archetype Property schema as inherited and resets a definition Default override', async () => {
    const user = userEvent.setup();
    const onChange = vi.fn();
    const project = createAuthoringProject();
    project.archetypes.base = {
      id: 'base',
      label: 'Base Prop',
      data: {
        kind: 'archetype',
        instanceKind: 'interactable',
        base: null,
        overrides: {
          '/defaultProperties': [
            {
              id: 'quality',
              label: 'Quality',
              type: 'string',
              nullable: false,
              defaultValue: 'base',
            },
          ],
        },
      },
    };
    project.interactables.key = {
      id: 'key',
      label: 'Key',
      archetype: { $ref: { collection: 'archetypes', id: 'base' } },
      archetypeOverrides: {},
      traits: [],
      defaultProperties: [
        {
          id: 'quality',
          label: 'Quality',
          type: 'string',
          nullable: false,
          defaultValue: 'definition',
        },
      ],
      data: defaultInteractableData('Key'),
    };

    render(
      <InteractableDefinitionPropertiesEditor
        project={project}
        definitionId="key"
        properties={project.interactables.key.defaultProperties!}
        attachedTraits={[]}
        onChange={onChange}
      />,
    );

    expect(screen.getByText('"definition"')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Actions for Quality' }));
    await user.click(screen.getByRole('menuitem', { name: 'Reset quality' }));
    expect(onChange).toHaveBeenCalledWith({ properties: [], traits: [] });
  });

  it('preserves an inherited Archetype Trait when specializing a definition Default', async () => {
    const user = userEvent.setup();
    const onChange = vi.fn();
    const project = createAuthoringProject();
    project.traits.inspectable = {
      id: 'inspectable',
      label: 'Inspectable',
      ownerKinds: ['interactable'],
      properties: [
        { id: 'clue', label: 'Clue', type: 'string', nullable: false, defaultValue: 'base' },
      ],
    };
    project.archetypes.base = {
      id: 'base',
      label: 'Base Prop',
      data: {
        kind: 'archetype',
        instanceKind: 'interactable',
        base: null,
        overrides: { '/traits': ['inspectable'] },
      },
    };
    project.interactables.key = {
      id: 'key',
      label: 'Key',
      archetype: { $ref: { collection: 'archetypes', id: 'base' } },
      archetypeOverrides: {},
      traits: [],
      data: defaultInteractableData('Key'),
    };

    render(
      <InteractableDefinitionPropertiesEditor
        project={project}
        definitionId="key"
        properties={[]}
        attachedTraits={['inspectable']}
        onChange={onChange}
      />,
    );

    await user.click(screen.getByRole('button', { name: 'Actions for Clue' }));
    await user.click(screen.getByRole('menuitem', { name: 'Set Default' }));
    const value = screen.getByDisplayValue('base');
    await user.clear(value);
    await user.type(value, 'specific');
    await user.click(screen.getByRole('button', { name: 'Save changes' }));

    expect(onChange).toHaveBeenCalledWith({
      traits: ['inspectable'],
      properties: [
        {
          id: 'clue',
          label: 'Clue',
          type: 'string',
          nullable: false,
          defaultValue: 'specific',
        },
      ],
    });
  });
});
