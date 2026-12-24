import {
  stageNodeAttachmentRegistry,
  stageNodeGridMeshRules,
  stageNodeSpaceRules,
} from './stage-node-attachment-registry.generated';

type Rule = (typeof stageNodeAttachmentRegistry)[number];
export type StageNodeAttachmentId = Rule['id'];
export type StageNodeEditorContext = 'empty' | 'drawable' | 'cameraLight' | 'composition';
type Node = object;
const compositingRule = stageNodeAttachmentRegistry.find((rule) => rule.id === 'compositing')!;
export const stageBlendModes = compositingRule.blendModes.values;
export type StageBlendMode = (typeof stageBlendModes)[number];
export const defaultStageBlendMode: StageBlendMode = compositingRule.blendModes.default;
const rules: readonly Rule[] = stageNodeAttachmentRegistry;
const rulesById = new Map<StageNodeAttachmentId, Rule>(rules.map((rule) => [rule.id, rule]));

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

function requiresAnySatisfied(rule: Rule, active: readonly Rule[]): boolean {
  if (!('requiresAny' in rule)) return true;
  const ids: readonly string[] = rule.requiresAny;
  return active.some((other) => ids.includes(other.id));
}

function allowedForValidation(
  space: string | undefined,
  rule: Rule,
  active: readonly Rule[],
  billboard: boolean,
): boolean {
  return (
    (!space || (rule.spaces as readonly string[]).includes(space)) &&
    (!billboard || rule.billboard) &&
    !active.some((other) => conflicts(rule, other)) &&
    rule.requires.every((id) => active.some((other) => other.id === id)) &&
    requiresAnySatisfied(rule, active)
  );
}

function allowedForAdd(
  space: string | undefined,
  rule: Rule,
  active: readonly Rule[],
  billboard: boolean,
): boolean {
  if (
    (space && !(rule.spaces as readonly string[]).includes(space)) ||
    (billboard && !rule.billboard) ||
    active.some((other) => conflicts(rule, other)) ||
    !requiresAnySatisfied(rule, active)
  )
    return false;
  const autoPair = rule.autoPairRequires as readonly string[];
  for (const requiredId of rule.requires) {
    if (active.some((other) => other.id === requiredId)) continue;
    if (!autoPair.includes(requiredId)) return false;
    const requiredRule = rulesById.get(requiredId as StageNodeAttachmentId);
    if (!requiredRule || !allowedForValidation(space, requiredRule, active, billboard))
      return false;
  }
  return true;
}

function pairingAllowed(rule: Rule, node: Node, allowAutoPairMesh = false): boolean {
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
  const meshOk =
    mesh !== undefined
      ? mesh.primitive === rule.pairing.meshPrimitive &&
        (rule.pairing.meshMaterial || mesh.materialApplication === undefined)
      : allowAutoPairMesh && (rule.autoPairRequires as readonly string[]).includes('mesh');
  return (
    meshOk &&
    regions.length <= rule.pairing.maxInputRegions &&
    (!rule.pairing.rectangularRegions ||
      regions.every(
        (region) =>
          ['bounds', 'rect', 'normalized-rect'].includes(region.shape) &&
          !region.polygon &&
          !region.hitTolerance,
      ))
  );
}

function hasBillboard(node: Node): boolean {
  const transform = (node as { transform?: { billboard?: string } }).transform;
  return !!transform?.billboard && transform.billboard !== 'none';
}

export function billboardViolation(space: string | undefined, node: Node): boolean {
  if (!hasBillboard(node) || !space) return false;
  const spaceRule = stageNodeSpaceRules[space as keyof typeof stageNodeSpaceRules];
  return spaceRule ? !spaceRule.billboard : false;
}

// Material Meshes take transparency from the Material alpha mode, which the native compiler checks.
export function blendModeAllowed(node: Node, mode: StageBlendMode): boolean {
  const { mesh } = node as { mesh?: { transparent?: boolean; materialApplication?: unknown } };
  if (!mesh || mesh.transparent || mesh.materialApplication !== undefined) return true;
  return !(compositingRule.blendModes.requiresTransparentMesh as readonly string[]).includes(mode);
}

export function blendModeViolation(node: Node): boolean {
  const { compositing } = node as { compositing?: { blendMode?: StageBlendMode } };
  return !blendModeAllowed(node, compositing?.blendMode ?? defaultStageBlendMode);
}

