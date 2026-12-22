import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import catalogJson from './data/catalog.json';
import type { Catalog, UniqueRow } from './lib/types';
import { COL } from './lib/types';
import { downloadText, parseTsv, rowsFromCells, toTsv } from './lib/tsv';
import { groupIssues, issueCount, validateRows } from './lib/validate';
import { UniqueTable } from './components/UniqueTable';
import { Editor } from './components/Editor';
import { TooltipPreview } from './components/TooltipPreview';

const catalog = catalogJson as Catalog;
const STORAGE_KEY = 'devx-unique-editor-v1';
const FILE_NAME = 'unique_itemdat.tsv';

type Draft = { rows: UniqueRow[]; base: string[][] };

function loadDraft(): Draft | null {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return null;
    const parsed = JSON.parse(raw) as Draft;
    if (!Array.isArray(parsed.rows) || !Array.isArray(parsed.base)) return null;
    if (parsed.rows.length !== parsed.base.length) return null;
    return parsed;
  } catch {
    return null;
  }
}

export default function App() {
  const width = catalog.header.length;

  const [rows, setRows] = useState<UniqueRow[]>(() => {
    const draft = loadDraft();
    if (draft) return draft.rows;
    return catalog.uniques.map((cols, id) => ({ id, cols: [...cols] }));
  });
  const [base, setBase] = useState<string[][]>(() => {
    const draft = loadDraft();
    if (draft) return draft.base;
    return catalog.uniques.map((cols) => [...cols]);
  });
  const [selected, setSelected] = useState<number | null>(0);
  const [toast, setToast] = useState<string>('');
  const [helpOpen, setHelpOpen] = useState(false);
  const [restored, setRestored] = useState(() => loadDraft() !== null);
  const fileRef = useRef<HTMLInputElement>(null);

  const bases = useMemo(() => new Map(catalog.bases.map((b) => [b.code, b])), []);
  const powers = useMemo(() => new Set(catalog.powers), []);
  const issues = useMemo(() => validateRows(rows, bases, powers), [rows, bases, powers]);
  const issuesByRow = useMemo(() => groupIssues(issues), [issues]);
  const counts = useMemo(() => issueCount(issues), [issues]);

  const dirty = useMemo(() => {
    const set = new Set<number>();
    for (const row of rows) {
      const original = base[row.id];
      if (!original) set.add(row.id);
      else if (original.length !== row.cols.length) set.add(row.id);
      else if (original.some((v, i) => v !== row.cols[i])) set.add(row.id);
    }
    return set;
  }, [rows, base]);

  const current = rows.find((r) => r.id === selected) ?? null;

  useEffect(() => {
    if (dirty.size === 0) {
      localStorage.removeItem(STORAGE_KEY);
      return;
    }
    const timer = window.setTimeout(() => {
      try {
        localStorage.setItem(STORAGE_KEY, JSON.stringify({ rows, base }));
      } catch {
        /* переполнение localStorage — не критично */
      }
    }, 400);
    return () => window.clearTimeout(timer);
  }, [rows, base, dirty]);

  const flash = (text: string) => {
    setToast(text);
    window.setTimeout(() => setToast(''), 2600);
  };

  const updateRow = (id: number, cols: string[]) => {
    setRows((prev) => prev.map((row) => (row.id === id ? { ...row, cols } : row)));
  };

  const resetRow = (id: number) => {
    setRows((prev) =>
      prev.map((row) => {
        if (row.id !== id) return row;
        const original = base[id];
        return { ...row, cols: original ? [...original] : row.cols };
      }),
    );
    flash('Строка возвращена к исходному виду');
  };

  const resetAll = () => {
    if (!window.confirm('Отменить все несохранённые правки?')) return;
    setRows(base.map((cols, id) => ({ id, cols: [...cols] })));
    setSelected(0);
    setRestored(false);
    localStorage.removeItem(STORAGE_KEY);
    flash('Все правки отменены');
  };

  const addRow = () => {
    const id = rows.length;
    const cols = Array.from({ length: width }, () => '');
    cols[COL.NAME] = `New Unique ${id}`;
    cols[COL.BASE] = catalog.bases[0]?.code ?? '';
    cols[COL.LEVEL] = '1';
    cols[COL.VALUE] = '1000';
    setRows((prev) => [...prev, { id, cols }]);
    setSelected(id);
    flash('Добавлена строка в конец таблицы');
  };

  const openFile = async (file: File) => {
    const text = await file.text();
    const cells = parseTsv(text);
    if (cells.length < 2) {
      flash('В файле нет строк данных');
      return;
    }
    const header = cells[0];
    const parsed = rowsFromCells(cells.slice(1), header.length);
    setRows(parsed);
    setBase(parsed.map((r) => [...r.cols]));
    setSelected(0);
    setRestored(false);
    localStorage.removeItem(STORAGE_KEY);
    flash(`Загружено строк: ${parsed.length}`);
  };

  const writeFile = useCallback(async () => {
    const text = toTsv(rows, catalog.header);
    const picker = (window as unknown as { showSaveFilePicker?: (opts: unknown) => Promise<FileSystemFileHandle> }).showSaveFilePicker;
    if (picker) {
      try {
        const handle = await picker({
          suggestedName: FILE_NAME,
          types: [{ description: 'TSV таблица уников', accept: { 'text/tab-separated-values': ['.tsv'] } }],
        });
        const writable = await handle.createWritable();
        await writable.write(text);
        await writable.close();
        setBase(rows.map((r) => [...r.cols]));
        setRestored(false);
        localStorage.removeItem(STORAGE_KEY);
        flash(`Записано: ${handle.name} (${rows.length} строк)`);
        return;
      } catch (err) {
        if ((err as DOMException)?.name === 'AbortError') return;
      }
    }
    downloadText(FILE_NAME, text);
    flash('Файл скачан — положи его в assets/txtdata/items/');
  }, [rows]);

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') {
        e.preventDefault();
        void writeFile();
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [writeFile]);

  return (
    <div className="app">
      <header className="top">
        <div className="brand">
          <div className="brand-title">Уникальные предметы</div>
          <div className="brand-sub">
            {rows.length} строк · {width} колонок · {dirty.size} изменено
            {counts.errors > 0 ? <span className="brand-err"> · ошибок {counts.errors}</span> : null}
            {counts.warns > 0 ? <span className="brand-warn"> · замечаний {counts.warns}</span> : null}
          </div>
        </div>
        <div className="top-actions">
          <button className="btn" onClick={() => fileRef.current?.click()}>Открыть TSV</button>
          <button className="btn" onClick={() => downloadText(FILE_NAME, toTsv(rows, catalog.header))}>Скачать TSV</button>
          <button className="btn btn-primary" onClick={() => void writeFile()} title="Ctrl+S">
            Записать в файл
          </button>
          <button className="btn btn-danger" onClick={resetAll} disabled={dirty.size === 0}>Сбросить всё</button>
          <button className={`btn btn-icon ${helpOpen ? 'is-on' : ''}`} onClick={() => setHelpOpen((v) => !v)} title="Справка">
            ?
          </button>
        </div>
        <input
          ref={fileRef}
          type="file"
          accept=".tsv,text/tab-separated-values,text/plain"
          style={{ display: 'none' }}
          onChange={(e) => {
            const file = e.target.files?.[0];
            if (file) void openFile(file);
            e.target.value = '';
          }}
        />
      </header>

      {restored ? (
        <div className="banner">
          Восстановлены несохранённые правки из прошлой сессии ({dirty.size} строк).
          <button className="link" onClick={() => setRestored(false)}>Скрыть</button>
        </div>
      ) : null}

      {helpOpen ? (
        <div className="help">
          <p>
            Таблица <code>assets/txtdata/items/unique_itemdat.tsv</code>. Одна строка — один уник, номер строки (с нуля) —
            его индекс: имя перевода <code>UNIQUE_ITEM_&lt;индекс&gt;_NAME</code> в <code>Source/translation_dummy.cpp</code> и{' '}
            <code>Translations/*.po</code>.
          </p>
          <p>
            Первые пять колонок — имя, иконка, база, минимальный уровень, цена; дальше шесть блоков по три поля: эффект и два
            его значения. Пустые значения у эффекта-флага — норма. Новая строка в конце таблицы получает следующий индекс;
            вписывать его в игру нужно отдельной правкой <code>translation_dummy.cpp</code> и <code>ru.po</code>.
          </p>
          <p>
            «Записать в файл» открывает системный диалог сохранения (Chrome/Edge). Если браузер не умеет — файл скачается,
            его надо положить в таблицу вручную. Правки дублируются в localStorage, так что случайное закрытие вкладки их не
            потеряет.
          </p>
        </div>
      ) : null}

      <main className="layout">
        <section className="pane pane-list">
          <UniqueTable
            rows={rows}
            selected={selected}
            onSelect={setSelected}
            bases={bases}
            issuesByRow={issuesByRow}
            dirty={dirty}
          />
          <button className="add-row" onClick={addRow}>+ Добавить уник в конец таблицы</button>
        </section>

        <section className="pane pane-side">
          {current ? (
            <Editor
              row={current}
              base={bases.get(current.cols[COL.BASE]) ?? null}
              bases={catalog.bases}
              cursors={catalog.cursors}
              powers={catalog.powers}
              issues={issuesByRow.get(current.id) ?? []}
              dirty={dirty.has(current.id)}
              onChange={(cols) => updateRow(current.id, cols)}
              onReset={() => resetRow(current.id)}
            />
          ) : (
            <div className="editor-empty">Выбери предмет из списка</div>
          )}
          <TooltipPreview row={current} base={current ? bases.get(current.cols[COL.BASE]) ?? null : null} />
        </section>
      </main>

      <footer className="status">
        <span>{catalog.generatedFrom}</span>
        <span className="status-right">
          {issues.length === 0 ? 'проверка пройдена' : `${issues.length} замечани${issues.length === 1 ? 'е' : 'й'}`}
          {counts.errors > 0 ? ' · есть ошибки' : ''}
        </span>
      </footer>

      {toast ? <div className="toast">{toast}</div> : null}
    </div>
  );
}
