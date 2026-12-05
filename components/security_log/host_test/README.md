# security_log host suite

Covers the PURE half only (`security_log_core.c`): no queue, no task, no
filesystem.

- the stored record against 96 bytes made apart from this code (Python's
  `struct` and `binascii.crc_hqx(data, 0xFFFF)`), both ways;
- what is not a record: one changed bit at any of the 96 positions, a
  block of zeros, a block of 0xFF, event 0 or count 0 under a valid CRC;
  an event number this build does not know is kept and named `unknown`;
- the texts: an IPv6 address written out in full fits, what is longer is
  cut to its field with the NUL kept, a byte below 0x20 or
  above 0x7E becomes `?`, no peer and no detail, a field that is full to
  its last byte in the file;
- the three classes and the stored numbers (a renumbering would misread
  every file in the field): 1 to 31 access, 32 to 63 change, from 64 data;
  the five events of 2026-12-05 (45 `data_deleted`, 46 `card_format` and
  47 `ble_pairing` are changes, 64 `data_read` and 65 `data_expired` are
  data);
- the ring: 128 records, the oldest leave, the order stays;
- the fold of a repeat: the count and the span, the first one's number and
  time kept, the window counted from the LAST occurrence, one second past
  it, another peer / way / detail / event / start, only the last record
  takes a repeat, a clock that went backwards; the count ends at 65535 and
  the span at 65535 s (the next repeat is a record of its own);
- a start fact (developer mode is on, said at every start): one record
  that counts the starts whatever their numbers and the time between,
  a record again after another change, and an event that happened does
  not fold across two starts;
- a file image out and in, one record scribbled on, a file cut inside its
  last record, a file shorter than a record, a file of something else, a
  file with more records than the ring holds (the newest stay);
- the next sequence number (empty, every ring, one ring, the newest in the
  third ring, the counter's end), the start's number (1 for an empty log,
  one more than the NEWEST record's and not than the highest, also when
  the newest is in the third ring, 1 again after 65535, never 0) and the
  merge for a reader (newest first over three rings, a reader with less
  room, one ring, every ring full, no rings and more rings than there are
  classes: nothing) (`test_reader.c`);
- 10,000 wrong passwords from changing peers leave the change ring as it
  was, and 10,000 reads of the logged values that never fold, with the
  logger making room between them, leave the access ring and the change
  ring as they were: the record of a log file that somebody removed and
  the one of a format are changes and are still there; 300 reads two
  seconds apart are one record with the count 300;
- when a class's file is due (`sl_write_within_ms()`): a change at once (a
  removed log file and a format among them), a new access record within
  5 s and a raised count within 60 s, a new data record within 5 s and a
  raised count within ten minutes, which is never a write in each of ten
  minutes running;
- every event's word is its own, the ways, the classes;
- the time of a record filed before the clock was known
  (`sl_ring_set_times()`, `test_more.c`): the records of this start get the
  clock's reading less the seconds since they were filed, and nothing else
  of them moves; a second look changes nothing; a record of another start,
  a record that has its time and a record "after" the moment the clock is
  read stay as they are; a clock that reads less than the start is long
  gives no time; the time is in the stored record under a CRC that holds,
  and a repeat still folds into the record.

Three files (`test_main.c` reached the 700 lines a file may have on
2026-12-04 and again on 2026-12-05): `test_main.c`, `test_more.c` (the
classes, the names, the times) and `test_reader.c` (the next number, the
start's number, the merge, the floods, when a file is due).

Run: `.\test.ps1 host security_log` (on the bench Pi, the `linux` target).
Expected: `21 Tests 0 Failures 0 Ignored`.

The device half (the queue, the writer task, the three files, the route and
the console command) is the bench's subject: `.\test.ps1 seclog`.
