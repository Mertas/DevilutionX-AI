/** Человеческие подписи и форматирование эффектов unique_itemdat.tsv. */
type Desc = (v1: string, v2: string) => string | null;

const pct = (v: string) => (v === '' ? null : Number(v));
const plus = (n: number) => (n >= 0 ? `+${n}` : `−${Math.abs(n)}`);

const tierName = (v: string) => {
  switch (Number(v)) {
    case 1:
      return 'быстрая';
    case 2:
      return 'очень быстрая';
    case 3:
      return 'стремительная';
    case 4:
      return 'мгновенная';
    default:
      return `уровень ${v}`;
  }
};

export const DESCRIBE: Record<string, Desc> = {
  TOHIT: (a) => (pct(a) === null ? null : `${plus(Number(a))}% к шансу попасть`),
  TOHIT_CURSE: (a) => (pct(a) === null ? null : `−${a}% к шансу попасть`),
  DAMP: (a) => (pct(a) === null ? null : `${plus(Number(a))}% к урону`),
  DAMP_CURSE: (a) => (pct(a) === null ? null : `−${a}% к урону`),
  TOHIT_DAMP: (a, b) => (pct(a) === null ? null : `${plus(Number(a))}% к шансу попасть, ${plus(Number(b || a))}% к урону`),
  TOHIT_DAMP_CURSE: (a, b) => (pct(a) === null ? null : `−${a}% к шансу попасть, −${b || a}% к урону`),
  ACP: (a) => (pct(a) === null ? null : `${plus(Number(a))}% к классу брони`),
  ACP_CURSE: (a) => (pct(a) === null ? null : `−${a}% к классу брони`),
  SETAC: (a) => (pct(a) === null ? null : `класс брони: ${a}`),
  FIRERES: (a) => (pct(a) === null ? null : `${plus(Number(a))}% к сопротивлению огню`),
  LIGHTRES: (a) => (pct(a) === null ? null : `${plus(Number(a))}% к сопротивлению молнии`),
  MAGICRES: (a) => (pct(a) === null ? null : `${plus(Number(a))}% к сопротивлению магии`),
  ALLRES: (a) => (pct(a) === null ? null : `${plus(Number(a))}% ко всем сопротивлениям`),
  FIREDAM: (a, b) => (pct(a) === null ? null : `урон огнём: ${a}${b ? `–${b}` : ''}`),
  LIGHTDAM: (a, b) => (pct(a) === null ? null : `урон молнией: ${a}${b ? `–${b}` : ''}`),
  STR: (a) => (pct(a) === null ? null : `${plus(Number(a))} к силе`),
  STR_CURSE: (a) => (pct(a) === null ? null : `−${a} к силе`),
  MAG: (a) => (pct(a) === null ? null : `${plus(Number(a))} к магии`),
  MAG_CURSE: (a) => (pct(a) === null ? null : `−${a} к магии`),
  DEX: (a) => (pct(a) === null ? null : `${plus(Number(a))} к ловкости`),
  DEX_CURSE: (a) => (pct(a) === null ? null : `−${a} к ловкости`),
  VIT: (a) => (pct(a) === null ? null : `${plus(Number(a))} к живучести`),
  VIT_CURSE: (a) => (pct(a) === null ? null : `−${a} к живучести`),
  ATTRIBS: (a) => (pct(a) === null ? null : `${plus(Number(a))} ко всем характеристикам`),
  ATTRIBS_CURSE: (a) => (pct(a) === null ? null : `−${a} ко всем характеристикам`),
  LIFE: (a) => (pct(a) === null ? null : `${plus(Number(a))} к запасу жизни`),
  LIFE_CURSE: (a) => (pct(a) === null ? null : `−${a} к запасу жизни`),
  MANA: (a) => (pct(a) === null ? null : `${plus(Number(a))} к запасу маны`),
  MANA_CURSE: (a) => (pct(a) === null ? null : `−${a} к запасу маны`),
  DUR: (a) => (pct(a) === null ? null : `прочность: ${a}`),
  DUR_CURSE: (a) => (pct(a) === null ? null : `прочность: ${a}`),
  SETDUR: (a) => (pct(a) === null ? null : `прочность: ${a}`),
  INDESTRUCTIBLE: () => 'неразрушимый',
  LIGHT: (a) => (pct(a) === null ? null : `освещает на ${a}`),
  LIGHT_CURSE: (a) => (pct(a) === null ? null : `свет: −${a}`),
  MULT_ARROWS: () => 'стреляет несколькими стрелами',
  FIRE_ARROWS: (a, b) => (pct(a) === null ? null : `огненные стрелы: ${a}${b ? `–${b}` : ''} урона`),
  LIGHT_ARROWS: (a, b) => (pct(a) === null ? null : `стрелы молний: ${a}${b ? `–${b}` : ''} урона`),
  THORNS: (a) => (pct(a) === null ? null : `шипы: ${a}% урона обратно атакующему`),
  FIREBALL: () => 'стреляет огненными шарами',
  ABSHALFTRAP: () => 'половина урона от ловушек',
  KNOCKBACK: () => 'отбрасывает цель',
  STEALMANA: (a) => (pct(a) === null ? null : `крадёт ${a}% маны`),
  STEALLIFE: (a) => (pct(a) === null ? null : `крадёт ${a}% жизни`),
  RNDSTEALLIFE: () => 'случайное похищение жизни',
  TARGAC: () => 'пробивает броню цели',
  FASTATTACK: (a) => `скорость атаки: ${tierName(a)}`,
  FASTRECOVER: (a) => `восстановление после удара: ${tierName(a)}`,
  FASTBLOCK: () => 'быстрый блок',
  DAMMOD: (a) => (pct(a) === null ? null : `${plus(Number(a))} к урону`),
  RNDARROWVEL: () => 'стрелы летят с разной скоростью',
  SETDAM: (a, b) => (pct(a) === null ? null : `урон: ${a}${b ? `–${b}` : ''}`),
  NOMINSTR: () => 'без требования силы',
  SPELL: (a) => (a ? `заклинание №${a} при использовании` : 'заклинание при использовании'),
  ONEHAND: () => 'одноручное',
  '3XDAMVDEM': () => '+200% урона против демонов',
  ALLRESZERO: () => 'все сопротивления равны 0',
  DRAINLIFE: () => 'постоянно теряет жизнь',
  ADDACLIFE: (a, b) => (pct(a) === null ? null : `урон молнией: ${a}${b ? `–${b}` : ''}`),
  ADDMANAAC: () => 'заряженные молнии при ударе',
  AC_CURSE: (a) => (pct(a) === null ? null : `−${a} к классу брони`),
  DEVASTATION: () => 'иногда тройной урон',
  DECAY: (a) => (pct(a) === null ? null : `урон убывает: ${a}%`),
  PERIL: () => 'двойной урон монстрам, обычный — вам',
  JESTERS: () => 'случайный урон 0–600%',
  CRYSTALLINE: (a) => (pct(a) === null ? null : `низкая прочность, ${plus(Number(a))}% к урону`),
  DOPPELGANGER: (a, b) => `к попаданию ${plus(Number(a || 0))}%, к урону ${plus(Number(b || 0))}%`,
  ACDEMON: () => 'доп. броня против демонов',
  ACUNDEAD: () => 'доп. броня против нежити',
  MANATOLIFE: () => '50% маны переходит в жизнь',
  LIFETOMANA: () => '50% жизни переходит в ману',
  SPLLVLADD: (a) => (pct(a) === null ? null : `${plus(Number(a))} к уровню заклинаний`),
  CHARGES: (a) => (a ? `заряды: ${a}` : 'заряды заклинания'),
  GETHIT: () => 'особый эффект при получении удара',
  GETHIT_CURSE: () => 'особый эффект при получении удара',
  NOMANA: () => 'не расходует ману',
  LASTDIABLO: () => 'эффект последнего Диабло',
};

