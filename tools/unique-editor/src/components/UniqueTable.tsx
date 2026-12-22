import { useEffect, useMemo, useState } from 'react';
import { COL, POWER_SLOTS, powerCol, type Base, type Issue, type UniqueRow } from '../lib/types';
import { shortEffect } from '../data/labels';

type SortKey = 'idx' | 'name' | 'base' | 'level' | 'value';

type Props = {
  rows: UniqueRow[];
  selected: number | null;
  onSelect: (id: number) => void;
  bases: Map<string, Base>;
  issuesByRow: Map<number, Issue[]>;
  dirty: Set<number>;
};

const PAGE_SIZES = [20, 50, 100];

function pageWindow(page: number, total: number): (number | '…')[] {
  if (total <= 7) return Array.from({ length: total }, (_, i) => i + 1);
  const set = new Set<number>([1, total, page - 1, page, page + 1]);
  const list = [...set].filter((p) => p >= 1 && p <= total).sort((a, b) => a - b);
  const out: (number | '…')[] = [];
  let prev = 0;
  for (const p of list) {
    if (prev && p - prev > 1) out.push('…');
    out.push(p);
    prev = p;
  }
  return out;
}

export function UniqueTable({ rows, selected, onSelect, bases, issuesByRow, dirty }: Props) {
  const [query, setQuery] = useState('');
  const [sortKey, setSortKey] = useState<SortKey>('idx');
  const [sortDir, setSortDir] = useState<1 | -1>(1);
  const [onlyDirty, setOnlyDirty] = useState(false);
  const [classFilter, setClassFilter] = useState('');
  const [page, setPage] = useState(1);
  const [pageSize, setPageSize] = useState(20);

  const classes = useMemo(() => {
    const set = new Set<string>();
    for (const b of bases.values()) if (b.class) set.add(b.class);
    return [...set].sort();
  }, [bases]);

  const filtered = useMemo(() => {
    const q = query.trim().toLowerCase();
    let list = rows;
    if (q) {
      list = list.filter((row) => {
        const name = row.cols[COL.NAME].toLowerCase();
        const base = row.cols[COL.BASE].toLowerCase();
        if (name.includes(q) || base.includes(q)) return true;
        for (let slot = 0; slot < POWER_SLOTS; slot++) {
          if (row.cols[powerCol(slot, 0)].toLowerCase().includes(q)) return true;
        }
        return false;
      });
    }
    if (classFilter) {
      list = list.filter((row) => bases.get(row.cols[COL.BASE])?.class === classFilter);
    }
    if (onlyDirty) list = list.filter((row) => dirty.has(row.id));

    const dir = sortDir;
    const sorted = [...list];
    sorted.sort((a, b) => {
      switch (sortKey) {
        case 'name':
          return a.cols[COL.NAME].localeCompare(b.cols[COL.NAME]) * dir;
        case 'base':
          return (bases.get(a.cols[COL.BASE])?.name ?? '').localeCompare(bases.get(b.cols[COL.BASE])?.name ?? '') * dir;
        case 'level':
          return (Number(a.cols[COL.LEVEL]) - Number(b.cols[COL.LEVEL])) * dir;
        case 'value':
          return (Number(a.cols[COL.VALUE]) - Number(b.cols[COL.VALUE])) * dir;
        default:
          return (a.id - b.id) * dir;
      }
    });
    return sorted;
  }, [rows, query, classFilter, onlyDirty, dirty, sortKey, sortDir, bases]);

  const totalPages = Math.max(1, Math.ceil(filtered.length / pageSize));
  useEffect(() => {
    if (page > totalPages) setPage(totalPages);
  }, [page, totalPages]);
  useEffect(() => {
    setPage(1);
  }, [query, classFilter, onlyDirty, pageSize]);

  const start = (page - 1) * pageSize;
  const visible = filtered.slice(start, start + pageSize);

  const clickSort = (key: SortKey) => {
    if (key === sortKey) setSortDir((d) => (d === 1 ? -1 : 1));
    else {
      setSortKey(key);
      setSortDir(key === 'idx' ? 1 : key === 'name' || key === 'base' ? 1 : -1);
    }
  };

  const arrow = (key: SortKey) => (sortKey === key ? (sortDir === 1 ? ' ▲' : ' ▼') : '');

  return (
    <div className="list">
      <div className="list-tools">
        <input
          className="input search"
          type="search"
          placeholder="Поиск: имя, база, эффект…"
          value={query}
          onChange={(e) => setQuery(e.target.value)}
        />
        <select className="input" value={classFilter} onChange={(e) => setClassFilter(e.target.value)} title="Фильтр по классу базы">
          <option value="">Все классы</option>
          {classes.map((c) => (
            <option key={c} value={c}>
              {c}
            </option>
          ))}
        </select>
        <label className="check" title="Показать только изменённые строки">
          <input type="checkbox" checked={onlyDirty} onChange={(e) => setOnlyDirty(e.target.checked)} />
          правки
        </label>
      </div>

      <div className="table-wrap">
        <table className="grid">
          <thead>
            <tr>
              <th className="num" onClick={() => clickSort('idx')} title="Сортировать по номеру строки">
                #{arrow('idx')}
              </th>
              <th onClick={() => clickSort('name')}>Название{arrow('name')}</th>
              <th onClick={() => clickSort('base')}>База{arrow('base')}</th>
              <th className="num" onClick={() => clickSort('level')} title="Минимальный уровень">
                Ур.{arrow('level')}
              </th>
              <th className="num" onClick={() => clickSort('value')}>
                Цена{arrow('value')}
              </th>
              <th>Эффекты</th>
              <th className="flag" title="Проверка">
                !
              </th>
            </tr>
          </thead>
          <tbody>
            {visible.map((row) => {
              const base = bases.get(row.cols[COL.BASE]);
              const powers: string[] = [];
              for (let slot = 0; slot < POWER_SLOTS; slot++) {
                const id = row.cols[powerCol(slot, 0)].trim();
                if (id) powers.push(shortEffect(id, row.cols[powerCol(slot, 1)], row.cols[powerCol(slot, 2)]));
              }
              const issues = issuesByRow.get(row.id) ?? [];
              const errors = issues.filter((i) => i.level === 'error').length;
              const warns = issues.length - errors;
              return (
                <tr
                  key={row.id}
                  className={`${row.id === selected ? 'is-selected' : ''} ${dirty.has(row.id) ? 'is-dirty' : ''}`}
                  onClick={() => onSelect(row.id)}
                >
                  <td className="num dim">{row.id}</td>
                  <td className="cell-name">
                    {row.cols[COL.NAME] || <span className="dim">—</span>}
                    {dirty.has(row.id) ? <span className="dot-dirty" title="Изменено" /> : null}
                  </td>
                  <td className="dim">{base?.name ?? row.cols[COL.BASE]}</td>
                  <td className="num">{row.cols[COL.LEVEL]}</td>
                  <td className="num dim">{row.cols[COL.VALUE]}</td>
                  <td className="cell-effects">
                    {powers.slice(0, 3).map((p, i) => (
                      <span key={`${p}-${i}`} className="chip">
                        {p}
                      </span>
                    ))}
                    {powers.length > 3 ? <span className="chip chip-more">+{powers.length - 3}</span> : null}
                  </td>
                  <td className="flag">
                    {errors > 0 ? <span className="badge badge-err" title={issues.filter((i) => i.level === 'error').map((i) => i.text).join('; ')}>{errors}</span> : null}
                    {warns > 0 ? <span className="badge badge-warn" title={issues.filter((i) => i.level === 'warn').map((i) => i.text).join('; ')}>{warns}</span> : null}
                  </td>
                </tr>
              );
            })}
            {visible.length === 0 ? (
              <tr>
                <td colSpan={7} className="empty-row">
                  Ничего не найдено
                </td>
              </tr>
            ) : null}
          </tbody>
        </table>
      </div>

      <div className="pager">
        <span className="pager-info">
          {filtered.length === 0 ? '0' : `${start + 1}–${Math.min(start + pageSize, filtered.length)}`} из {filtered.length}
        </span>
        <div className="pager-pages">
          <button className="pg" disabled={page === 1} onClick={() => setPage(1)} title="Первая">«</button>
          <button className="pg" disabled={page === 1} onClick={() => setPage((p) => p - 1)} title="Назад">‹</button>
          {pageWindow(page, totalPages).map((p, i) =>
            p === '…' ? (
              <span key={`gap-${i}`} className="pg-gap">…</span>
            ) : (
              <button key={p} className={`pg ${p === page ? 'is-on' : ''}`} onClick={() => setPage(p)}>
                {p}
              </button>
            ),
          )}
          <button className="pg" disabled={page === totalPages} onClick={() => setPage((p) => p + 1)} title="Вперёд">›</button>
          <button className="pg" disabled={page === totalPages} onClick={() => setPage(totalPages)} title="Последняя">»</button>
        </div>
        <select className="input size" value={pageSize} onChange={(e) => setPageSize(Number(e.target.value))} title="Строк на странице">
          {PAGE_SIZES.map((s) => (
            <option key={s} value={s}>
              {s}
            </option>
          ))}
        </select>
      </div>
    </div>
  );
}
