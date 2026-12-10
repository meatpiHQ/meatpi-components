/**
 * @file test_main.c
 * @brief Host tests for car_gps' pure core (2026-12-02): the GPS_* names
 *        and their ranges, the position made from a GPS_LAT and GPS_LON
 *        pair, the fix and its ages; and the GMLAN recipe (the expressions
 *        a GM vehicle profile reads OnStar's frames with) evaluated by the
 *        real expression parser against a reference decoder. Positions
 *        are public landmarks, encoded by an independent script.
 *        Expected: 9 Tests 0 Failures.
 */
#include <math.h>
#include <string.h>

#include "unity.h"

#include "expression_parser.h"

#include "car_gps_private.h"

#define MAS (1.0 / 3600000.0) /* one milliarcsecond in degrees */

/* The GMLAN recipe (README.md "A GM car (GMLAN)"): the parameters of the
   filters on 0x102AA097 (GPS_Geographical_Position_LS) and 0x102AC097
   (GPS_Elevation_and_Heading_LS) on a GM car's single-wire bus. A flag
   the car sets pushes its value out of range. Decimal literals only: the
   grammar has no hex; no shift into bit 31 (signed overflow): a signed
   span, a mask, and the sign bit taken off by subtraction. */
#define EX_LAT "(([S0:S3] & 1073741823) - B0:5*1073741824)/3600000 + B0:6*1000"
#define EX_LON "(([S4:S7] & 2147483647) - B4:6*2147483648)/3600000 + B4:7*1000"
#define EX_HDG "((B0 & 15)*256 + B1)/10 + B5:7*1000"
#define EX_DOP "((B2 & 3)*256 + B3)/10 + B0:4*1000"
#define EX_SPD "B4 + B5:6*1000"
#define EX_ALT "([B5:B7] & 2097151)/100 - 1000 + B5:5*100000"

void setUp(void)
{
}

void tearDown(void)
{
}

static double eval(const char *ex, const uint8_t *d)
{
    double v = NAN;

    TEST_ASSERT_EQUAL(ESP_OK, expression_parser_eval(ex, d, 8, 12.0, &v));
    return v;
}

/* the reference: the decoder car_gps had until 2026-12-02 (position
   verified on a 2012 Volt on 2026-11-25), written with C's own integers */
static int32_t sign_extend(uint32_t raw, unsigned bits)
{
    uint32_t sign = 1u << (bits - 1);

    return (int32_t)((raw ^ sign) - sign);
}

static bool ref_position(const uint8_t *d, double *lat, double *lon)
{
    uint32_t la = ((uint32_t)(d[0] & 0x3F) << 24) | ((uint32_t)d[1] << 16) |
                  ((uint32_t)d[2] << 8) | d[3];
    uint32_t lo = ((uint32_t)(d[4] & 0x7F) << 24) | ((uint32_t)d[5] << 16) |
                  ((uint32_t)d[6] << 8) | d[7];

    *lat = sign_extend(la, 30) * MAS;
    *lon = sign_extend(lo, 31) * MAS;
    return (d[0] & 0x40) == 0 && (d[4] & 0x80) == 0 && *lat >= -90.0 &&
           *lat <= 90.0 && *lon >= -180.0 && *lon <= 180.0;
}

static void test_names(void)
{
    TEST_ASSERT_EQUAL(CAR_GPS_LAT, car_gps_kind("GPS_LAT"));
    TEST_ASSERT_EQUAL(CAR_GPS_LON, car_gps_kind("GPS_LON"));
    TEST_ASSERT_EQUAL(CAR_GPS_ALT, car_gps_kind("GPS_ALT"));
    TEST_ASSERT_EQUAL(CAR_GPS_SPEED, car_gps_kind("GPS_SPEED"));
    TEST_ASSERT_EQUAL(CAR_GPS_HEADING, car_gps_kind("GPS_HEADING"));
    TEST_ASSERT_EQUAL(CAR_GPS_HDOP, car_gps_kind("GPS_HDOP"));

    /* exact names only: case, prefixes, the published gps_* values */
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind("gps_lat"));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind("gps_latitude"));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind("GPS_LATITUDE"));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind("GPS_LA"));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind("GPS_"));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind("SOC"));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind(""));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind(NULL));
}

static void test_ranges(void)
{
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_LAT, -90.0));
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_LAT, 90.0));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_LAT, 90.000001));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_LON, -180.000001));
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_LON, 180.0));
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_ALT, -1000.0));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_ALT, 20000.5));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_SPEED, -1.0));
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_HEADING, 359.9));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_HEADING, 360.0));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_HDOP, 100.1));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_LAT, NAN));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_NONE, 1.0));
}

