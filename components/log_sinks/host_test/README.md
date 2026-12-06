# log_sinks host tests

Host-side (linux target) Unity tests for the pure parts: the core
(`log_sinks_core.c`: the drop-oldest record ring, the whole-record
batcher, the file-rotation planner) and the settings migration
(`log_sinks_migrate.c`, `test_migrate.c`: version 1 to 2, the
`tcp_allow_lan` of a tail that was in use). No lwip/FreeRTOS/VFS; cJSON
comes from the `espressif/cjson` managed component (`main/idf_component.yml`).

Run on the bench Pi via the repo harness:

    .\test.ps1 host log_sinks

or directly:

    idf.py --preview set-target linux && idf.py build
    ./build/log_sinks_host_test.elf

Expected result:

    18 Tests 0 Failures 0 Ignored
    OK

Last verified green: 2026-12-04 on rpi001.
