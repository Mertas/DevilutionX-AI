import type { UniqueRow } from './types';

export function parseTsv(text: string): string[][] {
  const clean = text.replace(/^\uFEFF/, '');
  return clean
    .split(/\r?\n/)
    .filter((line) => line.length > 0)
    .map((line) => line.split('\t'));
}

export function toTsv(rows: UniqueRow[], header: string[]): string {
  const lines = [header.join('\t')];
  for (const row of rows) {
    const cells = row.cols.slice(0, header.length);
    while (cells.length < header.length) cells.push('');
    lines.push(cells.join('\t'));
  }
  return lines.join('\r\n') + '\r\n';
}

/** Приводит произвольный TSV к строкам модели: без заголовка, ровно N колонок. */
export function rowsFromCells(cells: string[][], width: number): UniqueRow[] {
  return cells.map((row, index) => {
    const cols = row.slice(0, width);
    while (cols.length < width) cols.push('');
    return { id: index, cols };
  });
}

export function downloadText(filename: string, text: string) {
  const blob = new Blob([text], { type: 'text/tab-separated-values;charset=utf-8' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
