# car_gps host test

Unity tests on the pure core (`car_gps_core.c`): the `GPS_*` names and
their ranges, the position a `GPS_LAT` and `GPS_LON` pair makes, the
refusals (out of range, 0/0) and the fix with its ages; and the GMLAN
recipe (the expressions a GM vehicle profile reads OnStar's frames with)
evaluated by the real expression parser (`../expression_parser`, pure as
well) against landmarks and against the former C decoder.

Run on the bench Pi with the IDF linux target:

```
.\test.ps1 host car_gps
```

or by hand:

```
idf.py --preview set-target linux
idf.py build
./build/car_gps_host_test.elf
```

Expected output (the tail):

```
test_main.c:...:test_names:PASS
test_main.c:...:test_ranges:PASS
test_main.c:...:test_pair_makes_a_position:PASS
test_main.c:...:test_refused_values:PASS
test_main.c:...:test_fix_and_its_ages:PASS
test_main.c:...:test_gmlan_position_landmarks:PASS
test_main.c:...:test_gmlan_position_matches_the_reference:PASS
test_main.c:...:test_gmlan_elevation_heading:PASS
test_main.c:...:test_gmlan_recipe_checks:PASS

-----------------------
9 Tests 0 Failures 0 Ignored
OK
```
