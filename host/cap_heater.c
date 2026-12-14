/*
 * cap_heater.c — switchable heater load (CAPS bit 5, projects/08_jtag_i2c)
 *
 *   heater [status]      level, trip latch and cause, limit, watchdog, activity
 *   heater LEVEL         run LEVEL groups (0 = off); refused while tripped
 *   heater clear         clear the trip latch (the level stays 0)
 *   heater wdog SEC      watchdog: 0 = off; otherwise the heater turns off after
 *                        SEC seconds without any register access
 *
 * The protection is in the FPGA (heater.sv): die temperature at or above the
 * limit, a stale temperature sensor, or the watchdog set the level to 0 and
 * latch the cause. This module only reports it. While a level is running,
 * keep accessing the card (for example `i2c sensors --watch 1`), or the
 * watchdog (30 s after configuration) turns the heater off.
 *
 * Profile keys: regs.heater_ctrl, regs.heater_status, regs.heater_limit,
 * regs.heater_wdog, regs.heater_sig.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tool.h"

#define H_CLEAR   0x100u

static double code_c(unsigned code)
{
    return (double)code * 693.0 / 1024.0 - 265.0;
}

static void cause_text(uint32_t s, char *buf, unsigned len)
{
    snprintf(buf, len, "%s%s%s", (s & 0x200u) ? "over-temperature " : "",
             (s & 0x400u) ? "stale-sensor " : "", (s & 0x800u) ? "watchdog " : "");
    if (!buf[0])
        snprintf(buf, len, "-");
}

static void print_status(void)
{
    uint32_t s = rd(reg("regs.heater_status")), lim = rd(reg("regs.heater_limit"));
    uint32_t wd = rd(reg("regs.heater_wdog"));
    uint32_t g1 = rd(reg("regs.heater_sig")), g2 = rd(reg("regs.heater_sig"));
    unsigned levels = lim >> 24, run = (s >> 4) & 0xFu;
    char c[64];
    cause_text(s, c, sizeof(c));
    printf("Heater:  level %u requested, %u running (of %u)\n", (unsigned)(s & 0xFu), run, levels);
    printf("Trip:    %s, cause %s; over the limit now %s; sensor %s\n",
           (s & 0x100u) ? "LATCHED" : "no", c, (s & 0x1000u) ? "yes" : "no",
           (s & 0x2000u) ? "valid" : "STALE");
    printf("Limit:   code %u = %.1f degC (TRIP_C %u)\n", (unsigned)(lim & 0x3FFu),
           code_c(lim & 0x3FFu), (unsigned)((lim >> 16) & 0xFFu));
    printf("Wdog:    %u s%s; %u s since the previous access\n", (unsigned)(wd & 0xFFFFu),
           (wd & 0xFFFFu) ? "" : " (off)", (unsigned)(s >> 16));
    /* SIG: 4 bits per group; running groups change between reads */
    unsigned changing = 0;
    for (unsigned g = 0; g < levels && g < 8; g++)
        changing += ((g1 ^ g2) >> (4 * g)) & 0xFu ? 1u : 0u;
    printf("SIG:     0x%08X then 0x%08X (%u of %u groups changing)\n", (unsigned)g1, (unsigned)g2,
           changing, levels);
    print_temp_line();
}

int heater_probe(void)
{
    uint32_t s = rd(reg("regs.heater_status")), lim = rd(reg("regs.heater_limit"));
    char c[64], trip[80];
    cause_text(s, c, sizeof(c));
    if (s & 0x100u)
        snprintf(trip, sizeof(trip), "LATCHED (%s)", c);
    else
        snprintf(trip, sizeof(trip), "no");
    int ok = (lim >> 24) != 0;
    printf("  HEATER    STATUS 0x%04X = 0x%08X  (level %u, running %u, trip %s, limit %.1f degC)  %s\n",
           (unsigned)reg("regs.heater_status"), (unsigned)s, (unsigned)(s & 0xFu),
           (unsigned)((s >> 4) & 0xFu), trip, code_c(lim & 0x3FFu), ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

const char *heater_csv_header(void)
{
    return (g_caps & CAP_HEATER) ? ",heater_level,heater_running,heater_tripped,heater_cause" : "";
}

void heater_csv_fields(char *buf, unsigned len)
{
    buf[0] = '\0';
    if (!(g_caps & CAP_HEATER))
        return;
    uint32_t s = rd(reg("regs.heater_status"));
    char c[64];
    cause_text(s, c, sizeof(c));
    snprintf(buf, len, ",%u,%u,%u,%s", (unsigned)(s & 0xFu), (unsigned)((s >> 4) & 0xFu),
             (unsigned)((s >> 8) & 1u), c);
}

static void heater_help(void)
{
    printf("heater commands (heater load, CAPS bit 5):\n"
           "  heater [status]   level, trip latch, limit, watchdog, activity\n"
           "  heater LEVEL      run LEVEL groups, 0 = off (refused while tripped)\n"
           "  heater clear      clear the trip latch (level stays 0)\n"
           "  heater wdog SEC   watchdog seconds, 0 = off (default 30 after configuration)\n"
           "Keep accessing the card while a level runs (e.g. 'i2c sensors --watch 1'),\n"
           "or the watchdog turns the heater off.\n");
}

int cmd_heater(int argc, char **argv)
{
    if (need_cap(CAP_HEATER, "heater") != 0)
        return 3;
    if (argc == 0 || (argc == 1 && !strcmp(argv[0], "status"))) {
        print_status();
        return 0;
    }
    if (!strcmp(argv[0], "help")) {
        heater_help();
        return 0;
    }
    if (argc == 1 && !strcmp(argv[0], "clear")) {
        wr(reg("regs.heater_ctrl"), H_CLEAR);
        uint32_t s = rd(reg("regs.heater_status"));
        if (s & 0x100u) {
            char c[64];
            cause_text(s, c, sizeof(c));
            printf("Trip latch set again at once (cause %s): the condition is still present.\n", c);
            print_status();
            return 4;
        }
        printf("Trip latch cleared; level 0.\n");
        return 0;
    }
    if (argc == 2 && !strcmp(argv[0], "wdog")) {
        char *end;
        unsigned long sec = strtoul(argv[1], &end, 10);
        if (*end || sec > 0xFFFF) {
            fprintf(stderr, "heater wdog: SEC must be 0..65535\n");
            return 2;
        }
        wr(reg("regs.heater_wdog"), (uint32_t)sec);
        printf("Watchdog %lu s%s\n", sec, sec ? "" : " (off: the heater runs until told otherwise)");
        return 0;
    }
    if (argc == 1) {
        char *end;
        unsigned long lv = strtoul(argv[0], &end, 10);
        unsigned levels = rd(reg("regs.heater_limit")) >> 24;
        if (*end || argv[0][0] == '\0' || lv > levels) {
            fprintf(stderr, "heater: LEVEL must be 0..%u\n", levels);
            heater_help();
            return 2;
        }
        uint32_t s = rd(reg("regs.heater_status"));
        if ((s & 0x100u) && lv != 0) {
            char c[64];
            cause_text(s, c, sizeof(c));
            fprintf(stderr, "heater: trip latched (cause %s). Check cooling, then 'heater clear'.\n", c);
            return 4;
        }
        wr(reg("regs.heater_ctrl"), (uint32_t)lv);
        print_status();
        return 0;
    }
    heater_help();
    return 2;
}