static void test_pair_makes_a_position(void)
{
    car_gps_state_t st;
    car_gps_stats_t stats;
    car_gps_fix_t fix;

    memset(&st, 0, sizeof(st));
    memset(&stats, 0, sizeof(stats));

    /* one alone makes nothing; its partner, either order, makes one */
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, 40.689247, 1000));
    car_gps_core_fix(&st, 1000, &fix);
    TEST_ASSERT_FALSE(fix.valid);
    TEST_ASSERT_TRUE(car_gps_core_value(&st, &stats, CAR_GPS_LON, -74.044502, 1001));
    car_gps_core_fix(&st, 1300, &fix);
    TEST_ASSERT_TRUE(fix.valid);
    TEST_ASSERT_EQUAL_DOUBLE(40.689247, fix.latitude);
    TEST_ASSERT_EQUAL_DOUBLE(-74.044502, fix.longitude);
    TEST_ASSERT_EQUAL_UINT32(299, fix.age_ms);

    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LON, 151.215297, 2000));
    TEST_ASSERT_TRUE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, -33.856784,
                                        2000 + CAR_GPS_PAIR_MS));
    car_gps_core_fix(&st, 2600, &fix);
    TEST_ASSERT_EQUAL_DOUBLE(-33.856784, fix.latitude);
    TEST_ASSERT_EQUAL_DOUBLE(151.215297, fix.longitude);

    /* each value makes one position: a lone repeat waits for a partner */
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, -33.9, 2700));
    TEST_ASSERT_EQUAL_UINT32(2, stats.positions);

    /* a partner later than the pairing time makes none: the old one
       waited too long, the new one waits now */
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LON, 151.3,
                                         2700 + CAR_GPS_PAIR_MS + 1));
    TEST_ASSERT_TRUE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, -33.95, 3300));
    car_gps_core_fix(&st, 3300, &fix);
    TEST_ASSERT_EQUAL_DOUBLE(-33.95, fix.latitude);
    TEST_ASSERT_EQUAL_DOUBLE(151.3, fix.longitude);
    TEST_ASSERT_EQUAL_UINT32(3, stats.positions);
    TEST_ASSERT_EQUAL_UINT32(0, stats.refused);
    TEST_ASSERT_EQUAL_UINT32(7, stats.values);
}

static void test_refused_values(void)
{
    car_gps_state_t st;
    car_gps_stats_t stats;
    car_gps_fix_t fix;

    memset(&st, 0, sizeof(st));
    memset(&stats, 0, sizeof(stats));
    (void)car_gps_core_value(&st, &stats, CAR_GPS_LAT, 51.477928, 1000);
    TEST_ASSERT_TRUE(car_gps_core_value(&st, &stats, CAR_GPS_LON, -0.001545, 1000));

    /* a flagged latitude (out of range) forgets the waiting longitude:
       the last position stands, counted once */
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LON, 2.0, 2000));
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, 1051.0, 2000));
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, 1.0, 2100));
    car_gps_core_fix(&st, 2100, &fix);
    TEST_ASSERT_EQUAL_DOUBLE(51.477928, fix.latitude);
    TEST_ASSERT_EQUAL_UINT32(1100, fix.age_ms);
    TEST_ASSERT_EQUAL_UINT32(1, stats.refused);

    /* 0/0 is no place: refused, the pair used up */
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LON, 0.0, 3000));
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, 0.0, 3000));
    TEST_ASSERT_EQUAL_UINT32(2, stats.refused);
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_LON, 0.0, 3100));
    TEST_ASSERT_EQUAL_UINT32(1, stats.positions);

    /* 0 in one of them is a place (the equator, the prime meridian) */
    TEST_ASSERT_TRUE(car_gps_core_value(&st, &stats, CAR_GPS_LAT, 51.48, 3200));
    car_gps_core_fix(&st, 3200, &fix);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, fix.longitude);

    /* an optional value out of range is refused, and drops the one before
       it: the car says it has none now */
    (void)car_gps_core_value(&st, &stats, CAR_GPS_HEADING, 90.0, 3250);
    car_gps_core_fix(&st, 3250, &fix);
    TEST_ASSERT_TRUE(fix.has_heading);
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_HEADING, 360.0, 3300));
    car_gps_core_fix(&st, 3300, &fix);
    TEST_ASSERT_FALSE(fix.has_heading);
    TEST_ASSERT_FALSE(car_gps_core_value(&st, &stats, CAR_GPS_NONE, 1.0, 3300));
    TEST_ASSERT_EQUAL_UINT32(3, stats.refused);
}

