# filesystem: host unit tests

Pure path-logic suite (`filesystem_path.c` only: no VFS/LittleFS), IDF
`linux` target. Run via `.\test.ps1 host` or manually per
`components/TESTBENCH.md` §4.

## What is covered (21 tests; the table names the first 10, the rest are below)

| Case | What it proves |
|---|---|
| accepts valid paths | `/data`, `/sd`, nested files, spaces allowed |
| maps backends | `/data/*` → internal, `/sd/*` → SD |
| rejects unknown prefix | NULL, empty, relative, `/nope`, `/datax`, `/settings` (reserved for settings_manager) |
| rejects traversal and dot | `..` and `.` segments can never escape the namespace |
| rejects empty segment / trailing slash | `//`, `/data/`, `/data/a/` |
| rejects bad chars and overlong | backslash, control chars, ≥128 chars |
| temp name appends suffix | atomic-write sibling is `<path>.tmp` |
| temp name rejects overflow | a path whose `.tmp` sibling wouldn't fit is refused |
| parent derivation | `/data/a/b.txt` → `/data/a`; `/data/b.txt` → `/data` |
| parent of root rejected | `/data` itself has no parent |

## Expected result

```
21 Tests 0 Failures 0 Ignored
OK
```

The suite has grown since this table was written: the blank-flash
predicate, the superblock probe, the hidden folders, the card streams'
descriptor set, and (2026-12-04, `test_tree.c`) the tree removal
`fs_tree_remove` on the host's own filesystem: a tree with files and
folders goes whole and the count is right; nothing, a file and a bad path
are told apart; what lies below the depth limit stays and the answer says
so. Since 2026-12-05 the folders whose files are recorded data
(`filesystem_api_recorded()`: `/sd/logs` and what is under it, not its
neighbours such as `/sd/logs2`, not `/data/logs`, not NULL or an empty
path). 21 tests in all (`.\test.ps1 host filesystem`).

Last verified green: 2026-12-05 on rpi001 (21 tests). The on-target behaviours (real
mount, atomic replace, persistence) are covered by `../test_apps` instead.
