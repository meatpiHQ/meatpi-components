/* Build options of the vendored SQLite. sqlite3.c is the amalgamation as
   sqlite.org ships it; it includes this file first through
   SQLITE_CUSTOM_INCLUDE (CMakeLists.txt). The whole story: PROVENANCE.md.

   The rule since 2026-12-03: SQLite's defaults, except where a line below
   says why not. The list this file held before (taken over with the port in
   2018) switched off about forty parts of SQLite with SQLITE_OMIT_ options.
   sqlite.org does not support those on the amalgamation ("may not work"),
   and one of them did not: with SQLITE_OMIT_TEMPDB, SQLite 3.54.1 looks a
   table name up in the temporary database first and then opens a cursor on
   a database that does not exist. Every existing log file took the unit
   down at the first statement (bench, 2026-12-03, the stage logdbfile).
   What is left of them is what sqlite.org itself recommends, three whole
   parts nothing here uses, and one that was measured. */

/* ---- the port (esp32.c) -------------------------------------------------- */
#define SQLITE_OS_OTHER                      1 /* the file layer is esp32.c */
#define SQLITE_THREADSAFE                    0 /* one task per connection (data_logger's writer) */
#define SQLITE_DEFAULT_LOCKING_MODE          1 /* exclusive: the port's file locks do nothing */
#define SQLITE_TEMP_STORE                    3 /* temporary data in memory, always: the port
                                                  is never asked for a temporary file */
#define SQLITE_SMALL_STACK                   1 /* the writer task's stack */
#define YYSTACKDEPTH                        20 /* the parser's first stack, on the task's stack;
                                                  it grows on the heap, up to the limit
                                                  data_logger sets */

/* ---- what the files on the card look like, and what a write costs --------
   Unchanged: files of units in the field stay readable, new files look the
   same, and data_logger/BENCHMARKS.md stays comparable. The page size of a
   new file is the port's sector size (4096) capped by the second line. */
#define SQLITE_DEFAULT_PAGE_SIZE           512
#define SQLITE_MAX_DEFAULT_PAGE_SIZE     32768
#define SQLITE_DEFAULT_CACHE_SIZE           -1
#define SQLITE_DEFAULT_PCACHE_INITSZ         8
#define SQLITE_SORTER_PMASZ                  4
#define SQLITE_DEFAULT_LOOKASIDE           0,0 /* none, as before (it was omitted) */
#define SQLITE_SECURE_DELETE                 1 /* on, as before: the old list wrote 0, and
                                                  SQLite only asks whether it is defined */
#define SQLITE_OMIT_QUICKBALANCE             1 /* as before, and measured (bench, 2026-12-03,
                                                  10000 frames into a new file on the card):
                                                  273 frames/s with this line, 148 without it.
                                                  With it a full last page is shared out with
                                                  its neighbour; without it the row goes on a
                                                  new page of its own (a file 5 % smaller).
                                                  Why that costs so much here is not explained;
                                                  the page cache of the third line is the
                                                  suspect. Measure again before removing it. */

/* ---- a database file on the card is not trusted --------------------------
   (data_logger/ROBUSTNESS.md "A database file that is not the logger's";
   sqlite.org/security.html). data_logger sets the same again on each
   connection, with the limits; these are the floor for a connection that
   forgets. */
#define SQLITE_TRUSTED_SCHEMA                0
#define SQLITE_DQS                           0
#define SQLITE_MAX_ATTACHED                  0
#define SQLITE_MAX_EXPR_DEPTH               20
#define SQLITE_LIKE_DOESNT_MATCH_BLOBS       1

/* ---- sqlite.org's recommended options (sqlite.org/compile.html) ---------- */
#define SQLITE_DEFAULT_MEMSTATUS             0
#define SQLITE_OMIT_AUTOINIT                 1 /* data_logger calls sqlite3_initialize() */
#define SQLITE_OMIT_DECLTYPE                 1
#define SQLITE_OMIT_DEPRECATED               1
#define SQLITE_OMIT_PROGRESS_CALLBACK        1
#define SQLITE_OMIT_SHARED_CACHE             1

/* ---- whole parts nothing here uses, each one less way in for a file ------ */
#define SQLITE_OMIT_LOAD_EXTENSION           1 /* no code is loaded at run time */
#define SQLITE_OMIT_WAL                      1 /* no write-ahead log: a file that asks for it
                                                  is "not a database" and is set aside */
#define SQLITE_OMIT_JSON                     1
