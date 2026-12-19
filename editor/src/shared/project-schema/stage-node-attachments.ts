import { stageNodeAttachmentRegistry } from './stage-node-attachment-registry.generated';

type Rule = (typeof stageNodeAttachmentRegistry)[number];
type Attachment = Rule['id'];
type Node = object;
const rules: readonly Rule[] = stageNodeAttachmentRegistry;

function present(node: Node, rule: Rule): boolean {
  const fields = node as Record<string, unknown>;
  return rule.fields.some((field) => {
    const value = fields[field];
    return value !== undefined && value !== false && (!Array.isArray(value) || value.length > 0);
  });
}

function conflicts(a: Rule, b: Rule): boolean {
  return (
    a.id !== b.id &&
    ((a.group !== '' && a.group === b.group) ||
      (a.conflicts as readonly string[]).includes(b.id) ||
      (b.conflicts as readonly string[]).includes(a.id))
  );
}

function allowed(
  space: string | undefined,
  rule: Rule,
  active: readonly Rule[],
  billboard: boolean,
) {
  return (
    (!space || (rule.spaces as readonly string[]).includes(space)) &&
    (!billboard || rule.billboard) &&
    !active.some((other) => conflicts(rule, other)) &&
    rule.requires.every((id) => active.some((other) => other.id === id))
  );
}

function pairingAllowed(rule: Rule, node: Node): boolean {
  if (!('pairing' in rule)) return true;
  const {
    mesh,
    inputRegion,
    inputRegions = [],
  } = node as {
    mesh?: { primitive?: string; materialApplication?: unknown };
    inputRegion?: { shape: string; polygon?: unknown; hitTolerance?: number };
    inputRegions?: { shape: string; polygon?: unknown; hitTolerance?: number }[];
  };
  const regions = [...(inputRegion ? [inputRegion] : []), ...inputRegions];
  return (
    mesh?.primitive === rule.pairing.meshPrimitive &&
    mesh.materialApplication === undefined &&
    regions.length <= rule.pairing.maxInputRegions &&
    regions.every(
      (region) =>
        ['bounds', 'rect', 'normalized-rect'].includes(region.shape) &&
        !region.polygon &&
        !region.hitTolerance,
    )
  );
}

function hasBillboard(node: Node) {
  const transform = (node as { transform?: { billboard?: string } }).transform;
  return !!transform?.billboard && transform.billboard !== 'none';
}

export function attachmentViolations(space: string | undefined, node: Node): Attachment[] {
  const active = rules.filter((rule) => present(node, rule));
  const billboard = hasBillboard(node);
  return active
    .filter((rule) => !allowed(space, rule, active, billboard) || !pairingAllowed(rule, node))
    .map((rule) => rule.id);
}

export function availableStageNodeAttachments(space: string | undefined, node: Node) {
  const active = rules.filter((rule) => present(node, rule));
  const billboard = hasBillboard(node);
  const layout = rules.find((rule) => rule.id === 'layoutSurface');
  const fields = node as { inputRegion?: unknown; inputRegions?: unknown[] };
  const regionCount = Number(fields.inputRegion !== undefined) + (fields.inputRegions?.length ?? 0);
  const candidates = rules.filter(
    (rule) =>
      !(
        rule.id === 'inputRegions' &&
        layout &&
        'pairing' in layout &&
        present(node, layout) &&
        regionCount >= layout.pairing.maxInputRegions
      ) &&
      (!active.includes(rule) || rule.cardinality === 'multi') &&
      allowed(space, rule, active, billboard) &&
      pairingAllowed(rule, node),
  );
  return {
    common: candidates.filter((rule) => rule.editorGroup === 'common').map((rule) => rule.id),
    advanced: candidates.filter((rule) => rule.editorGroup === 'advanced').map((rule) => rule.id),
  };
}
