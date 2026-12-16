/**
 * @file test_imu_main.c
 * @brief On-target test app for imu_manager and the bus under it (i2c_bus)
 *        with an I2C line held low: from the start of a boot, and while
 *        the firmware runs; and with a chip on the bus cut off in the
 *        middle of a transfer, which a bus clear must free without a fault.
 *
 * One step per boot: a call that never returns cannot be cleaned up, so a
 * step ends with a restart whatever it found. The step and the failed
 * steps ride in RTC memory. `TEST DONE` is printed only when every check
 * of every step held; otherwise `TEST FAILED` takes its place.
 *
 * Nothing is wired for this: the app forces the pads itself. Before the
 * bus exists a pad is driven low and frozen (gpio_hold_en); afterwards a
 * pad's output is switched from the I2C controller to the GPIO register
 * and back. The chips on the bus see what a real short would show them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "soc/gpio_sig_map.h"

#include "dev_status_manager.h"
#include "filesystem.h"
#include "flash_jobs.h"
#include "i2c_bus.h"
#include "imu_manager.h"
#include "log_manager.h"
#include "settings_manager.h"

#include "test_imu.h"

#define SDA CONFIG_WICAN_I2C_SDA_GPIO
#define SCL CONFIG_WICAN_I2C_SCL_GPIO

#define IMU_ADDR         0x68
#define REG_APEX_CONFIG1 0x26 /* never 0 after imu_manager's setup       */
#define LED_ADDR         0x45 /* the LED controller (AW2023)             */
#define REG_LED_ID       0x00 /* reads 0x09: the first bit out is a 0    */

#define CALL_LIMIT_MS    4000  /* a call that takes longer has hung       */
#define START_BOUND_MS   2000  /* imu_manager_start() with a line held    */
#define LOST_WAIT_MS     6000  /* five failed polls take under 2 s        */
#define BACK_WAIT_MS     36000 /* a lost chip is asked once per 30 s      */
#define STACK_FLOOR      256   /* bytes a task's stack must keep free     */
#define CUT_HOLD_MS      60    /* longer than the bus's own look (40 ms)  */

enum
{
    STEP_RUNNING = 0, /* healthy start, then SDA goes low and comes back */
    STEP_SDA_START,   /* SDA low from before the bus exists              */
    STEP_SCL_START,   /* SCL low from before the bus exists              */
    STEP_CUT,         /* a chip cut off in the middle of a read          */
    STEP_LIVE,        /* live data on (test_imu_live.c)                  */
    STEP_COUNT,
};

static const char *const STEP_NAMES[STEP_COUNT] =
{
    "line_low_while_running", "sda_low_at_start", "scl_low_at_start",
    "chip_cut_off_in_a_transfer", "live_data",
};

#define STATE_MAGIC 0x494D5531u

typedef struct
{
    uint32_t magic;
    uint32_t step;
    uint32_t fails; /* bit n = step n had a failed check */
} test_state_t;

static RTC_NOINIT_ATTR test_state_t s_state;
static bool s_step_ok = true;

void check(bool ok, const char *what)
{
    if (!ok)
    {
        s_step_ok = false;
        printf("CHECK FAILED: %s\n", what);
    }
}

uint32_t ms_since(int64_t t0_us)
{
    return (uint32_t)((esp_timer_get_time() - t0_us) / 1000);
}

/* ---- a call that may never return ------------------------------------------ */

typedef struct
{
    esp_err_t (*fn)(void);
    esp_err_t err;
    uint32_t ms;
    SemaphoreHandle_t done;
} call_t;

static void call_task(void *arg)
{
    call_t *c = arg;
    int64_t t0 = esp_timer_get_time();

    c->err = c->fn();
    c->ms = ms_since(t0);
    xSemaphoreGive(c->done);
    vTaskDelete(NULL);
}

/** Run @p fn in a task of its own and wait CALL_LIMIT_MS for it. False =
 *  it has not returned: the task stays where it hangs (and its record
 *  with it), the step goes on and ends with a restart. */
static bool call_bounded(esp_err_t (*fn)(void), esp_err_t *err, uint32_t *ms)
{
    call_t *c = calloc(1, sizeof(*c));

    c->fn = fn;
    c->err = ESP_FAIL;
    c->done = xSemaphoreCreateBinary();
    xTaskCreate(call_task, "call", 8192, c, 5, NULL);

    bool returned =
        xSemaphoreTake(c->done, pdMS_TO_TICKS(CALL_LIMIT_MS)) == pdTRUE;

    *err = c->err;
    *ms = c->ms;
    return returned;
}

