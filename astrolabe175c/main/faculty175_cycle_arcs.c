#include "faculty175_cycle_arcs.h"

#include <math.h>
#include <stdbool.h>
#include <time.h>

#include "astrolabe_time.h"
#include "faculty175_board.h"

#define TAU_F 6.28318530718f
#define SOLAR_CYCLE_SECONDS (365.2425 * 86400.0 * 11.0)
#define SOLAR_YEAR_SECONDS (365.2425 * 86400.0)

static uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return faculty175_display_rgb888(r, g, b);
}

static double wrap01(double value)
{
    value = fmod(value, 1.0);
    return value < 0.0 ? value + 1.0 : value;
}

static time_t cycle_epoch(uint32_t anim_ms)
{
    if (astrolabe_time_valid()) {
        return astrolabe_time_now();
    }
    return (time_t)(ASTROLABE_TIME_VALID_MIN_EPOCH + (time_t)(anim_ms / 1000u));
}

float faculty175_cycle_lunar_phase(uint32_t anim_ms)
{
    const time_t epoch = cycle_epoch(anim_ms);
    const double jd = (double)epoch / 86400.0 + 2440587.5;
    const double d = jd - 2451545.0;
    const double rad = 0.017453292519943295;
    const double mean_sun = wrap01((357.529 + 0.98560028 * d) / 360.0) * 360.0;
    const double mean_moon = wrap01((134.963 + 13.064993 * d) / 360.0) * 360.0;
    const double mean_elongation = wrap01((297.850 + 12.190749 * d) / 360.0) * 360.0;
    const double argument_latitude = wrap01((93.272 + 13.229350 * d) / 360.0) * 360.0;
    const double sun_lon = wrap01((280.466 + 0.98564736 * d +
                                   1.915 * sin(mean_sun * rad) +
                                   0.020 * sin(2.0 * mean_sun * rad)) / 360.0) * 360.0;
    const double moon_lon = wrap01((218.316 + 13.176396 * d +
                                    6.289 * sin(mean_moon * rad) +
                                    1.274 * sin((2.0 * mean_elongation - mean_moon) * rad) +
                                    0.658 * sin(2.0 * mean_elongation * rad) +
                                    0.214 * sin(2.0 * mean_moon * rad) -
                                    0.186 * sin(mean_sun * rad) -
                                    0.114 * sin(2.0 * argument_latitude * rad)) / 360.0) * 360.0;
    const double moon_lat = 5.128 * sin(argument_latitude * rad) +
                            0.280 * sin((mean_moon + argument_latitude) * rad) +
                            0.277 * sin((mean_moon - argument_latitude) * rad) +
                            0.173 * sin((2.0 * mean_elongation - argument_latitude) * rad);
    const double delta = (moon_lon - sun_lon) * rad;
    const double beta = moon_lat * rad;
    const double cos_elongation = fmax(-1.0, fmin(1.0, cos(beta) * cos(delta)));
    const double elongation = acos(cos_elongation) / 6.2831853071795864769;
    const double signed_delta = wrap01((moon_lon - sun_lon) / 360.0);
    return (float)(signed_delta <= 0.5 ? elongation : 1.0 - elongation);
}

/* Return the Sun direction in the Moon's apparent disk coordinates. Project
 * the local zenith into the Moon's tangent plane; this uses observer latitude
 * and sidereal direction to orient the terminator as it appears in the sky. */
