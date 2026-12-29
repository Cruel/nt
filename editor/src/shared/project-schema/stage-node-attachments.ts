import {
  stageNodeAttachmentRegistry,
  stageNodeGridMeshRules,
  stageNodeParameterContract,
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
export const emissionRules = compositingRule.emission;
export function emissionAllowed(node: Node): boolean {
  const { mesh } = node as { mesh?: { materialApplication?: unknown } };
  return !emissionRules.requiresUnmaterialedMesh || mesh?.materialApplication === undefined;
}
export const visualMaskRules = compositingRule.visualMask;
export const maximumBlurRadius = compositingRule.blur.maximumRadius;
export const maximumLocalEdge = compositingRule.maximumLocalEdge;
export const deformationRules = stageNodeAttachmentRegistry.find(
  (rule) => rule.id === 'deformation',
)!;

export type StageParameterWriter = (typeof stageNodeParameterContract.writers)[number];
export type StageParameterUnit = (typeof stageNodeParameterContract.units)[number];
/** Names one numeric control. `parameter` is also its path inside the attachment. */
export interface StageParameterAddress {
  attachment: string;
  behavior?: string;
  influence?: string;
  parameter: string;
}
const parameterComponents = { number: 1, vector2: 2, rgb: 3 } as const;
export interface StageParameterDescriptor {
  attachment: string;
  behavior?: string;
  parameter: string;
  type: keyof typeof parameterComponents;
  unit: StageParameterUnit;
  domain: { minimum?: number; exclusiveMinimum?: number; maximum?: number; nonzero?: boolean };
  default: number | readonly number[];
  influences?: readonly string[];
  writers: readonly StageParameterWriter[];
}
export type StageParameterError = 'unknown-address' | 'invalid-influence' | 'unsupported-writer';

const parameterDescriptors: readonly StageParameterDescriptor[] =
  stageNodeParameterContract.descriptors;

/** Every control of an attachment that one writer may change, for Inspector and binding choices. */
export function stageParameters(
  attachment: string,
  behavior: string | undefined,
  writer: StageParameterWriter,
): StageParameterDescriptor[] {
  return parameterDescriptors.filter(
    (item) =>
      item.attachment === attachment && item.behavior === behavior && item.writers.includes(writer),
  );
}

export function resolveStageParameter(
  address: StageParameterAddress,
  writer: StageParameterWriter,
): StageParameterDescriptor | StageParameterError {
  const found = parameterDescriptors.find(
    (item) =>
      item.attachment === address.attachment &&
      item.behavior === address.behavior &&
      item.parameter === address.parameter,
  );
  if (!found) return 'unknown-address';
  const slots = found.influences ?? [];
  if (slots.length ? !slots.includes(address.influence ?? '') : address.influence !== undefined)
    return 'invalid-influence';
  return found.writers.includes(writer) ? found : 'unsupported-writer';
}

/** Joins the present address parts with dots, attachment first. Every writer stores this path. */
export function stageParameterPath({
  attachment,
  behavior,
  influence,
  parameter,
}: StageParameterAddress): string {
  return [attachment, behavior, influence, parameter]
    .filter((part) => part !== undefined)
    .join('.');
}

export function resolveStageParameterPath(
  path: string,
  writer: StageParameterWriter,
): StageParameterDescriptor | StageParameterError {
  for (const item of parameterDescriptors) {
    const { attachment, behavior, parameter } = item;
    for (const influence of [undefined, ...(item.influences ?? [])])
      if (stageParameterPath({ attachment, behavior, influence, parameter }) === path)
        return resolveStageParameter({ attachment, behavior, influence, parameter }, writer);
  }
  return 'unknown-address';
}

/** Canonical paths of every control that one writer may change. */
export function stageParameterPaths(writer: StageParameterWriter): string[] {
  return parameterDescriptors.flatMap((item) => {
    if (!item.writers.includes(writer)) return [];
    const { attachment, behavior, parameter } = item;
    return (item.influences ?? [undefined]).map((influence) =>
      stageParameterPath({ attachment, behavior, influence, parameter }),
    );
  });
}

/** The paths that this node can carry. A flattened group accepts blur without Compositing. */
export function stageNodeParameterPaths(
  node: {
    flatten?: boolean;
    compositing?: { mask?: unknown; emission?: unknown };
    deformation?: { kind?: string; r?: unknown; g?: unknown; b?: unknown; a?: unknown };
    audioSource?: unknown;
    simulationSurface?: unknown;
    particleEmitter?: unknown;
  },
  writer: StageParameterWriter,
): string[] {
  return stageParameterPaths(writer).filter((path) => {
    if (path === 'compositing.blurRadius') return node.flatten === true;
    if (path.startsWith('simulationSurface.')) return node.simulationSurface !== undefined;
    if (path.startsWith('particleEmitter.')) return node.particleEmitter !== undefined;
    if (path.startsWith('audioSource.')) return node.audioSource !== undefined;
    if (path.startsWith('compositing.mask.')) return node.compositing?.mask !== undefined;
    if (path.startsWith('compositing.emission.')) return node.compositing?.emission !== undefined;
    const { deformation } = node;
    if (!deformation || !path.startsWith(`deformation.${deformation.kind}.`)) return false;
    if (deformation.kind !== 'weightedTransform') return true;
    return deformation[path.split('.')[2] as 'r' | 'g' | 'b' | 'a'] !== undefined;
  });
}

export function stageParameterAccepts(
  { type, domain }: StageParameterDescriptor,
  value: number | readonly number[],
): boolean {
  const components = typeof value === 'number' ? [value] : value;
  const { minimum = -Infinity, exclusiveMinimum = -Infinity, maximum = Infinity } = domain;
  return (
    (typeof value === 'number') === (type === 'number') &&
    components.length === parameterComponents[type] &&
    components.every(
      (item) =>
        Number.isFinite(item) && item >= minimum && item > exclusiveMinimum && item <= maximum,
    ) &&
    (!domain.nonzero || components.some((item) => item !== 0))
  );
}
/** Row-major rows R, G, B, A over (r, g, b, a, 1). */
export const identityColorMatrix: readonly number[] = Array.from({ length: 20 }, (_, index) =>
  index % 6 === 0 ? 1 : 0,
);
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

export function childClipAllowed(space: string | undefined): boolean {
  return !space || (compositingRule.childClip.spaces as readonly string[]).includes(space);
}

export function isIdentityColorMatrix(matrix: readonly number[] | undefined): boolean {
  return !matrix || matrix.every((value, index) => value === identityColorMatrix[index]);
}

// A clip alone needs no drawable. Output effects always do.
function clipOnly(node: Node): boolean {
  const { compositing } = node as {
    compositing?: {
      blendMode?: string;
      clip?: unknown;
      colorMatrix?: readonly number[];
      emission?: unknown;
      mask?: unknown;
      blurRadius?: number;
    };
  };
  return (
    compositing?.clip !== undefined &&
    compositing.mask === undefined &&
    compositing.emission === undefined &&
    !compositing.blurRadius &&
    (compositing.blendMode ?? defaultStageBlendMode) === defaultStageBlendMode &&
    isIdentityColorMatrix(compositing.colorMatrix)
  );
}

function requiresAnySatisfied(rule: Rule, active: readonly Rule[], clipIsEnough = false): boolean {
  if (!('requiresAny' in rule) || (clipIsEnough && rule.id === 'compositing')) return true;
  const ids: readonly string[] = rule.requiresAny;
  return active.some((other) => ids.includes(other.id));
}

function allowedForValidation(
  space: string | undefined,
  rule: Rule,
  active: readonly Rule[],
  billboard: boolean,
  clipIsEnough = false,
): boolean {
  return (
    (!space || (rule.spaces as readonly string[]).includes(space)) &&
    (!billboard || rule.billboard) &&
    !active.some((other) => conflicts(rule, other)) &&
    rule.requires.every((id) => active.some((other) => other.id === id)) &&
    requiresAnySatisfied(rule, active, clipIsEnough)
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
    !requiresAnySatisfied(rule, active, space !== undefined && childClipAllowed(space))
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

/** Material Meshes take transparency from the Material, which the native compiler checks. */
export function visualMaskAllowed(node: Node): boolean {
  const { mesh } = node as { mesh?: { transparent?: boolean; materialApplication?: unknown } };
  return (
    !visualMaskRules.requiresTransparentMesh ||
    !mesh ||
    !!mesh.transparent ||
    mesh.materialApplication !== undefined
  );
}

export function visualMaskNeedsBounds(node: Node): boolean {
  const { flatten, flattenBounds } = node as { flatten?: boolean; flattenBounds?: unknown };
  return !!flatten && flattenBounds === undefined;
}

export function visualMaskViolation(node: Node): { path: string[]; message: string } | null {
  const { compositing } = node as {
    compositing?: { mask?: { coordinates?: string; image?: unknown; output?: unknown } };
  };
  const mask = compositing?.mask;
  if (!mask) return null;
  if ((mask.image === undefined) === (mask.output === undefined))
    return {
      path: ['compositing', 'mask'],
      message: 'A Visual Mask uses either an image or a Stage Output.',
    };
  if (!visualMaskAllowed(node))
    return {
      path: ['compositing', 'mask'],
      message: 'A Visual Mask on a Mesh requires a transparent Mesh.',
    };
  if (mask.coordinates === 'local' && visualMaskNeedsBounds(node))
    return {
      path: ['compositing', 'mask', 'coordinates'],
      message: 'A local-space Visual Mask on a flattened group requires flattenBounds.',
    };
  return null;
}

/** Only a completed group can be blurred, so an ordinary drawable never needs filter passes. */
export function blurViolation(node: Node): boolean {
  const { flatten, compositing } = node as {
    flatten?: boolean;
    compositing?: { blurRadius?: number };
  };
  return !!compositing?.blurRadius && !flatten;
}

export function deformationViolation(node: Node): string | null {
  const { deformation, gridMesh, flatten, flattenBounds } = node as {
    deformation?: unknown;
    gridMesh?: unknown;
    flatten?: boolean;
    flattenBounds?: unknown;
  };
  if (deformation === undefined) return null;
  if (gridMesh === undefined) return 'Deformation requires gridMesh.';
  if (flatten && flattenBounds === undefined)
    return 'Deformation of a flattened group requires flattenBounds.';
  return null;
}

export function attachmentTargetMissing(id: StageNodeAttachmentId, node: Node): boolean {
  const rule = rulesById.get(id);
  return (
    !!rule &&
    !requiresAnySatisfied(
      rule,
      rules.filter((candidate) => present(node, candidate)),
      clipOnly(node),
    )
  );
}

type LocalRect = { x: number; y: number; width: number; height: number };

function withinLocalRange(rect: LocalRect): boolean {
  return (
    rect.x >= -maximumLocalEdge &&
    rect.y >= -maximumLocalEdge &&
    rect.x + rect.width <= maximumLocalEdge &&
    rect.y + rect.height <= maximumLocalEdge
  );
}

export function canvasBoundsViolations(
  space: string | undefined,
  node: Node,
): { path: string[]; message: string }[] {
  const { flatten, flattenBounds, compositing } = node as {
    flatten?: boolean;
    flattenBounds?: LocalRect;
    compositing?: { clip?: LocalRect };
  };
  const violations: { path: string[]; message: string }[] = [];
  if (flattenBounds && !flatten)
    violations.push({
      path: ['flattenBounds'],
      message: 'Flatten bounds require a flattened group.',
    });
  if (flattenBounds && !withinLocalRange(flattenBounds))
    violations.push({
      path: ['flattenBounds'],
      message: `Flatten bounds must stay within ±${maximumLocalEdge}.`,
    });
  const clip = compositing?.clip;
  if (clip && !childClipAllowed(space))
    violations.push({
      path: ['compositing', 'clip'],
      message: 'A child clip requires a Canvas Stage.',
    });
  if (clip && !withinLocalRange(clip))
    violations.push({
      path: ['compositing', 'clip'],
      message: `A child clip must stay within ±${maximumLocalEdge}.`,
    });
  return violations;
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
    return 'Grid mesh requires a Visual, a flattened group, or a World plane.';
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
        !allowedForValidation(space, rule, active, billboard, clipOnly(node)) ||
        !pairingAllowed(rule, node),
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
      (!('requiresGridMesh' in rule) || gridMeshEligible(space, node)) &&
      pairingAllowed(rule, node, true),
  );
  const isCommon = (rule: Rule) =>
    (rule.commonContexts as readonly StageNodeEditorContext[]).includes(context);
  return {
    common: candidates.filter(isCommon).map((rule) => rule.id),
    advanced: candidates.filter((rule) => !isCommon(rule)).map((rule) => rule.id),
  };
}
