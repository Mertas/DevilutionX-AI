// Собирает src/data/catalog.json из игровых таблиц репозитория DevilutionX.
// Запуск: npm run gen   (из tools/unique-editor)
import { readFileSync, writeFileSync, mkdirSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const root = resolve(here, '../../..');
const itemsPath = resolve(root, 'assets/txtdata/items/itemdat.tsv');
const uniquePath = resolve(root, 'assets/txtdata/items/unique_itemdat.tsv');
const srcPath = resolve(root, 'Source/itemdat.cpp');
const outPath = resolve(here, '../src/data/catalog.json');

const read = (p) => readFileSync(p, 'utf8').replace(/^\uFEFF/, '');

function parseTsv(text) {
  const lines = text.split(/\r?\n/).filter((l) => l.length > 0);
  return lines.map((l) => l.split('\t'));
}

const itemRows = parseTsv(read(itemsPath));
const itemHeader = itemRows[0];
const col = (name) => itemHeader.indexOf(name);
const C = {
  id: col('id'),
  class: col('class'),
  equipType: col('equipType'),
  cursor: col('cursorGraphic'),
  itemType: col('itemType'),
  uniqueBase: col('uniqueBaseItem'),
  name: col('name'),
  durability: col('durability'),
  minDamage: col('minDamage'),
  maxDamage: col('maxDamage'),
  minArmor: col('minArmor'),
  maxArmor: col('maxArmor'),
  minStrength: col('minStrength'),
  minMagic: col('minMagic'),
  minDexterity: col('minDexterity'),
};

const num = (v) => {
  const n = Number(v);
  return Number.isFinite(n) ? n : 0;
};

const bases = [];
const cursors = new Set();
for (const row of itemRows.slice(1)) {
  const code = row[C.uniqueBase];
  if (!code || code === 'NONE') continue;
  bases.push({
    code,
    id: row[C.id] || '',
    name: row[C.name] || code,
    class: row[C.class] || '',
    equipType: row[C.equipType] || '',
    itemType: row[C.itemType] || '',
    cursor: row[C.cursor] || '',
    durability: num(row[C.durability]),
    damage: [num(row[C.minDamage]), num(row[C.maxDamage])],
    armor: [num(row[C.minArmor]), num(row[C.maxArmor])],
    req: { str: num(row[C.minStrength]), mag: num(row[C.minMagic]), dex: num(row[C.minDexterity]) },
  });
}
for (const row of itemRows.slice(1)) {
  const g = row[C.cursor];
  if (g) cursors.add(g);
}
const seen = new Set();
const uniqueBases = bases.filter((b) => (seen.has(b.code) ? false : (seen.add(b.code), true)));
uniqueBases.sort((a, b) => a.name.localeCompare(b.name, 'en'));

const uniqueRows = parseTsv(read(uniquePath));
const uniqueHeader = uniqueRows[0];
const uniques = uniqueRows.slice(1).map((r) => {
  const cells = r.slice(0, uniqueHeader.length);
  while (cells.length < uniqueHeader.length) cells.push('');
  return cells;
});

const cpp = read(srcPath);
const powers = [];
for (const m of cpp.matchAll(/if \(value == "([A-Z0-9_]+)"\)\s*return (IPL_[A-Z0-9_]+);/g)) {
  if (!powers.includes(m[1])) powers.push(m[1]);
}

const catalog = {
  generatedFrom: 'assets/txtdata/items/{itemdat,unique_itemdat}.tsv + Source/itemdat.cpp',
  header: uniqueHeader,
  powers,
  cursors: [...cursors].sort(),
  bases: uniqueBases,
  uniques,
};

mkdirSync(dirname(outPath), { recursive: true });
writeFileSync(outPath, JSON.stringify(catalog, null, 1) + '\n', 'utf8');
console.log(
  `catalog: ${uniques.length} uniques, ${uniqueBases.length} bases, ${powers.length} powers, ${catalog.cursors.length} cursors, ${uniqueHeader.length} cols`,
);
