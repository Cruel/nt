interface TreeNode<T> {
  id: string;
  children?: readonly T[];
}

export interface ExplorerRow<T> {
  node: T;
  depth: number;
}

// Flatten only expanded branches, preserving the tree's placement IDs (a
// record can appear under multiple chapters) and preorder display order.
export function visibleExplorerRows<T extends TreeNode<T>>(
  tree: readonly T[],
  expanded: readonly string[],
  followed: readonly string[],
): ExplorerRow<T>[] {
  const open = new Set([...expanded, ...followed]);
  const rows: ExplorerRow<T>[] = [];
  const visit = (nodes: readonly T[], depth: number) => {
    for (const node of nodes) {
      rows.push({ node, depth });
      if (node.children && open.has(node.id)) visit(node.children, depth + 1);
    }
  };
  visit(tree, 0);
  return rows;
}
