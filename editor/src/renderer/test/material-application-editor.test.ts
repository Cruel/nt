import { createElement } from 'react';
import { describe, expect, it, vi } from 'vite-plus/test';
import { fireEvent, render, screen } from '@testing-library/react';
import {
  MaterialApplicationEditor,
  materialApplicationParameterOverrideCompatible,
  materialApplicationPreviewOverrides,
} from '@/components/materials/MaterialApplicationEditor';
import type { EffectiveInteractableProperty } from '../../shared/project-schema/authoring-interactable-properties';
import { effectiveMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';

const previewResource = vi.hoisted(() => ({ value: null as unknown }));

vi.mock('@/material-preview/material-preview-provider', () => ({
  useMaterialPreviewResource: () => previewResource.value,
}));

function property(
  id: string,
  type: 'boolean' | 'integer' | 'number',
): EffectiveInteractableProperty {
  return {
    id,
    contract: { id, type, nullable: false },
    source: 'definition',
    traitIds: [],
  };
}

describe('Material Application specialization', () => {
  it('projects literal, Property, standard-facet, and texture occurrence context into previews', () => {
    const application = {
      material: { $ref: { collection: 'materials' as const, id: 'panel' } },
      parameters: {
        u_literal: { type: 'float' as const, source: { kind: 'literal' as const, value: 0.25 } },
        u_heat: { type: 'float' as const, source: { kind: 'property' as const, property: 'heat' } },
        u_time: {
          type: 'float' as const,
          source: { kind: 'standard-facet' as const, facet: 'occurrence-time' as const },
        },
      },
      textures: {
        s_noise: { source: { $ref: { collection: 'assets' as const, id: 'noise' } } },
      },
    };
    const heat = property('heat', 'number');
    heat.defaultValue = 0.75;

    expect(materialApplicationPreviewOverrides(application, [heat])).toEqual({
      parameters: {
        u_literal: { type: 'float', value: 0.25 },
        u_heat: { type: 'float', value: 0.75 },
        u_time: { type: 'float', standardFacet: 'occurrence-time' },
      },
      textures: { s_noise: { assetId: 'noise' } },
    });
  });

  it('resolves sparse Instance entries over Definition entries and reveals inherited values when reset', () => {
    const inherited = {
      material: { $ref: { collection: 'materials' as const, id: 'base' } },
      parameters: {
        u_amount: { type: 'float' as const, source: { kind: 'literal' as const, value: 0.25 } },
        u_definition: { type: 'float' as const, source: { kind: 'literal' as const, value: 0.5 } },
      },
      textures: {},
    };
    const specialized = effectiveMaterialApplication(inherited, {
      material: { $ref: { collection: 'materials', id: 'special' } },
      parameters: {
        u_amount: { type: 'float', source: { kind: 'literal', value: 0.75 } },
      },
      textures: {},
    });
    expect(specialized?.material.$ref.id).toBe('special');
    expect(specialized?.parameters.u_amount).toEqual({
      type: 'float',
      source: { kind: 'literal', value: 0.75 },
    });
    expect(specialized?.parameters.u_definition).toEqual(inherited.parameters.u_definition);

    const reset = effectiveMaterialApplication(inherited, {
      material: null,
      parameters: {},
      textures: {},
    });
    expect(reset).toEqual(inherited);
  });
});

describe('MaterialApplicationEditor parameter compatibility', () => {
  const properties = [
    property('heat', 'number'),
    property('count', 'integer'),
    property('lit', 'boolean'),
  ];

  it('accepts compatible Property bindings and keeps incompatible ones dormant', () => {
    expect(
      materialApplicationParameterOverrideCompatible(
        'float',
        { type: 'float', source: { kind: 'property', property: 'heat' } },
        properties,
      ),
    ).toBe(true);
    expect(
      materialApplicationParameterOverrideCompatible(
        'vec2',
        { type: 'vec2', source: { kind: 'property', property: 'heat' } },
        properties,
      ),
    ).toBe(false);
    expect(
      materialApplicationParameterOverrideCompatible(
        'bool',
        { type: 'bool', source: { kind: 'property', property: 'missing' } },
        properties,
      ),
    ).toBe(false);
  });

  it('accepts literal Curve overrides and no live source for them', () => {
    const stops = [{ t: 0, value: 1, mode: 'linear' as const }];
    expect(
      materialApplicationParameterOverrideCompatible(
        'curve',
        { type: 'curve', source: { kind: 'literal', value: stops } },
        properties,
      ),
    ).toBe(true);
    expect(
      materialApplicationParameterOverrideCompatible(
        'curve',
        { type: 'curve', source: { kind: 'property', property: 'heat' } },
        properties,
      ),
    ).toBe(false);
  });

  it('edits the stops of a Curve override in place', () => {
    previewResource.value = {
      resolved: { parameters: {}, textures: {} },
      derivedInterface: { uniforms: { u_curve: { type: 'curve' } }, samplers: {} },
    };
    const onChange = vi.fn();
    const application = {
      material: { $ref: { collection: 'materials' as const, id: 'ramp' } },
      parameters: {
        u_curve: {
          type: 'curve' as const,
          source: {
            kind: 'literal' as const,
            value: [
              { t: 0, value: 0, mode: 'linear' as const },
              { t: 1, value: 1, mode: 'linear' as const },
            ],
          },
        },
      },
      textures: {},
    };
    render(
      createElement(MaterialApplicationEditor, {
        project: createAuthoringProject(),
        value: application,
        expectedRole: 'engine-2d',
        onChange,
        hideMaterialSelector: true,
      }),
    );
    fireEvent.change(screen.getByLabelText('Value of stop 2'), { target: { value: '4' } });
    expect(onChange).toHaveBeenLastCalledWith({
      ...application,
      parameters: {
        u_curve: {
          type: 'curve',
          source: {
            kind: 'literal',
            value: [
              { t: 0, value: 0, mode: 'linear' },
              { t: 1, value: 4, mode: 'linear' },
            ],
          },
        },
      },
    });
  });

  it('permits standard facets only for float inputs', () => {
    expect(
      materialApplicationParameterOverrideCompatible(
        'float',
        { type: 'float', source: { kind: 'standard-facet', facet: 'paint-width' } },
        properties,
      ),
    ).toBe(true);
    expect(
      materialApplicationParameterOverrideCompatible(
        'vec4',
        { type: 'vec4', source: { kind: 'standard-facet', facet: 'paint-width' } },
        properties,
      ),
    ).toBe(false);
  });

  it('keeps the Property and facet sources of a parameter in its source menu', async () => {
    previewResource.value = {
      derivedInterface: { uniforms: { u_heat: { type: 'float', default: 0 } }, samplers: {} },
      resolved: { parameters: {} },
    };
    const application = (source: object) => ({
      material: { $ref: { collection: 'materials' as const, id: 'panel' } },
      parameters: { u_heat: { type: 'float' as const, source: source as never } },
      textures: {},
    });
    const onChange = vi.fn();
    const editor = (source: object) =>
      createElement(MaterialApplicationEditor, {
        project: createAuthoringProject(),
        value: application(source),
        expectedRole: 'engine-2d',
        hideMaterialSelector: true,
        properties: [{ ...property('heat', 'number'), value: 0.75 }, property('lit', 'boolean')],
        onChange,
      });
    const choose = async (group: string, item: string) => {
      fireEvent.click(screen.getByRole('button', { name: /^u_heat source: / }));
      fireEvent.click(await screen.findByRole('menuitem', { name: group }));
      fireEvent.click(await screen.findByRole('menuitem', { name: item }));
    };
    const { rerender } = render(editor({ kind: 'literal', value: 0.5 }));
    await choose('Bind Property', 'heat');
    expect(screen.queryByRole('menuitem', { name: 'lit' })).not.toBeInTheDocument();
    expect(onChange).toHaveBeenLastCalledWith(application({ kind: 'property', property: 'heat' }));
    await choose('Use Standard Facet', 'camera-zoom');
    expect(onChange).toHaveBeenLastCalledWith(
      application({ kind: 'standard-facet', facet: 'camera-zoom' }),
    );
    rerender(editor({ kind: 'property', property: 'heat' }));
    fireEvent.click(screen.getByRole('button', { name: 'u_heat source: Property · heat' }));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Unbind' }));
    expect(onChange).toHaveBeenLastCalledWith(application({ kind: 'literal', value: 0.75 }));
  });
});