void faculty175_cycle_lunar_sun_vector(uint32_t anim_ms,
                                        double observer_lat_deg,
                                        double observer_lon_deg,
                                        float *screen_x,
                                        float *screen_y,
                                        float *toward_observer)
{
    if (screen_x == NULL || screen_y == NULL || toward_observer == NULL) {
        return;
    }

    const double rad = 0.017453292519943295;
    const double jd = (double)cycle_epoch(anim_ms) / 86400.0 + 2440587.5;
    const double d = jd - 2451545.0;
    const double mean_sun = wrap01((357.529 + 0.98560028 * d) / 360.0) * 360.0;
    const double mean_moon = wrap01((134.963 + 13.064993 * d) / 360.0) * 360.0;
    const double mean_elongation = wrap01((297.850 + 12.190749 * d) / 360.0) * 360.0;
    const double argument_latitude = wrap01((93.272 + 13.229350 * d) / 360.0) * 360.0;
    const double sun_lon = wrap01((280.466 + 0.98564736 * d +
                                   1.915 * sin(mean_sun * rad) +
                                   0.020 * sin(2.0 * mean_sun * rad)) / 360.0) * 360.0;
    const double moon_lon = wrap01((218.316 + 13.176396 * d +
                                    6.289 * sin(mean_moon * rad) +
                                    1.274 * sin((2.0 * mean_elongation - mean_moon) * rad) +
                                    0.658 * sin(2.0 * mean_elongation * rad) +
                                    0.214 * sin(2.0 * mean_moon * rad) -
                                    0.186 * sin(mean_sun * rad) -
                                    0.114 * sin(2.0 * argument_latitude * rad)) / 360.0) * 360.0;
    const double moon_lat = 5.128 * sin(argument_latitude * rad) +
                            0.280 * sin((mean_moon + argument_latitude) * rad) +
                            0.277 * sin((mean_moon - argument_latitude) * rad) +
                            0.173 * sin((2.0 * mean_elongation - argument_latitude) * rad);

    const double obliquity = 23.439291 * rad;
    const double sun_lambda = sun_lon * rad;
    const double moon_lambda = moon_lon * rad;
    const double moon_beta = moon_lat * rad;
    const double sun_ra = atan2(cos(obliquity) * sin(sun_lambda), cos(sun_lambda));
    const double sun_dec = asin(sin(obliquity) * sin(sun_lambda));
    double moon_ra = atan2(cos(obliquity) * cos(moon_beta) * sin(moon_lambda) -
                           sin(obliquity) * sin(moon_beta),
                           cos(moon_beta) * cos(moon_lambda));
    double moon_dec = asin(sin(moon_beta) * cos(obliquity) +
                           cos(moon_beta) * sin(obliquity) * sin(moon_lambda));

    if (!isfinite(observer_lat_deg) || observer_lat_deg < -90.0 || observer_lat_deg > 90.0) {
        observer_lat_deg = 0.0;
    }
    if (!isfinite(observer_lon_deg) || observer_lon_deg < -180.0 || observer_lon_deg > 180.0) {
        observer_lon_deg = 0.0;
    }
    const double phi = atan(0.99664719 * tan(observer_lat_deg * rad));
    const double t = (jd - 2451545.0) / 36525.0;
    const double lst = (280.46061837 + 360.98564736629 * (jd - 2451545.0) +
                        0.000387933 * t * t - t * t * t / 38710000.0 +
                        observer_lon_deg) * rad;
    double hour_angle = atan2(sin(lst - moon_ra), cos(lst - moon_ra));

    /* Apply the Moon's horizontal parallax before measuring the bright-limb
     * orientation; the Sun's parallax is negligible at this scale. */
    const double horizontal_parallax = 0.9507 * rad;
    const double cos_dec = fmax(1e-6, cos(moon_dec));
    moon_ra -= horizontal_parallax * cos(phi) * sin(hour_angle) / cos_dec;
    moon_dec -= horizontal_parallax *
                (sin(phi) * cos(moon_dec) - cos(phi) * sin(moon_dec) * cos(hour_angle));

    const double moon[3] = {
        cos(moon_dec) * cos(moon_ra),
        cos(moon_dec) * sin(moon_ra),
        sin(moon_dec),
    };
    const double sun[3] = {
        cos(sun_dec) * cos(sun_ra),
        cos(sun_dec) * sin(sun_ra),
        sin(sun_dec),
    };
    const double zenith[3] = {
        cos(phi) * cos(lst),
        cos(phi) * sin(lst),
        sin(phi),
    };

    const double zenith_dot_moon = zenith[0] * moon[0] +
                                   zenith[1] * moon[1] +
                                   zenith[2] * moon[2];
    double up[3] = {
        zenith[0] - zenith_dot_moon * moon[0],
        zenith[1] - zenith_dot_moon * moon[1],
        zenith[2] - zenith_dot_moon * moon[2],
    };
    double up_len = sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (up_len < 1e-8) {
        const double north_dot_moon = moon[2];
        up[0] = -north_dot_moon * moon[0];
        up[1] = -north_dot_moon * moon[1];
        up[2] = 1.0 - north_dot_moon * moon[2];
        up_len = sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    }
    for (int i = 0; i < 3; ++i) {
        up[i] /= up_len;
    }

    /* Moon × up points to celestial west, the screen's right-hand direction. */
    double right[3] = {
        moon[1] * up[2] - moon[2] * up[1],
        moon[2] * up[0] - moon[0] * up[2],
        moon[0] * up[1] - moon[1] * up[0],
    };
    /* The renderer's positive observer component illuminates the visible
     * hemisphere at full Moon. `moon` points from Earth to Moon, so negate
     * the Sun/Moon dot product to convert into the renderer's coordinates. */
    const double toward = -(sun[0] * moon[0] + sun[1] * moon[1] + sun[2] * moon[2]);
    *screen_x = (float)(sun[0] * right[0] + sun[1] * right[1] + sun[2] * right[2]);
    *screen_y = (float)(-(sun[0] * up[0] + sun[1] * up[1] + sun[2] * up[2]));
    *toward_observer = (float)fmax(-1.0, fmin(1.0, toward));
}

