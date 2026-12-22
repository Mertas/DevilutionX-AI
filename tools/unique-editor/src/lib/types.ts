export type UniqueRow = {
  /** порядковый номер строки в таблице (0 = первый уник) */
  id: number;
  cols: string[];
};

export const COL = {
  NAME: 0,
  CURSOR: 1,
  BASE: 2,
  LEVEL: 3,
  VALUE: 4,
} as const;

export const POWER_SLOTS = 6;

/** индекс первой колонки блока силы: power, value1, value2 */
export const powerCol = (slot: number, part: 0 | 1 | 2) => 5 + slot * 3 + part;

export type Issue = {
  row: number;
  slot: number | null;
  field: string;
  level: 'error' | 'warn';
  text: string;
};

export type Base = {
  code: string;
  id: string;
  name: string;
  class: string;
  equipType: string;
  itemType: string;
  cursor: string;
  durability: number;
  damage: [number, number];
  armor: [number, number];
  req: { str: number; mag: number; dex: number };
};

export type Catalog = {
  generatedFrom: string;
  header: string[];
  powers: string[];
  cursors: string[];
  bases: Base[];
  uniques: string[][];
};
