import { COL, POWER_SLOTS, powerCol, type Base, type Issue, type UniqueRow } from './types';

export type ValidateCtx = {
  bases: Map<string, Base>;
  powers: Set<string>;
  /** имена, встречающиеся больше одного раза */
  duplicateNames: Set<string>;
};

/** Эффекты, у которых первый параметр обязателен (иначе эффект бесполезен/подозрителен). */
const NEEDS_V1 = new Set([
  'SETDAM',
  'SETDUR',
  'DAMMOD',
  'DECAY',
  'CRYSTALLINE',
  'ADDACLIFE',
  'FASTATTACK',
  'FASTRECOVER',
  'STR',
  'DEX',
  'MAG',
  'VIT',
  'ATTRIBS',
  'RESALL',
  'RESFIRE',
  'RESLIGHT',
  'RESMAGIC',
  'LIGHT',
  'LIGHT_CURSE',
  'FIRE',
  'FIRE_ARROWS',
  'LIGHT_ARROWS',
  'STEALMANA',
  'STEALLIFE',
  'SPELL',
  'DUR',
]);

/** Эффекты, у которых обязательны оба параметра (диапазон). */
const NEEDS_RANGE = new Set(['SETDAM', 'SETDUR', 'ADDACLIFE', 'FIRE_ARROWS', 'LIGHT_ARROWS', 'RNDSTEALLIFE']);

export function validateRows(rows: UniqueRow[], bases: Map<string, Base>, powers: Set<string>): Issue[] {
  const counts = new Map<string, number>();
  for (const row of rows) {
    const name = row.cols[COL.NAME].trim();
    if (name) counts.set(name, (counts.get(name) ?? 0) + 1);
  }
  const duplicateNames = new Set([...counts.entries()].filter(([, n]) => n > 1).map(([name]) => name));
  const ctx: ValidateCtx = { bases, powers, duplicateNames };
  const issues: Issue[] = [];
  for (const row of rows) issues.push(...validateRow(row, ctx));
  return issues;
}

export function validateRow(row: UniqueRow, ctx: ValidateCtx): Issue[] {
  const out: Issue[] = [];
  const push = (level: Issue['level'], field: string, text: string, slot: number | null = null) =>
    out.push({ row: row.id, slot, field, level, text });

  const name = row.cols[COL.NAME].trim();
  if (!name) push('error', 'name', 'пустое имя');
  else if (ctx.duplicateNames.has(name)) push('error', 'name', `имя «${name}» повторяется`);

  const base = row.cols[COL.BASE].trim();
  if (!base) push('error', 'base', 'не выбрана база');
  else if (!ctx.bases.has(base)) push('error', 'base', `неизвестная база «${base}»`);

  const level = Number(row.cols[COL.LEVEL]);
  if (!Number.isFinite(level) || level < 1) push('warn', 'level', 'уровень должен быть ≥ 1');
  else if (level > 60) push('warn', 'level', 'уровень выше 60 — уник не выпадет');

  const value = Number(row.cols[COL.VALUE]);
  if (!Number.isFinite(value) || value < 0) push('warn', 'value', 'цена должна быть числом ≥ 0');

  const used = new Set<string>();
  for (let slot = 0; slot < POWER_SLOTS; slot++) {
    const power = row.cols[powerCol(slot, 0)].trim();
    const v1 = row.cols[powerCol(slot, 1)].trim();
    const v2 = row.cols[powerCol(slot, 2)].trim();
    if (!power) {
      if (v1 || v2) push('warn', `power${slot}`, 'значения без эффекта — будут отброшены', slot);
      continue;
    }
    if (!ctx.powers.has(power)) {
      push('error', `power${slot}`, `неизвестный эффект «${power}»`, slot);
      continue;
    }
    if (used.has(power)) push('warn', `power${slot}`, `эффект ${power} уже есть в другом слоте`, slot);
    used.add(power);
    if (NEEDS_RANGE.has(power) && (!v1 || !v2)) push('warn', `power${slot}`, `${power}: нужен диапазон (оба значения)`, slot);
    else if (NEEDS_V1.has(power) && !v1 && !v2) push('warn', `power${slot}`, `${power}: не задан параметр`, slot);
  }
  return out;
}

export function groupIssues(issues: Issue[]): Map<number, Issue[]> {
  const map = new Map<number, Issue[]>();
  for (const issue of issues) {
    const list = map.get(issue.row) ?? [];
    list.push(issue);
    map.set(issue.row, list);
  }
  return map;
}

export function issueCount(issues: Issue[]): { errors: number; warns: number } {
  let errors = 0;
  let warns = 0;
  for (const issue of issues) {
    if (issue.level === 'error') errors++;
    else warns++;
  }
  return { errors, warns };
}