static esp_err_t read_accel(void)
{
    float x = 0;
    float y = 0;
    float z = 0;

    return imu_manager_read_accel(&x, &y, &z);
}

/* ---- the fault code ---------------------------------------------------------- */

static bool fault_latched(char *detail, size_t cap)
{
    static dev_status_fault_t s_faults[DEV_STATUS_FAULT_MAX];
    int n = dev_status_manager_faults(s_faults, DEV_STATUS_FAULT_MAX);

    for (int i = 0; i < n; i++)
    {
        if (strcmp(s_faults[i].code, I2C_BUS_FAULT_STUCK) == 0)
        {
            snprintf(detail, cap, "%s", s_faults[i].detail);
            return true;
        }
    }

    detail[0] = '\0';
    return false;
}

/* ---- the pads ---------------------------------------------------------------- */

/** Before the bus exists: low, and frozen against whatever configures the
 *  pad afterwards (the I2C driver does). gpio_hold_dis() frees it. */
static void pad_hold_low(int pin)
{
    gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_level(pin, 0);
    gpio_hold_en(pin);
}

/** The bus exists: the GPIO register drives the pad (open drain). */
void pad_force(int pin, int level)
{
    gpio_set_level(pin, level);
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
}

/** Both pads released and back with the I2C controller (port 0). */
void pads_to_i2c(void)
{
    gpio_set_level(SDA, 1);
    gpio_set_level(SCL, 1);
    esp_rom_gpio_connect_out_signal(SDA, I2CEXT0_SDA_OUT_IDX, false, false);
    esp_rom_gpio_connect_out_signal(SCL, I2CEXT0_SCL_OUT_IDX, false, false);
}

/* ---- a read cut off in the middle, by hand ---------------------------------- */

static void bb_wait(void)
{
    esp_rom_delay_us(10);
}

/** One byte out, top bit first; true = acknowledged. Leaves SCL low. */
static bool bb_write(uint8_t byte)
{
    for (int bit = 7; bit >= 0; bit--)
    {
        gpio_set_level(SDA, (byte >> bit) & 1);
        bb_wait();
        gpio_set_level(SCL, 1);
        bb_wait();
        gpio_set_level(SCL, 0);
        bb_wait();
    }

    gpio_set_level(SDA, 1); /* released for the acknowledge bit */
    bb_wait();
    gpio_set_level(SCL, 1);
    bb_wait();

    bool ack = (gpio_get_level(SDA) == 0);

    gpio_set_level(SCL, 0);
    bb_wait();
    return ack;
}

/** START, the register number, a repeated START, the read address, and
 *  then nothing: the chip has put the first bit of its answer (a 0) on
 *  SDA and waits for clocks that never come, as after a reset in the
 *  middle of a read. Both pads go back to the controller, released. */
static bool cut_a_read(uint8_t addr, uint8_t reg)
{
    pad_force(SDA, 1);
    pad_force(SCL, 1);
    bb_wait();
    gpio_set_level(SDA, 0); /* START: SDA falls while SCL is high */
    bb_wait();
    gpio_set_level(SCL, 0);
    bb_wait();

    bool ack = bb_write((uint8_t)(addr << 1));

    ack = bb_write(reg) && ack;
    gpio_set_level(SDA, 1); /* the repeated START */
    bb_wait();
    gpio_set_level(SCL, 1);
    bb_wait();
    gpio_set_level(SDA, 0);
    bb_wait();
    gpio_set_level(SCL, 0);
    bb_wait();
    ack = bb_write((uint8_t)((addr << 1) | 1)) && ack;
    pads_to_i2c();
    return ack;
}

/* ---- the steps --------------------------------------------------------------- */

static void bring_up(void)
{
    /* the unit's own NVS (the fault codes live there): never erased here */
    esp_err_t err = nvs_flash_init();

    printf("NVS ok=%d\n", err == ESP_OK);
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(log_manager_init());
    ESP_ERROR_CHECK(flash_jobs_init());
    ESP_ERROR_CHECK(dev_status_manager_init());
    ESP_ERROR_CHECK(filesystem_init());
    ESP_ERROR_CHECK(settings_manager_init());
    ESP_ERROR_CHECK(i2c_bus_init());
    ESP_ERROR_CHECK(imu_manager_init());
    ESP_ERROR_CHECK(settings_manager_start()); /* the boot apply pass */
    ESP_ERROR_CHECK(log_manager_start());
    ESP_ERROR_CHECK(dev_status_manager_start());
    ESP_ERROR_CHECK(filesystem_start());
}

