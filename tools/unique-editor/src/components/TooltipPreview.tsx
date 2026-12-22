import { COL, POWER_SLOTS, powerCol, type Base, type UniqueRow } from '../lib/types';
import { describe } from '../data/labels';

type Props = { row: UniqueRow | null; base: Base | null };

export function TooltipPreview({ row, base }: Props) {
  if (!row) {
    return (
      <div className="tt tt-empty">
        <div className="tt-name">Предпросмотр</div>
        <div className="tt-hint">Выбери предмет слева — здесь появится его карточка.</div>
      </div>
    );
  }

  const cols = row.cols;
  const powers: { id: string; v1: string; v2: string }[] = [];
  for (let slot = 0; slot < POWER_SLOTS; slot++) {
    const id = cols[powerCol(slot, 0)].trim();
    if (!id) continue;
    powers.push({ id, v1: cols[powerCol(slot, 1)].trim(), v2: cols[powerCol(slot, 2)].trim() });
  }
  const find = (id: string) => powers.find((p) => p.id === id);

  const setDam = find('SETDAM');
  const setAc = find('SETAC');
  const nomInstr = find('NOMINSTR');

  const damage = setDam ? [Number(setDam.v1) || 0, Number(setDam.v2) || 0] : base?.damage;
  const armor = setAc ? [Number(setAc.v1) || 0, 0] : base?.armor;

  const req: string[] = [];
  if (base) {
    if (base.req.str > 0) req.push(`сила ${base.req.str}`);
    if (base.req.dex > 0) req.push(`ловкость ${base.req.dex}`);
  }
  if (nomInstr) req.length = 0;

  const name = cols[COL.NAME].trim() || 'Без имени';
  const level = cols[COL.LEVEL].trim();
  // SETDAM/SETAC/NOMINSTR уже отражены в строке урона/брони и требованиях.
  const shown = powers.filter((p) => p.id !== 'SETDAM' && p.id !== 'SETAC' && p.id !== 'NOMINSTR');

  return (
    <div className="tt">
      <div className="tt-name">{name}</div>
      <div className="tt-base">
        {base ? base.name : 'база не выбрана'}
        {base ? <span className="tt-sub"> · {base.itemType || base.class}</span> : null}
      </div>

      <div className="tt-divider" />

      {base?.itemType === 'Bow' || base?.itemType === 'Sword' || base?.itemType === 'Axe' || base?.itemType === 'Blunt' || base?.itemType === 'Staff' ? (
        damage ? (
          <div className="tt-stat">
            Урон: {damage[0]}–{damage[1]}
            {setDam ? <span className="tt-mod"> (переопределён)</span> : null}
          </div>
        ) : null
      ) : armor && (armor[0] > 0 || setAc) ? (
        <div className="tt-stat">
          Броня: {armor[0]}
          {setAc ? <span className="tt-mod"> (переопределена)</span> : null}
        </div>
      ) : null}

      {req.length > 0 ? <div className="tt-req">Требуется: {req.join(', ')}</div> : <div className="tt-req tt-req-none">Без требований</div>}
      {nomInstr ? <div className="tt-mod-line">Нет требования силы</div> : null}
      {base ? <div className="tt-dim">Прочность: {base.durability}</div> : null}

      {shown.length > 0 ? (
        <>
          <div className="tt-divider" />
          <ul className="tt-effects">
            {shown.map((p, i) => {
              const text = describe(p.id, p.v1, p.v2);
              return (
                <li key={`${p.id}-${i}`} className={text ? '' : 'tt-unknown'}>
                  {text ?? `${p.id} ${p.v1}${p.v2 ? `–${p.v2}` : ''}`}
                </li>
              );
            })}
          </ul>
        </>
      ) : powers.length === 0 ? (
        <div className="tt-hint">Эффектов нет — предмет будет обычным.</div>
      ) : null}

      <div className="tt-divider" />
      <div className="tt-foot">
        <span>ур. {level || '?'}</span>
        <span>{Number(cols[COL.VALUE]) > 0 ? `${Number(cols[COL.VALUE]).toLocaleString('ru-RU')} зол.` : 'цена не задана'}</span>
      </div>
      <div className="tt-caption">Предпросмотр приблизительный: точный текст собирает движок игры.</div>
    </div>
  );
}