float faculty175_cycle_solar_phase(uint32_t anim_ms)
{
    const time_t epoch = cycle_epoch(anim_ms);
    const double cycle25_minimum = 1577836800.0; /* 2020-01-01, near Solar Cycle 25 minimum */
    return (float)wrap01(((double)epoch - cycle25_minimum) / SOLAR_CYCLE_SECONDS);
}

float faculty175_cycle_solar_year_phase(uint32_t anim_ms)
{
    const time_t epoch = cycle_epoch(anim_ms);
    const double winter_solstice = 1703188800.0; /* 2023-12-21T15:27:00Z */
    return (float)wrap01(((double)epoch - winter_solstice) / SOLAR_YEAR_SECONDS);
}

const char *faculty175_cycle_lunar_label(float phase)
{
    if (phase < 0.0625f || phase >= 0.9375f) {
        return "NEW MOON";
    }
    if (phase < 0.1875f) {
        return "WAXING CRESCENT";
    }
    if (phase < 0.3125f) {
        return "FIRST QUARTER";
    }
    if (phase < 0.4375f) {
        return "WAXING GIBBOUS";
    }
    if (phase < 0.5625f) {
        return "FULL MOON";
    }
    if (phase < 0.6875f) {
        return "WANING GIBBOUS";
    }
    if (phase < 0.8125f) {
        return "LAST QUARTER";
    }
    return "WANING CRESCENT";
}

static void draw_arc_segment(int cx,
                             int cy,
                             int radius,
                             float start_phase,
                             float end_phase,
                             uint16_t color,
                             int width)
{
    if (radius <= 0 || width <= 0) {
        return;
    }
    float span = end_phase - start_phase;
    if (span < 0.0f) {
        span = 0.0f;
    } else if (span > 1.0f) {
        span = 1.0f;
    }

    const int steps = (int)fmaxf(16.0f, (float)radius * TAU_F * span);
    for (int i = 0; i <= steps; ++i) {
        const float p = start_phase + span * ((float)i / (float)steps);
        const float a = p * TAU_F - 1.57079632679f;
        const int x = cx + (int)lrintf(cosf(a) * (float)radius);
        const int y = cy + (int)lrintf(sinf(a) * (float)radius);
        if (width <= 1) {
            faculty175_display_draw_pixel(x, y, color);
        } else {
            faculty175_display_fill_circle(x, y, width / 2, color);
        }
    }
}