/** imu_manager_start() must come back, in time, with the wanted verdict. */
void imu_start(bool want_ok)
{
    esp_err_t err = ESP_FAIL;
    uint32_t ms = 0;
    bool returned = call_bounded(imu_manager_start, &err, &ms);

    printf("IMU START returned=%d ok=%d ms=%lu\n", returned,
           returned && err == ESP_OK, (unsigned long)ms);
    check(returned, "imu_manager_start() returns");

    if (returned)
    {
        check(ms <= START_BOUND_MS, "imu_manager_start() returns in time");
        check((err == ESP_OK) == want_ok,
              want_ok ? "imu_manager_start() succeeds"
                      : "imu_manager_start() reports the failure");
    }
}

/** i2c_bus_start() with its verdict checked; returns how long it took. */
uint32_t bus_start(esp_err_t want, uint8_t want_held, const char *line)
{
    char detail[48];
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = i2c_bus_start();
    uint32_t ms = ms_since(t0);
    uint8_t held = i2c_bus_lines_held();
    bool fault = fault_latched(detail, sizeof(detail));

    printf("BUS start=%s held=%u fault=%d detail=\"%s\" ms=%lu\n",
           esp_err_to_name(err), held, fault, detail, (unsigned long)ms);
    check(err == want, "i2c_bus_start() gives the expected verdict");
    check(held == want_held, "the held line is the expected one");
    check(fault == (want != ESP_OK), "the fault code is latched when a line "
          "is held, and only then");

    if (line != NULL)
    {
        check(strncmp(detail, line, strlen(line)) == 0,
              "the fault's detail names the line");
    }

    return ms;
}

static void step_running(void)
{
    char detail[48];
    imu_manager_regs_t regs = { 0 };

    (void)bus_start(ESP_OK, 0, NULL);
    imu_start(true);

    esp_err_t err = imu_manager_read_regs(&regs);
    uint8_t apex1 = regs.apex_config1;

    printf("RUN setup ok=%d apex_config1=0x%02x\n", err == ESP_OK, apex1);
    check(err == ESP_OK && apex1 != 0, "the chip is set up after the start");

    /* SDA goes low while the firmware runs: the poll task must notice,
       say so through the bus (the fault code), and stay alive */
    int64_t t0 = esp_timer_get_time();
    bool lost = false;

    pad_force(SDA, 0);

    while (!lost && ms_since(t0) < LOST_WAIT_MS)
    {
        vTaskDelay(pdMS_TO_TICKS(100));
        lost = fault_latched(detail, sizeof(detail));
    }

    printf("RUN held lost=%d detail=\"%s\" after_ms=%lu\n", lost, detail,
           (unsigned long)ms_since(t0));
    check(lost && strncmp(detail, "SDA low", 7) == 0,
          "the poll task reports the held line");

    uint32_t ms = 0;
    bool returned = call_bounded(read_accel, &err, &ms);

    printf("RUN held read returned=%d failed=%d ms=%lu\n", returned,
           returned && err != ESP_OK, (unsigned long)ms);
    check(returned && err != ESP_OK,
          "a read with the line held returns an error");
    pads_to_i2c();

    if (!lost || !returned)
    {
        printf("RUN back skipped\n");
        return;
    }

    /* the line is free again. The chip loses a part of its setup behind
       imu_manager's back, as after a dip of its supply: the poll task must
       find the chip again and set it up as at a start */
    i2c_master_dev_handle_t dev = NULL;
    const uint8_t drop[2] = { REG_APEX_CONFIG1, 0x00 };

    vTaskDelay(pdMS_TO_TICKS(100));
    err = i2c_bus_add_device(IMU_ADDR, 400000, &dev);

    if (err == ESP_OK)
    {
        err = i2c_master_transmit(dev, drop, sizeof(drop), 100);
    }

    if (err == ESP_OK)
    {
        err = imu_manager_read_regs(&regs);
    }

    printf("RUN setup dropped=%d apex_config1=0x%02x\n", err == ESP_OK,
           regs.apex_config1);
    check(err == ESP_OK && regs.apex_config1 == 0,
          "the chip answers again once the line is free");

    bool back = false;

    t0 = esp_timer_get_time();

    while (!back && ms_since(t0) < BACK_WAIT_MS)
    {
        vTaskDelay(pdMS_TO_TICKS(500));
        back = imu_manager_read_regs(&regs) == ESP_OK &&
               regs.apex_config1 == apex1;
    }

    printf("RUN back=%d apex_config1=0x%02x after_ms=%lu\n", back,
           regs.apex_config1, (unsigned long)ms_since(t0));
    check(back, "the poll task finds the chip again and sets it up");

    TaskHandle_t task = xTaskGetHandle("imu_detector");
    unsigned free_bytes =
        (task != NULL) ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0;

    printf("STACK imu_detector free=%u\n", free_bytes);
    check(free_bytes >= STACK_FLOOR, "the poll task's stack keeps its floor");
}