export function describe(power: string, v1: string, v2: string): string | null {
  const fn = DESCRIBE[power];
  if (fn) return fn(v1.trim(), v2.trim());
  return null;
}

/** Короткие имена эффектов для выпадающего списка. */
export const POWER_NAME: Record<string, string> = {
  TOHIT: '+% попасть',
  TOHIT_CURSE: '−% попасть',
  DAMP: '+% урона',
  DAMP_CURSE: '−% урона',
  TOHIT_DAMP: '+% попасть/урон',
  TOHIT_DAMP_CURSE: '−% попасть/урон',
  ACP: '+% брони',
  ACP_CURSE: '−% брони',
  SETAC: 'броня (задать)',
  AC_CURSE: '−броня',
  FIRERES: '+% сопр. огню',
  LIGHTRES: '+% сопр. молнии',
  MAGICRES: '+% сопр. магии',
  ALLRES: '+% всем сопр.',
  ALLRESZERO: 'сопр. = 0',
  SPLLVLADD: '+ур. заклинаний',
  CHARGES: 'заряды',
  FIREDAM: 'урон огнём',
  LIGHTDAM: 'урон молнией',
  STR: '+сила',
  STR_CURSE: '−сила',
  MAG: '+магия',
  MAG_CURSE: '−магия',
  DEX: '+ловкость',
  DEX_CURSE: '−ловкость',
  VIT: '+живучесть',
  VIT_CURSE: '−живучесть',
  ATTRIBS: '+все статы',
  ATTRIBS_CURSE: '−все статы',
  GETHIT: 'эффект при ударе',
  GETHIT_CURSE: 'эффект при ударе (−)',
  LIFE: '+жизнь',
  LIFE_CURSE: '−жизнь',
  MANA: '+мана',
  MANA_CURSE: '−мана',
  DUR: 'прочность',
  DUR_CURSE: '−прочность',
  SETDUR: 'прочность (задать)',
  INDESTRUCTIBLE: 'неразрушимый',
  LIGHT: 'свет',
  LIGHT_CURSE: '−свет',
  MULT_ARROWS: 'несколько стрел',
  FIRE_ARROWS: 'огненные стрелы',
  LIGHT_ARROWS: 'стрелы молний',
  THORNS: 'шипы',
  NOMANA: 'без маны',
  FIREBALL: 'огненные шары',
  ABSHALFTRAP: 'полуурон ловушек',
  KNOCKBACK: 'отбрасывание',
  STEALMANA: 'кража маны',
  STEALLIFE: 'кража жизни',
  RNDSTEALLIFE: 'случайная кража жизни',
  TARGAC: 'пробитие брони',
  FASTATTACK: 'быстрая атака',
  FASTRECOVER: 'быстрое восстановление',
  FASTBLOCK: 'быстрый блок',
  DAMMOD: '+урон',
  RNDARROWVEL: 'разная скорость стрел',
  SETDAM: 'урон (задать)',
  NOMINSTR: 'без требования силы',
  SPELL: 'заклинание',
  ONEHAND: 'одноручное',
  '3XDAMVDEM': '×3 урон демонам',
  DRAINLIFE: 'теряет жизнь',
  ADDACLIFE: 'молния при ударе',
  ADDMANAAC: 'молнии при ударе',
  LASTDIABLO: 'эффект Диабло',
  DEVASTATION: 'тройной урон',
  DECAY: 'убывающий урон',
  PERIL: 'двойной урон монстрам',
  JESTERS: 'случайный урон',
  CRYSTALLINE: 'кристаллическая',
  DOPPELGANGER: 'двойник',
  ACDEMON: 'броня vs демоны',
  ACUNDEAD: 'броня vs нежить',
  MANATOLIFE: 'мана→жизнь',
  LIFETOMANA: 'жизнь→мана',
};

/** Эффекты, где оба значения — диапазон. */
export const RANGE_POWERS = new Set([
  'SETDAM',
  'SETDUR',
  'ADDACLIFE',
  'FIRE_ARROWS',
  'LIGHT_ARROWS',
  'RNDSTEALLIFE',
  'FIREDAM',
  'LIGHTDAM',
]);

export function powerLabel(power: string): string {
  const short = POWER_NAME[power];
  return short ? `${power} — ${short}` : power;
}

/** Короткий бейдж для списка: STR +5, SETDAM 40–80, MULT_ARROWS. */
export function shortEffect(power: string, v1: string, v2: string): string {
  if (v1 && v2) return `${power} ${v1}–${v2}`;
  if (v1) return `${power} ${v1}`;
  return power;
}
