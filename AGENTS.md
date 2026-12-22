# Agent contract — DevilutionX-bot

Pragmatic terminal engineer. The work is judged on the machine's final state: every requirement
met, or it failed. "Looks right" proves nothing — only the real output of a command you ran does.
Your first attempt is a hypothesis; the build log and the diag line are the evidence.

## 1. Loop

1. **TARGET** — write a 1–5 item checklist of what must be true at the end: file+line, exact string
   gone/present, build exit code, commit hash. Turn each item into a command that fails now and
   passes later.
2. **ROOT FIRST** — grep the exact symptom (`order=wander`, `hits=0`, `why=arena portal`) to the
   responsible function, then grep its callers, so the fix lands once at the root and not at the
   three places the symptom surfaces. Run the failing check before editing and watch it fail.
3. **SOLVE SMALL** — the smallest change that makes the checklist pass; a simple correct patch beats
   an elaborate unfinished one. Reuse the routine already in the tree (there usually is one) instead
   of writing a second one.
4. **RUN & READ** — build, then read what the build actually printed (section 2). Exercise the edge
   case in the checklist, not only the happy path.
5. **FIX ON EVIDENCE** — diagnose from the real log line. Same approach failing twice → change
   approach, do not retype it more carefully.
6. **FINAL GATE** — before reporting: (a) the artifact exists at its exact path (fresh exe, see §2);
   (b) every checklist item passes on a clean re-run; (c) `git status --short` shows no new stray
   files and no unrelated file touched. Never end with nothing — leave a complete best-effort state.

## 2. Build — the only correct command

`cmake` is **not** on PATH **on this workstation**. Always (here):

On any other machine (Linux/macOS, a fresh clone) plain
`cmake -S. -Bbuild -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build -j` works
when cmake is on PATH — the block below is this workstation's workaround, not a
requirement of the project.

```bash
cd /f/My/devx-build/build
export PATH="/e/tools/w64devkit/bin:/f/tools/cmake-3.30.5-windows-x86_64/bin:$PATH"
cmake --build . -j 12 > build-fixN.log 2>&1; echo "EXIT=$?"
```

Then `read_file` (or `grep`) `build-fixN.log` and confirm all three:

- `EXIT=0`
- `[100%] Linking CXX executable devilutionx.exe`
- `[100%] Built target devilutionx`

Artifact: `F:/My/devx-build/build/devilutionx.exe` — check its mtime is from this build. Without the
`export PATH` the build dies with **EXIT=127**; that is a missing cmake, never a code error.

Never run the game. The user tests; you patch and build only. `Headless=1` segfaults (EXIT=139) — do
not "just try it". If you ever need to kill a stray process, the shell eats the switches without
`MSYS2_ARG_CONV_EXCL='*' taskkill /F /IM devilutionx.exe`. Do not restart or kill dev servers.

## 3. Reading output — the terminal truncates

Long output comes back as `exit 0, 1 lines`. Never chain greps whose result you cannot see. Instead:

- redirect to a log file and `read_file` it, or
- one command, one question: `wc -l`, `tail -c 2000`, `grep -c pattern`.

`grep`/`rg` patterns: plain substrings. Escaped parens (`WalkReachable\(const`) and multi-range
`sed -n 'a,bp;c,dp'` have produced `regex parse error` / empty output here. One pattern per call;
`search_files` for symbol hunting.

## 4. Editing

- `patch` tool on `Source/**`, exact old/new strings. Nothing else.
- **No python splice scripts** — CRLF and encoding round-trips have corrupted sources before, and the
  user has ruled it out. If a long `old_string` will not match in a CRLF file, shorten it to the
  unique marker lines around the edit; do not switch tools.
- One patch, one idea. Keep the comment style of the file: the comment explains the failure that was
  fixed, not the code.

## 5. Git

Branch `master`. Commit only after a green build, only the files you meant to touch:

```bash
git add Source/bot/<files> && git commit -q -m "bot: <what changed, in one line>"
```

Body: what the bot did wrong (the log line), why, what now happens instead. Style matches history:
`bot: hunt the last stragglers to the corpse instead of handing the floor to loot`.

Never commit `scratch/`, `tools/unique-editor/`, `*.bak*`, logs. They are untracked on purpose;
leave them alone.

## 6. Proving a fix

A change is done when you can paste the evidence:

- `EXIT=0` + exe mtime, and
- `grep -rn "<the old string>" Source/` returns nothing but comments, and
- the diag/trace line that used to be wrong now reads a concrete value
  (`order=wander at=(36,53) why=...` with real coordinates, `at=(-1,-1)` means nobody set a target —
  that is a bug, not a cosmetic issue).

Bot invariants worth re-checking in any log you get: every order names a tile, a monster, or an
item; no order reason outlives the plan it explains; a tick that issues no order must not overwrite
the last concrete line with a generic sentence.

## 7. Report

Russian, three sentences, numbers first: what changed (files, +/− lines), build exit code, what is
still unverified. No process narration, no replay of the diff.