static void test_fix_and_its_ages(void)
{
    car_gps_state_t st;
    car_gps_stats_t stats;
    car_gps_fix_t fix;

    memset(&st, 0, sizeof(st));
    memset(&stats, 0, sizeof(stats));

    /* the optional values come with the fix, each while it is live */
    (void)car_gps_core_value(&st, &stats, CAR_GPS_HEADING, 271.3, 1000);
    (void)car_gps_core_value(&st, &stats, CAR_GPS_SPEED, 88.0, 1000);
    (void)car_gps_core_value(&st, &stats, CAR_GPS_ALT, -12.34, 1000);
    (void)car_gps_core_value(&st, &stats, CAR_GPS_HDOP, 1.2, 1000);
    car_gps_core_fix(&st, 1000, &fix);
    TEST_ASSERT_FALSE(fix.valid); /* no position: nothing */
    TEST_ASSERT_FALSE(fix.has_heading);

    (void)car_gps_core_value(&st, &stats, CAR_GPS_LAT, 40.689247, 50000);
    (void)car_gps_core_value(&st, &stats, CAR_GPS_LON, -74.044502, 50000);
    car_gps_core_fix(&st, 50000, &fix);
    TEST_ASSERT_TRUE(fix.valid && fix.has_heading && fix.has_speed &&
                     fix.has_altitude && fix.has_dop);
    TEST_ASSERT_EQUAL_DOUBLE(271.3, fix.heading_deg);
    TEST_ASSERT_EQUAL_DOUBLE(88.0, fix.speed_kmph);
    TEST_ASSERT_EQUAL_DOUBLE(-12.34, fix.altitude_m);
    TEST_ASSERT_EQUAL_DOUBLE(1.2, fix.dop);

    /* the heading and the rest age out on their own: the position stands */
    car_gps_core_fix(&st, 1000 + CAR_GPS_LIVE_MS, &fix);
    TEST_ASSERT_TRUE(fix.valid);
    TEST_ASSERT_FALSE(fix.has_heading || fix.has_speed || fix.has_altitude ||
                      fix.has_dop);

    /* the position itself ages out at the limit */
    car_gps_core_fix(&st, 50000 + CAR_GPS_LIVE_MS - 1, &fix);
    TEST_ASSERT_TRUE(fix.valid);
    car_gps_core_fix(&st, 50000 + CAR_GPS_LIVE_MS, &fix);
    TEST_ASSERT_FALSE(fix.valid);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, fix.latitude);
}

static void test_gmlan_position_landmarks(void)
{
    /* Statue of Liberty, Sydney Opera House, Greenwich (lon just west) */
    const uint8_t liberty[] = { 0x08, 0xBB, 0x20, 0x89, 0x70, 0x1C, 0x9D, 0x31 };
    const uint8_t opera[] = { 0x38, 0xBC, 0x30, 0xFA, 0x20, 0x72, 0x81, 0x1D };
    const uint8_t greenwich[] = { 0x0B, 0x0B, 0xC4, 0x5D, 0x7F, 0xFF, 0xEA, 0x46 };

    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 146481289 * MAS, eval(EX_LAT, liberty));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -266560207 * MAS, eval(EX_LON, liberty));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 40.689247, eval(EX_LAT, liberty));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -74.044502, eval(EX_LON, liberty));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -33.856784, eval(EX_LAT, opera));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 151.215297, eval(EX_LON, opera));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 51.477928, eval(EX_LAT, greenwich));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -0.001545, eval(EX_LON, greenwich));

    /* each invalid flag pushes its value out of range, the other stays */
    uint8_t d[8];

    memcpy(d, liberty, 8);
    d[0] |= 0x40;
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_LAT, eval(EX_LAT, d)));
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_LON, eval(EX_LON, d)));
    memcpy(d, liberty, 8);
    d[4] |= 0x80;
    TEST_ASSERT_TRUE(car_gps_in_range(CAR_GPS_LAT, eval(EX_LAT, d)));
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_LON, eval(EX_LON, d)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -74.044502, eval(EX_LON, d) - 1000.0);

    /* past the pole: out of range as the old decoder refused it */
    const uint8_t north[] = { 0x1F, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x01 };

    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_LAT, eval(EX_LAT, north)));
}

