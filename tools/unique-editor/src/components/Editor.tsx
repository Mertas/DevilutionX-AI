import { COL, POWER_SLOTS, powerCol, type Base, type Issue, type UniqueRow } from '../lib/types';
import { describe, powerLabel, RANGE_POWERS } from '../data/labels';

type Props = {
  row: UniqueRow;
  base: Base | null;
  bases: Base[];
  cursors: string[];
  powers: string[];
  issues: Issue[];
  dirty: boolean;
  onChange: (cols: string[]) => void;
  onReset: () => void;
};

export function Editor({ row, base, bases, cursors, powers, issues, dirty, onChange, onReset }: Props) {
  const set = (index: number, value: string) => {
    const cols = [...row.cols];
    cols[index] = value;
    onChange(cols);
  };

  const cellIssue = (field: string, slot: number | null) =>
    issues.filter((i) => i.field === field && i.slot === slot);

  const fieldClass = (field: string, slot: number | null = null, extra = '') => {
    const list = cellIssue(field, slot);
    const level = list.some((i) => i.level === 'error') ? 'has-error' : list.length ? 'has-warn' : '';
    return `field ${extra} ${level}`;
  };

  const byClass = new Map<string, Base[]>();
  for (const b of bases) {
    const key = b.class || 'Прочее';
    const list = byClass.get(key) ?? [];
    list.push(b);
    byClass.set(key, list);
  }

  return (
    <div className="editor">
      <div className="editor-head">
        <span className="editor-ord">#{row.id}</span>
        <input
          className={`input name-input ${cellIssue('name', null).length ? 'has-error' : ''}`}
          value={row.cols[COL.NAME]}
          placeholder="Имя уникального предмета"
          onChange={(e) => set(COL.NAME, e.target.value)}
        />
        <button className="btn btn-ghost" onClick={onReset} disabled={!dirty} title="Вернуть строку к состоянию из таблицы">
          Отменить правки
        </button>
      </div>

      <div className="form-grid">
        <label className={fieldClass('base')}>
          <span className="field-label">База</span>
          <select className="input" value={row.cols[COL.BASE]} onChange={(e) => set(COL.BASE, e.target.value)}>
            {!bases.some((b) => b.code === row.cols[COL.BASE]) && row.cols[COL.BASE] ? (
              <option value={row.cols[COL.BASE]}>{row.cols[COL.BASE]} (нет в itemdat)</option>
            ) : null}
            <option value="">— выбери базу —</option>
            {[...byClass.entries()].map(([cls, list]) => (
              <optgroup key={cls} label={cls}>
                {list.map((b) => (
                  <option key={b.code} value={b.code}>
                    {b.name} ({b.code})
                  </option>
                ))}
              </optgroup>
            ))}
          </select>
          {base ? (
            <span className="field-hint">
              {base.itemType || base.class} · {base.equipType || '—'} · прочность {base.durability}
              {base.req.str || base.req.dex ? ` · сила ${base.req.str} / ловк. ${base.req.dex}` : ' · без требований'}
            </span>
          ) : null}
        </label>

        <label className={fieldClass('cursor')}>
          <span className="field-label">Иконка (cursorGraphic)</span>
          <input
            className="input"
            list="cursor-list"
            value={row.cols[COL.CURSOR]}
            placeholder="пусто = иконка базы"
            onChange={(e) => set(COL.CURSOR, e.target.value)}
          />
          <datalist id="cursor-list">
            {cursors.map((c) => (
              <option key={c} value={c} />
            ))}
          </datalist>
          <span className="field-hint">Оставь пусто — возьмётся иконка базового предмета.</span>
        </label>

        <label className={fieldClass('level')}>
          <span className="field-label">Мин. уровень</span>
          <input className="input" inputMode="numeric" value={row.cols[COL.LEVEL]} onChange={(e) => set(COL.LEVEL, e.target.value)} />
          <span className="field-hint">1–60; от него зависит, где выпадает.</span>
        </label>

        <label className={fieldClass('value')}>
          <span className="field-label">Цена</span>
          <input className="input" inputMode="numeric" value={row.cols[COL.VALUE]} onChange={(e) => set(COL.VALUE, e.target.value)} />
          <span className="field-hint">Золото у торговца.</span>
        </label>
      </div>

      <div className="powers-head">
        <span className="section-title">Эффекты</span>
        <span className="section-note">до {POWER_SLOTS} штук; порядок влияет на текст подсказки</span>
      </div>

      <div className="powers">
        {Array.from({ length: POWER_SLOTS }, (_, slot) => {
          const power = row.cols[powerCol(slot, 0)];
          const v1 = row.cols[powerCol(slot, 1)];
          const v2 = row.cols[powerCol(slot, 2)];
          const text = power ? describe(power, v1, v2) : null;
          const range = power ? RANGE_POWERS.has(power) : false;
          const slotIssues = issues.filter((i) => i.slot === slot);
          return (
            <div key={slot} className={`power-row ${power ? 'is-used' : ''}`}>
              <span className="power-num">{slot + 1}</span>
              <select
                className={`input power-select ${slotIssues.some((i) => i.level === 'error') ? 'has-error' : ''}`}
                value={power}
                onChange={(e) => {
                  const cols = [...row.cols];
                  cols[powerCol(slot, 0)] = e.target.value;
                  if (!e.target.value) {
                    cols[powerCol(slot, 1)] = '';
                    cols[powerCol(slot, 2)] = '';
                  }
                  onChange(cols);
                }}
              >
                <option value="">— нет —</option>
                {powers.map((p) => (
                  <option key={p} value={p}>
                    {powerLabel(p)}
                  </option>
                ))}
              </select>
              <input
                className="input num-input"
                inputMode="numeric"
                placeholder={range ? 'мин' : 'знач.'}
                title={range ? 'Минимум диапазона' : 'Значение'}
                value={v1}
                disabled={!power}
                onChange={(e) => set(powerCol(slot, 1), e.target.value)}
              />
              <input
                className="input num-input"
                inputMode="numeric"
                placeholder={range ? 'макс' : '—'}
                title={range ? 'Максимум диапазона' : 'Второе значение (обычно не нужно)'}
                value={v2}
                disabled={!power}
                onChange={(e) => set(powerCol(slot, 2), e.target.value)}
              />
              <button
                className="icon-btn"
                title="Очистить слот"
                disabled={!power}
                onClick={() => {
                  const cols = [...row.cols];
                  cols[powerCol(slot, 0)] = '';
                  cols[powerCol(slot, 1)] = '';
                  cols[powerCol(slot, 2)] = '';
                  onChange(cols);
                }}
              >
                ×
              </button>
              <div className="power-hint">
                {slotIssues.length > 0 ? <span className="hint-bad">{slotIssues.map((i) => i.text).join('; ')}</span> : text ? <span>{text}</span> : <span className="dim">слот свободен</span>}
              </div>
            </div>
          );
        })}
      </div>

      {issues.length > 0 ? (
        <ul className="issues">
          {issues.map((i, idx) => (
            <li key={idx} className={i.level === 'error' ? 'issue-err' : 'issue-warn'}>
              {i.level === 'error' ? 'Ошибка' : 'Замечание'}: {i.text}
              {i.slot !== null ? ` (слот ${i.slot + 1})` : ''}
            </li>
          ))}
        </ul>
      ) : (
        <div className="issues-ok">Строка без замечаний</div>
      )}
    </div>
  );
}
