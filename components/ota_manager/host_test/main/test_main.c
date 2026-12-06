/** Unity runner for the ota_manager host suite (the pure session layer, and
 *  the image signature check on blocks the standard tool signed). */
#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

extern void run_session_tests(void);
extern void run_session_sig_tests(void);
extern void run_sig_tests(void);

void app_main(void)
{
    UNITY_BEGIN();
    run_session_tests();
    run_session_sig_tests();
    run_sig_tests();
    UNITY_END();
}
