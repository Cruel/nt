// Immutable hash trie: each update copies at most eight 16-way branches and
// the hash-collision leaf. Old preview snapshots keep their own roots.
type Entry<V> = readonly [string, V];
type Leaf<V> = { hash: number; entries: readonly Entry<V>[]; firstKey: string };
type Branch<V> = { children: readonly (Trie<V> | undefined)[]; firstKey: string };
type Trie<V> = Leaf<V> | Branch<V>;

function hash(key: string): number {
  let value = 2166136261;
  for (let i = 0; i < key.length; i++) value = Math.imul(value ^ key.charCodeAt(i), 16777619);
  return value >>> 0;
}

function slot(value: number, depth: number): number {
  return (value >>> (depth * 4)) & 15;
}

function leaf<V>(hash: number, entries: readonly Entry<V>[]): Leaf<V> {
  let firstKey = entries[0]![0];
  for (const [key] of entries) if (key < firstKey) firstKey = key;
  return { hash, entries, firstKey };
}
function branch<V>(children: readonly (Trie<V> | undefined)[]): Branch<V> {
  let firstKey: string | undefined;
  for (const child of children)
    if (child && (firstKey === undefined || child.firstKey < firstKey)) firstKey = child.firstKey;
  return { children, firstKey: firstKey! };
}

function mergeLeaves<V>(left: Leaf<V>, right: Leaf<V>, depth: number): Trie<V> {
  const children: (Trie<V> | undefined)[] = [];
  const a = slot(left.hash, depth);
  const b = slot(right.hash, depth);
  if (a === b) children[a] = mergeLeaves(left, right, depth + 1);
  else {
    children[a] = left;
    children[b] = right;
  }
  return branch(children);
}

function change<V>(
  node: Trie<V> | undefined,
  key: string,
  code: number,
  entry: Entry<V> | undefined,
  depth: number,
): Trie<V> | undefined {
  if (!node) return entry ? leaf(code, [entry]) : undefined;
  if ('entries' in node) {
    if (node.hash !== code) return entry ? mergeLeaves(node, leaf(code, [entry]), depth) : node;
    const index = node.entries.findIndex(([candidate]) => candidate === key);
    if (index < 0 && !entry) return node;
    if (index >= 0 && entry && node.entries[index]![1] === entry[1]) return node;
    const entries = [...node.entries];
    if (index < 0) entries.push(entry!);
    else if (entry) entries[index] = entry;
    else entries.splice(index, 1);
    return entries.length ? leaf(code, entries) : undefined;
  }
  const index = slot(code, depth);
  const previous = node.children[index];
  const next = change(previous, key, code, entry, depth + 1);
  if (previous === next) return node;
  const children = [...node.children];
  children[index] = next;
  const present = children.filter((child) => child !== undefined);
  if (!present.length) return undefined;
  if (present.length === 1 && 'entries' in present[0]!) return present[0];
  return branch(children);
}

function* walk<V>(node: Trie<V> | undefined): Generator<Entry<V>> {
  if (!node) return;
  if ('entries' in node) yield* node.entries;
  else for (const child of node.children) yield* walk(child);
}

type HashedEntry<V> = { code: number; entry: Entry<V> };
function build<V>(entries: HashedEntry<V>[], depth: number): Trie<V> | undefined {
  if (!entries.length) return undefined;
  const code = entries[0]!.code;
  if (entries.every((item) => item.code === code))
    return leaf(
      code,
      entries.map((item) => item.entry),
    );
  const buckets: HashedEntry<V>[][] = [];
  for (const item of entries) (buckets[slot(item.code, depth)] ??= []).push(item);
  return branch(buckets.map((bucket) => build(bucket, depth + 1)));
}

export function compareGraphKeys(a: string, b: string): number {
  return a < b ? -1 : a > b ? 1 : 0;
}

/** Lookup and publication do not enumerate unrelated keys. Only consumers
 * asking to iterate the entire map pay for its deterministic ordered view. */
export class ResidentGraphMap<V> implements ReadonlyMap<string, V> {
  #ordered?: Map<string, V>;
  readonly #root: Trie<V> | undefined;
  private constructor(
    root: Trie<V> | undefined,
    readonly size: number,
  ) {
    this.#root = root;
    Object.freeze(this);
  }

  static empty<V>(): ResidentGraphMap<V> {
    return new ResidentGraphMap<V>(undefined, 0);
  }

  static from<V>(entries: Iterable<Entry<V>>): ResidentGraphMap<V> {
    const unique = entries instanceof Map ? entries : new Map(entries);
    return new ResidentGraphMap(
      build(
        [...unique].map((entry) => ({ code: hash(entry[0]), entry })),
        0,
      ),
      unique.size,
    );
  }

  get(key: string): V | undefined {
    const code = hash(key);
    let node = this.#root;
    let depth = 0;
    while (node && 'children' in node) node = node.children[slot(code, depth++)];
    return node?.hash === code
      ? node.entries.find(([candidate]) => candidate === key)?.[1]
      : undefined;
  }

  has(key: string): boolean {
    return this.get(key) !== undefined;
  }

  firstKey(): string | undefined {
    return this.#root?.firstKey;
  }

  *unorderedKeys(): IterableIterator<string> {
    for (const [key] of walk(this.#root)) yield key;
  }

  with(key: string, value: V): ResidentGraphMap<V> {
    const next = change(this.#root, key, hash(key), [key, value], 0);
    return next === this.#root
      ? this
      : new ResidentGraphMap(next, this.size + (this.has(key) ? 0 : 1));
  }

  without(key: string): ResidentGraphMap<V> {
    const next = change(this.#root, key, hash(key), undefined, 0);
    return next === this.#root ? this : new ResidentGraphMap(next, this.size - 1);
  }

  private ordered() {
    return (this.#ordered ??= new Map(
      [...walk(this.#root)].sort(([a], [b]) => compareGraphKeys(a, b)),
    ));
  }

  entries() {
    return this.ordered().entries();
  }
  keys() {
    return this.ordered().keys();
  }
  values() {
    return this.ordered().values();
  }
  [Symbol.iterator]() {
    return this.entries();
  }
  forEach(
    callback: (value: V, key: string, map: ReadonlyMap<string, V>) => void,
    thisArg?: unknown,
  ) {
    for (const [key, value] of this) callback.call(thisArg, value, key, this);
  }
}
