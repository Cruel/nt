import type {
  LayoutContractData,
  LayoutHudShapeData,
  LayoutStateShapeData,
} from './project-schema/authoring-layouts';

function lowerShapeForWire(shape: LayoutStateShapeData | LayoutHudShapeData): unknown {
  const common = {
    type: shape.type,
    nullable: shape.nullable,
    hasDefault: Object.prototype.hasOwnProperty.call(shape, 'defaultValue'),
    defaultValue: shape.defaultValue ?? null,
  };
  if (shape.type === 'array') return { ...common, items: lowerShapeForWire(shape.items) };
  if (shape.type === 'object')
    return {
      ...common,
      fields: Object.entries(shape.fields)
        .sort(([left], [right]) => left.localeCompare(right))
        .map(([id, field]) => ({
          id,
          required: field.required,
          shape: lowerShapeForWire(field.shape),
        })),
    };
  return common;
}

export function lowerLayoutStateShapeForWire(shape: LayoutStateShapeData): unknown {
  return lowerShapeForWire(shape);
}

export function lowerLayoutHudShapeForWire(shape: LayoutHudShapeData): unknown {
  return lowerShapeForWire(shape);
}

export function lowerLayoutContractForWire(contract: LayoutContractData) {
  return {
    inputs: Object.entries(contract.inputs)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([id, input]) => ({
        id,
        type: input.type,
        nullable: input.nullable,
        hasDefault: Object.prototype.hasOwnProperty.call(input, 'defaultValue'),
        defaultValue: input.defaultValue ?? null,
      })),
    signals: Object.entries(contract.signals)
      .sort(([left], [right]) => left.localeCompare(right))
      .map(([id, signal]) => ({
        id,
        fields: Object.entries(signal.fields)
          .sort(([left], [right]) => left.localeCompare(right))
          .map(([fieldId, field]) => ({
            id: fieldId,
            type: field.type,
            nullable: field.nullable,
            required: field.required,
          })),
      })),
    state: contract.state ? lowerLayoutStateShapeForWire(contract.state) : null,
    hud: contract.hud
      ? {
          fields: Object.entries(contract.hud.fields)
            .sort(([left], [right]) => left.localeCompare(right))
            .map(([id, shape]) => ({
              id,
              shape: lowerLayoutHudShapeForWire(shape),
            })),
          events: Object.entries(contract.hud.events)
            .sort(([left], [right]) => left.localeCompare(right))
            .map(([id, event]) => ({
              id,
              fields: Object.entries(event.fields)
                .sort(([left], [right]) => left.localeCompare(right))
                .map(([fieldId, field]) => ({
                  id: fieldId,
                  required: field.required,
                  shape: lowerLayoutHudShapeForWire(field.shape),
                })),
            })),
        }
      : null,
    feeds: contract.feeds
      ? Object.entries(contract.feeds)
          .sort(([left], [right]) => left.localeCompare(right))
          .map(([id, port]) => ({ id, forwardInput: port.forwardInput ?? false }))
      : [],
  };
}
