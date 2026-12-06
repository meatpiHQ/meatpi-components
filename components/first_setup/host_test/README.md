# first_setup: host unit tests

The component's pure file `first_setup_core.c` (no GPIO, no radio, no web
server, no settings), IDF `linux` target. Run via `.\test.ps1 host first_setup`.

## What is covered (13 tests)

### The button's two gestures (`fs_btn_step`), 6 tests

| Case | What it proves |
|---|---|
| left alone | a minute of an open button gives no event |
| a hold opens once | nothing before 5 s; the event at 5 s while the button is still down; no second event however long it stays down; the release that ends a hold is no press; the next hold counts again |
| a short press | the event comes at the release; 100 ms and 2000 ms are the shortest and the longest that count |
| a glitch and a long press are nothing | one sample low; 3 s; 4.95 s and let go |
| a bounce does not add up | 4 s down, one sample up, 4 s down is no hold |
| held for good does not wrap | the counter stops at its largest value and the hold stays "given" |

### The window's clock (`fs_window_left_s`), 4 tests

| Case | What it proves |
|---|---|
| three minutes without a request | 180 s at the opening, 1 s at 179, closed at 180 and for good |
| a request starts the three minutes again | `fs_window_request()` moves the idle clock, not the opening |
| ten minutes at most | a page that asks every 2 s keeps it open until the cap; near the end the cap is what is left; a request after the cap opens nothing |
| a clock that ran backwards closes it | "now" before the opening or before the last request reads as 0 s left |

### The two passwords, 2 tests

| Case | What it proves |
|---|---|
| the access point's password | 8 to 63 characters; printable ASCII only (no tab, line feed, DEL, nothing above 0x7E); the factory password is refused by name and a near miss is not; no factory password given leaves the other rules standing |
| the admin password | 8 to 64 bytes, any bytes; the factory password is refused here too; each reason names the password it is about ("admin", "access point"), because the page has two |

### Names, 1 test

`first_setup_phase_name()`: the six phases, and "off" for a value that is none.

## What is not covered here

The loop (`first_setup.c`), the two routes and the console command need the
device: the stage `factory` of the firmware's bench (`TESTING.md` there).