static void step_held_at_start(int pin, uint8_t mask, const char *line)
{
    (void)bus_start(ESP_FAIL, mask, line);
    imu_start(false);

    gpio_hold_dis(pin);
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t held = i2c_bus_lines_held();

    printf("BUS freed held=%u\n", held);
    check(held == 0, "the line is free once the pad is let go");
}

static void step_cut(void)
{
    /* the LED controller: it keeps SDA until it is clocked on (the IMU
       lets go by itself within 40 ms, seen 2026-12-14, so a read of the
       IMU cut here would not need the bus clear) */
    bool acked = cut_a_read(LED_ADDR, REG_LED_ID);

    vTaskDelay(pdMS_TO_TICKS(2));

    int sda = gpio_get_level(SDA);
    int scl = gpio_get_level(SCL);

    vTaskDelay(pdMS_TO_TICKS(CUT_HOLD_MS));

    int sda_later = gpio_get_level(SDA);

    printf("CUT acked=%d sda=%d scl=%d sda_later=%d\n", acked, sda, scl,
           sda_later);
    check(acked && sda == 0 && scl == 1 && sda_later == 0,
          "the chip holds SDA low in the middle of its byte, and keeps it");

    /* the bus clear frees the chip: no fault, and the IMU starts. A start
       that took its full look at the lines saw SDA held, so its ESP_OK
       came through the bus clear */
    uint32_t ms = bus_start(ESP_OK, 0, NULL);

    check(ms >= 35, "i2c_bus_start() saw the held line before it freed it");
    imu_start(true);

    esp_err_t err = read_accel();

    printf("RUN read ok=%d\n", err == ESP_OK);
    check(err == ESP_OK, "the chip answers after the bus clear");
}

void app_main(void)
{
    if (esp_reset_reason() != ESP_RST_SW || s_state.magic != STATE_MAGIC ||
        s_state.step >= STEP_COUNT)
    {
        s_state.magic = STATE_MAGIC;
        s_state.step = 0;
        s_state.fails = 0;
    }

    uint32_t step = s_state.step;

    /* nothing stays frozen from a step before this one */
    gpio_hold_dis(SDA);
    gpio_hold_dis(SCL);
    printf("IMU STEP %lu %s\n", (unsigned long)step, STEP_NAMES[step]);

    if (step == STEP_SDA_START)
    {
        pad_hold_low(SDA);
    }
    else if (step == STEP_SCL_START)
    {
        pad_hold_low(SCL);
    }

    bring_up();

    if (step == STEP_RUNNING)
    {
        /* the code is this test's for the length of the run */
        (void)dev_status_manager_fault_clear(I2C_BUS_FAULT_STUCK);
        step_running();
    }
    else if (step == STEP_SDA_START)
    {
        step_held_at_start(SDA, I2C_BUS_LINE_SDA, "SDA low");
    }
    else if (step == STEP_SCL_START)
    {
        step_held_at_start(SCL, I2C_BUS_LINE_SCL, "SCL low");
    }
    else if (step == STEP_CUT)
    {
        step_cut();
    }
    else
    {
        step_live();
    }

    /* leave the unit as found: no pad frozen, no fault code of this test */
    gpio_hold_dis(SDA);
    gpio_hold_dis(SCL);
    (void)dev_status_manager_fault_clear(I2C_BUS_FAULT_STUCK);

    printf("IMU STEP %lu %s\n", (unsigned long)step,
           s_step_ok ? "passed" : "FAILED");

    if (!s_step_ok)
    {
        s_state.fails |= 1u << step;
    }

    if (step + 1 < STEP_COUNT)
    {
        s_state.step = step + 1;
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    }

    uint32_t fails = s_state.fails;

    s_state.magic = 0;

    if (fails == 0)
    {
        printf("TEST DONE\n");
    }
    else
    {
        printf("TEST FAILED: steps 0x%lx (the CHECK FAILED lines name "
               "the checks)\n", (unsigned long)fails);
    }
}