static void test_gmlan_position_matches_the_reference(void)
{
    /* every sign and flag corner of both fields, and a walk through the
       raw values: the expressions read what the C decoder read */
    static const uint32_t RAW[] = {
        0x00000000u, 0x00000001u, 0x1FFFFFFFu, 0x20000000u, 0x3FFFFFFFu,
        0x40000000u, 0x7FFFFFFFu, 0x80000000u, 0xBFFFFFFFu, 0xC0000001u,
        0xFFFFFFFFu, 0x08BB2089u, 0x38BC30FAu, 0x701C9D31u, 0x7FFFEA46u,
    };
    unsigned n = sizeof(RAW) / sizeof(RAW[0]);
    unsigned checked = 0;

    for (unsigned i = 0; i < n; i++)
    {
        for (unsigned j = 0; j < n; j++)
        {
            uint8_t d[8] = {
                (uint8_t)(RAW[i] >> 24), (uint8_t)(RAW[i] >> 16),
                (uint8_t)(RAW[i] >> 8), (uint8_t)RAW[i],
                (uint8_t)(RAW[j] >> 24), (uint8_t)(RAW[j] >> 16),
                (uint8_t)(RAW[j] >> 8), (uint8_t)RAW[j],
            };
            double rlat, rlon;
            bool ref_ok = ref_position(d, &rlat, &rlon);
            double lat = eval(EX_LAT, d);
            double lon = eval(EX_LON, d);
            bool ok = car_gps_in_range(CAR_GPS_LAT, lat) &&
                      car_gps_in_range(CAR_GPS_LON, lon);

            TEST_ASSERT_EQUAL(ref_ok, ok);

            if (ref_ok)
            {
                TEST_ASSERT_DOUBLE_WITHIN(1e-9, rlat, lat);
                TEST_ASSERT_DOUBLE_WITHIN(1e-9, rlon, lon);
                checked++;
            }
        }
    }

    TEST_ASSERT_TRUE(checked > 20);
}

static void test_gmlan_elevation_heading(void)
{
    /* heading 271.3, DOP 1.2, 88 km/h, 1325.47 m */
    const uint8_t a[] = { 0x0A, 0x99, 0x00, 0x0C, 0x58, 0x03, 0x8C, 0x63 };
    /* heading 5.0, DOP 0.9, standing, -12.34 m (below sea level) */
    const uint8_t b[] = { 0x00, 0x32, 0x00, 0x09, 0x00, 0x01, 0x81, 0xCE };

    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 271.3, eval(EX_HDG, a));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.2, eval(EX_DOP, a));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 88.0, eval(EX_SPD, a));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1325.47, eval(EX_ALT, a));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 5.0, eval(EX_HDG, b));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.9, eval(EX_DOP, b));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, eval(EX_SPD, b));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -12.34, eval(EX_ALT, b));

    /* each flag takes its own field out of range, and only that one */
    static const struct
    {
        int byte;
        uint8_t bit;
        car_gps_kind_t kind;
    } FLAGS[] = {
        { 5, 0x80, CAR_GPS_HEADING }, { 5, 0x40, CAR_GPS_SPEED },
        { 5, 0x20, CAR_GPS_ALT },     { 0, 0x10, CAR_GPS_HDOP },
    };
    const char *ex[CAR_GPS_KINDS] = {
        [CAR_GPS_HEADING] = EX_HDG, [CAR_GPS_SPEED] = EX_SPD,
        [CAR_GPS_ALT] = EX_ALT, [CAR_GPS_HDOP] = EX_DOP,
    };

    for (unsigned f = 0; f < 4; f++)
    {
        uint8_t d[8];

        memcpy(d, a, 8);
        d[FLAGS[f].byte] |= FLAGS[f].bit;

        for (unsigned k = 0; k < 4; k++)
        {
            car_gps_kind_t kind = FLAGS[k].kind;

            TEST_ASSERT_EQUAL(k != f, car_gps_in_range(kind, eval(ex[kind], d)));
        }
    }

    /* a heading of 360.0 or more is no heading */
    uint8_t d[8];

    memcpy(d, a, 8);
    d[0] = 0x0E;
    d[1] = 0x10; /* 3600 = 360.0 */
    TEST_ASSERT_FALSE(car_gps_in_range(CAR_GPS_HEADING, eval(EX_HDG, d)));
}

static void test_gmlan_recipe_checks(void)
{
    /* the save-time check takes each expression and finds its last byte */
    const char *ex[] = { EX_LAT, EX_LON, EX_HDG, EX_DOP, EX_SPD, EX_ALT };
    const size_t last[] = { 3, 7, 5, 3, 5, 7 };

    for (unsigned i = 0; i < 6; i++)
    {
        size_t max_byte = 0;
        char err[96] = "";

        TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
            expression_parser_check(ex[i], &max_byte, err, sizeof(err)), err);
        TEST_ASSERT_EQUAL(last[i], max_byte);
    }
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_names);
    RUN_TEST(test_ranges);
    RUN_TEST(test_pair_makes_a_position);
    RUN_TEST(test_refused_values);
    RUN_TEST(test_fix_and_its_ages);
    RUN_TEST(test_gmlan_position_landmarks);
    RUN_TEST(test_gmlan_position_matches_the_reference);
    RUN_TEST(test_gmlan_elevation_heading);
    RUN_TEST(test_gmlan_recipe_checks);
    UNITY_END();
}
