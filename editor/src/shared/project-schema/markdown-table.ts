// GFM treats unescaped pipes as separators even inside inline code spans.
export function markdownRow(...cells: (string | number)[]): string {
  const escaped = cells.map((cell) =>
    String(cell).replaceAll('|', '\\|').replace(/\r?\n/g, '<br>'),
  );
  return `| ${escaped.join(' | ')} |`;
}