export function attachmentTargetMissing(id: StageNodeAttachmentId, node: Node): boolean {
  const rule = rulesById.get(id);
  return (
    !!rule &&
    !requiresAnySatisfied(
      rule,
      rules.filter((candidate) => present(node, candidate)),
    )
  );
}

/** Whether the Node has a drawable that its single `gridMesh` can subdivide. */
export function gridMeshEligible(space: string | undefined, node: Node): boolean {
  const mesh = (node as { mesh?: { primitive?: string } }).mesh;
  return stageNodeGridMeshRules.hosts.some((host) => {
    const rule = rulesById.get(host.attachment);
    return (
      rule !== undefined &&
      present(node, rule) &&
      (!space || host.space === space) &&
      (!('meshPrimitive' in host) || mesh?.primitive === host.meshPrimitive)
    );
  });
}

export function gridMeshFits({ columns, rows }: { columns: number; rows: number }): boolean {
  const { maxCellsPerAxis, maxVertices } = stageNodeGridMeshRules;
  return (
    [columns, rows].every(
      (axis) => Number.isInteger(axis) && axis >= 1 && axis <= maxCellsPerAxis,
    ) && (columns + 1) * (rows + 1) <= maxVertices
  );
}

export function gridMeshViolation(space: string | undefined, node: Node): string | null {
  const grid = (node as { gridMesh?: { columns: number; rows: number } }).gridMesh;
  if (grid === undefined) return null;
  if (!gridMeshEligible(space, node))
    return 'Grid mesh requires a Canvas Visual, a flattened group, or a World plane.';
  if (!gridMeshFits(grid))
    return `Grid mesh allows at most ${stageNodeGridMeshRules.maxVertices} vertices.`;
  return null;
}

/** Removes a grid mesh that an edit left without a drawable to subdivide. */
export function withoutOrphanedGridMesh<T extends Node>(space: string | undefined, node: T): T {
  if (!('gridMesh' in node) || gridMeshEligible(space, node)) return node;
  const next = { ...node };
  delete (next as { gridMesh?: unknown }).gridMesh;
  return next;
}

export function inferStageNodeEditorContext(node: Node): StageNodeEditorContext {
  const active = new Set(rules.filter((rule) => present(node, rule)).map((rule) => rule.id));
  if (active.has('composition')) return 'composition';
  if (
    active.has('visual') ||
    active.has('mesh') ||
    active.has('model') ||
    active.has('text') ||
    active.has('layoutSurface') ||
    active.has('canvasLayout')
  )
    return 'drawable';
  if (active.has('camera') || active.has('light')) return 'cameraLight';
  return 'empty';
}

export function attachmentViolations(
  space: string | undefined,
  node: Node,
): StageNodeAttachmentId[] {
  const active = rules.filter((rule) => present(node, rule));
  const billboard = hasBillboard(node);
  return active
    .filter(
      (rule) =>
        !allowedForValidation(space, rule, active, billboard) || !pairingAllowed(rule, node),
    )
    .map((rule) => rule.id);
}

export function attachmentAutoPairRequirements(
  id: StageNodeAttachmentId,
  node: Node,
): StageNodeAttachmentId[] {
  const rule = rulesById.get(id);
  if (!rule) return [];
  const active = new Set(rules.filter((candidate) => present(node, candidate)).map((r) => r.id));
  return (rule.autoPairRequires as readonly StageNodeAttachmentId[]).filter(
    (requiredId) => !active.has(requiredId),
  );
}

export function availableStageNodeAttachments(space: string | undefined, node: Node) {
  const active = rules.filter((rule) => present(node, rule));
  const billboard = hasBillboard(node);
  const context = inferStageNodeEditorContext(node);
  const layout = rulesById.get('layoutSurface');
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
      allowedForAdd(space, rule, active, billboard) &&
      pairingAllowed(rule, node, true),
  );
  const isCommon = (rule: Rule) =>
    (rule.commonContexts as readonly StageNodeEditorContext[]).includes(context);
  return {
    common: candidates.filter(isCommon).map((rule) => rule.id),
    advanced: candidates.filter((rule) => !isCommon(rule)).map((rule) => rule.id),
  };
}