static void draw_cycle_ticks(int cx, int cy, int radius, int divisions, uint16_t major, uint16_t minor)
{
    if (divisions <= 0) {
        return;
    }
    for (int i = 0; i < divisions; ++i) {
        const bool cardinal = i == 0 || (divisions == 12 && (i % 3) == 0);
        const float a = ((float)i / (float)divisions) * TAU_F - 1.57079632679f;
        const int inner = cardinal ? radius - 14 : radius - 8;
        const int outer = cardinal ? radius + 2 : radius - 1;
        const int x0 = cx + (int)lrintf(cosf(a) * (float)inner);
        const int y0 = cy + (int)lrintf(sinf(a) * (float)inner);
        const int x1 = cx + (int)lrintf(cosf(a) * (float)outer);
        const int y1 = cy + (int)lrintf(sinf(a) * (float)outer);
        faculty175_display_draw_line(x0, y0, x1, y1, cardinal ? major : minor);
    }
}

static void draw_cycle_arc(int cx,
                           int cy,
                           int radius,
                           float phase,
                           int divisions,
                           uint16_t guide,
                           uint16_t progress,
                           uint16_t marker)
{
    draw_arc_segment(cx, cy, radius, 0.0f, 1.0f, guide, 1);
    draw_arc_segment(cx, cy, radius, 0.0f, fmaxf(0.015f, phase), progress, 3);
    draw_cycle_ticks(cx, cy, radius, divisions, marker, guide);

    const float a = phase * TAU_F - 1.57079632679f;
    const int mx = cx + (int)lrintf(cosf(a) * (float)radius);
    const int my = cy + (int)lrintf(sinf(a) * (float)radius);
    faculty175_display_fill_circle(mx, my, 5, marker);
    faculty175_display_draw_circle(mx, my, 8, guide);
}

void faculty175_cycle_draw_lunar_arc(int cx, int cy, int radius, uint32_t anim_ms)
{
    const float phase = faculty175_cycle_lunar_phase(anim_ms);
    draw_cycle_arc(cx,
                   cy,
                   radius,
                   phase,
                   8,
                   rgb(48, 54, 70),
                   rgb(170, 188, 218),
                   rgb(238, 232, 212));
}

void faculty175_cycle_draw_solar_arc(int cx, int cy, int radius, uint32_t anim_ms)
{
    const float phase = faculty175_cycle_solar_phase(anim_ms);
    draw_cycle_arc(cx,
                   cy,
                   radius,
                   phase,
                   11,
                   rgb(72, 42, 18),
                   rgb(255, 154, 38),
                   rgb(255, 224, 128));
}

void faculty175_cycle_draw_solar_year_arc(int cx, int cy, int radius, uint32_t anim_ms)
{
    const float phase = faculty175_cycle_solar_year_phase(anim_ms);
    draw_cycle_arc(cx,
                   cy,
                   radius,
                   phase,
                   12,
                   rgb(46, 56, 36),
                   rgb(128, 218, 102),
                   rgb(255, 236, 154));

    const float summer = 0.5f * TAU_F - 1.57079632679f;
    const int x0 = cx + (int)lrintf(cosf(summer) * (float)(radius - 14));
    const int y0 = cy + (int)lrintf(sinf(summer) * (float)(radius - 14));
    const int x1 = cx + (int)lrintf(cosf(summer) * (float)(radius + 2));
    const int y1 = cy + (int)lrintf(sinf(summer) * (float)(radius + 2));
    const uint16_t summer_col = rgb(255, 176, 76);
    faculty175_display_draw_line(x0, y0, x1, y1, summer_col);
}
