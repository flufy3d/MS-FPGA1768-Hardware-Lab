/*
 * cap_i2c.c — I2C master of the loaded design (CAPS bit 1, projects/06_i2c_telemetry)
 *
 *   i2c status                         master status and live line levels
 *   i2c scan BUS [FIRST LAST]          one-byte read probe of every address
 *   i2c read BUS ADDR REG [LEN]        write command byte, Sr, read LEN bytes
 *   i2c preg BUS ADDR PAGE REG [LEN]   write PAGE to register 0xFF, then read
 *   i2c sensors [--watch SEC] [--count N] [--csv FILE] [--rsense MOHM --cl gnd|vdd]
 *                                      TMP411 and LM25066 readings (read only);
 *                                      --watch prints one CSV line every SEC s
 *   i2c speed KHZ [COMMAND ...]        set SCL (reset value 100 kHz; the
 *                                      setting stays in the FPGA until reload)
 *
 * BUS is 1 or 2 (board bus numbers, docs/hardware/i2c.md); numbers are hex
 * with or without 0x, except LEN and KHZ (decimal).
 *
 * Deliberately no generic write command: the board buses carry the VR
 * controller and the hot-swap controller, whose configuration must not be
 * changed from this tool (AGENTS.md, section 12). The only write the tool
 * issues is the page select of `preg`, and only to addresses listed in the
 * profile key i2c.preg_allow.
 *
 * Profile keys: regs.i2c_ctrl, regs.i2c_addr, regs.i2c_page, regs.i2c_reg,
 * regs.i2c_len, regs.i2c_data, regs.i2c_status, regs.i2c_div, i2c.max_len,
 * i2c.clk_hz, i2c.preg_allow, i2c.tmp411, i2c.lm25066, i2c.sensor_bus.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tool.h"

/* CTRL bits */
#define C_START  0x01u
#define C_BUS2   0x02u
#define C_READ   0x04u
#define C_ABORT  0x08u
#define C_NOREG  0x10u

/* STATUS bits */
#define S_BUSY   0x01u
#define S_NACK   0x02u
#define S_DONE   0x04u
#define S_TMO    0x08u
#define S_ABRT   0x10u

static int parse_hex(const char *s, unsigned max, unsigned *v)
{
    char *end;
    unsigned long x = strtoul(s, &end, 16);
    if (*s == '\0' || *end != '\0' || x > max)
        return -1;
    *v = (unsigned)x;
    return 0;
}

static int parse_bus(const char *s, int *bus)
{
    if (!strcmp(s, "1")) { *bus = 1; return 0; }
    if (!strcmp(s, "2")) { *bus = 2; return 0; }
    fprintf(stderr, "i2c: BUS must be 1 or 2 (got '%s')\n", s);
    return -1;
}

static void status_text(uint32_t s, char *buf, unsigned len)
{
    snprintf(buf, len, "%s%s%s%s%s",
             (s & S_BUSY) ? "busy " : "", (s & S_DONE) ? "done " : "",
             (s & S_NACK) ? "NACK " : "", (s & S_TMO) ? "TIMEOUT " : "",
             (s & S_ABRT) ? "aborted " : "");
}

/*
 * One transaction. flags: C_READ / C_NOREG. page < 0: no page select.
 * wdata: bytes for a write transaction (len of them), loaded into DATA first.
 * Returns 0 on ACK, 1 on NACK, 2 on timeout / abort / host timeout.
 */
static int xfer(int bus, unsigned addr, unsigned regb, int page, uint32_t flags,
                unsigned len, const uint8_t *wdata, uint8_t *out, uint32_t *status_out)
{
    uint32_t r_status = reg("regs.i2c_status");
    uint32_t s = rd(r_status);
    double t0 = plat_now();
    while (s & S_BUSY) {                      /* previous transaction still running */
        if (plat_now() - t0 > 0.1) {
            wr(reg("regs.i2c_ctrl"), C_ABORT);
            break;
        }
        s = rd(r_status);
    }
    if (wdata) {
        uint32_t base = reg("regs.i2c_data");
        for (unsigned i = 0; i < len; i += 4) {
            uint32_t w = 0;
            for (unsigned j = 0; j < 4 && i + j < len; j++)
                w |= (uint32_t)wdata[i + j] << (8 * j);
            wr(base + i, w);
        }
    }
    wr(reg("regs.i2c_addr"), addr);
    wr(reg("regs.i2c_reg"), regb);
    wr(reg("regs.i2c_len"), len);
    wr(reg("regs.i2c_page"), page >= 0 ? (0x100u | (unsigned)page) : 0u);
    wr(reg("regs.i2c_ctrl"), C_START | (bus == 2 ? C_BUS2 : 0u) | flags);

    t0 = plat_now();
    do {
        s = rd(r_status);
        if (plat_now() - t0 > 0.2) {          /* 28 bytes at 100 kHz take ~3.5 ms */
            wr(reg("regs.i2c_ctrl"), C_ABORT);
            s = rd(r_status);
            if (status_out)
                *status_out = s;
            return 2;
        }
    } while (!(s & S_DONE));
    if (status_out)
        *status_out = s;
    if (s & (S_TMO | S_ABRT))
        return 2;
    if (s & S_NACK)
        return 1;
    if (out) {
        uint32_t base = reg("regs.i2c_data");
        for (unsigned i = 0; i < len; i += 4) {
            uint32_t w = rd(base + i);
            for (unsigned j = 0; j < 4 && i + j < len; j++)
                out[i + j] = (uint8_t)(w >> (8 * j));
        }
    }
    return 0;
}

/* ---- API for device modules (cap_retimer.c) ---- */

int i2c_read_regs(int bus, unsigned addr, unsigned regb, unsigned len, uint8_t *out)
{
    if (len < 1 || len > reg("i2c.max_len"))
        return 2;
    return xfer(bus, addr, regb, -1, C_READ, len, NULL, out, NULL);
}

/*
 * S addr+W REG VAL P. Callers must check their own allow-list; this module
 * offers no generic write command (see the header comment).
 */
int i2c_write_reg8(int bus, unsigned addr, unsigned regb, uint8_t val)
{
    return xfer(bus, addr, regb, -1, 0u, 1, &val, NULL, NULL);
}

static int report_fail(int rc, uint32_t s, int bus, unsigned addr)
{
    char t[64];
    status_text(s, t, sizeof(t));
    if (rc == 1)
        printf("bus %d addr 0x%02X: NACK (no device or register refused)  STATUS 0x%08X %s\n",
               bus, addr, (unsigned)s, t);
    else
        printf("bus %d addr 0x%02X: %s  STATUS 0x%08X %s\n", bus, addr,
               (s & S_TMO) ? "SCL held low (timeout)" : "no completion", (unsigned)s, t);
    return 4;
}

static void print_lines(uint32_t s)
{
    printf("lines:  bus 1 SCL=%u SDA=%u, bus 2 SCL=%u SDA=%u (1 = high)\n",
           (unsigned)((s >> 16) & 1u), (unsigned)((s >> 17) & 1u),
           (unsigned)((s >> 18) & 1u), (unsigned)((s >> 19) & 1u));
}

/* -------------------------------------------------------------- commands */

static int cmd_status(void)
{
    char t[64];
    uint32_t s = rd(reg("regs.i2c_status"));
    uint32_t div = rd(reg("regs.i2c_div"));
    status_text(s, t, sizeof(t));
    printf("STATUS: 0x%08X  %s bytes=%u\n", (unsigned)s, t, (unsigned)((s >> 8) & 0xFFu));
    print_lines(s);
    unsigned d = div & 0xFFFFu;
    if (d < 25)
        d = 25;
    printf("SCL:    SCL_DIV=%u -> %.1f kHz\n", (unsigned)(div & 0xFFFFu),
           (double)reg("i2c.clk_hz") / (4.0 * d) / 1000.0);
    return 0;
}

static int cmd_scan(int bus, unsigned first, unsigned last)
{
    uint32_t s0 = rd(reg("regs.i2c_status"));
    unsigned scl = (unsigned)((s0 >> (bus == 1 ? 16 : 18)) & 1u);
    unsigned sda = (unsigned)((s0 >> (bus == 1 ? 17 : 19)) & 1u);
    if (!scl || !sda) {
        printf("bus %d: SCL=%u SDA=%u before the scan; a line is held low, not scanning\n",
               bus, scl, sda);
        return 4;
    }
    printf("bus %d scan 0x%02X-0x%02X (one-byte read probe, nothing is written)\n", bus, first, last);
    printf("     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\n");
    int found = 0, errors = 0;
    char line[128];
    for (unsigned row = 0; row < 0x80; row += 16) {
        int n = snprintf(line, sizeof(line), "%02x: ", row);
        for (unsigned a = row; a < row + 16; a++) {
            if (a < first || a > last) {
                n += snprintf(line + n, sizeof(line) - n, "   ");
                continue;
            }
            uint32_t s;
            int rc = xfer(bus, a, 0, -1, C_READ | C_NOREG, 1, NULL, NULL, &s);
            if (rc == 0) {
                n += snprintf(line + n, sizeof(line) - n, "%02x ", a);
                found++;
            } else if (rc == 1) {
                n += snprintf(line + n, sizeof(line) - n, "-- ");
            } else {
                n += snprintf(line + n, sizeof(line) - n, "TO ");
                errors++;
                break;
            }
        }
        printf("%s\n", line);
        if (errors) {
            printf("bus %d: timeout (SCL held low); scan stopped\n", bus);
            break;
        }
    }
    printf("bus %d: %d device(s) answered%s\n", bus, found,
           errors ? ", with timeouts (TO)" : "");
    return errors ? 4 : 0;
}

static void hexdump(unsigned regb, const uint8_t *d, unsigned len)
{
    for (unsigned i = 0; i < len; i++)
        printf("  0x%02X: 0x%02X\n", (regb + i) & 0xFFu, d[i]);
    if (len == 2)
        printf("  word (little endian, SMBus): 0x%04X\n", (unsigned)(d[0] | (d[1] << 8)));
}

static int cmd_read(int bus, unsigned addr, unsigned regb, int page, unsigned len)
{
    uint8_t d[32];
    uint32_t s;
    int rc = xfer(bus, addr, regb, page, C_READ, len, NULL, d, &s);
    if (rc != 0)
        return report_fail(rc, s, bus, addr);
    if (page >= 0)
        printf("bus %d addr 0x%02X page 0x%02X reg 0x%02X, %u byte(s):\n", bus, addr,
               (unsigned)page, regb, len);
    else
        printf("bus %d addr 0x%02X reg 0x%02X, %u byte(s):\n", bus, addr, regb, len);
    hexdump(regb, d, len);
    return 0;
}

static int preg_allowed(unsigned addr)
{
    const char *list = profile_str(g_prof, "i2c.preg_allow");
    if (!list)
        return 0;
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", list);
    for (char *tok = strtok(buf, " ,"); tok; tok = strtok(NULL, " ,"))
        if (strtoul(tok, NULL, 0) == addr)
            return 1;
    return 0;
}

/* ---- sensors (read only) ---- */

static int rd_bytes(int bus, unsigned addr, unsigned regb, unsigned len, uint8_t *d)
{
    uint32_t s;
    int rc = xfer(bus, addr, regb, -1, C_READ, len, NULL, d, &s);
    if (rc != 0)
        report_fail(rc, s, bus, addr);
    return rc;
}

/*
 * One reading of the board sensors. TMP411 (datasheet: local 0x00 + 0x15,
 * remote 0x01 + 0x10, config read 0x03, bit 2 = extended range with +64
 * offset; low bytes [7:4] in 1/16 degC). LM25066 PMBus DIRECT format,
 * datasheet Table 41: X = (Y * 10^-R - b) / m; VIN/VOUT m=22070 b=-1800 R=-2;
 * TEMP m=16000 b=0 R=-3. Input current and power are MFR_READ_IIN (0xD1) and
 * MFR_READ_PIN (0xD2); the standard 0x89 / 0x97 are NACKed by this part
 * (measured 2026-11-19). Their coefficients depend on the sense resistor RS
 * (mOhm) and the CL pin (Table 41): IIN m = 13661*RS b = -5200 (CL = GND) or
 * m = 6854*RS b = -3100 (CL = VDD); PIN m = 736*RS b = -3300 (GND) or
 * m = 369*RS b = -1900 (VDD); R = -2. RS and CL of this card are unknown, so
 * they are converted only when given on the command line.
 */
typedef struct sample {
    double   die;
    int      tmp_ok, lm_ok;
    uint8_t  cfg, lh, ll, rh, rl;
    double   tl, tr;
    unsigned raw[5];                    /* VIN VOUT TEMP IIN PIN */
    double   vin, vout, ltemp;
    int      vr_ok;                     /* MP2953B core VR (profile key i2c.vr) */
    unsigned vr_raw[5];                 /* VIN VOUT IOUT POUT TEMP */
    double   vr_vin, vr_vout, vr_iout, vr_pout, vr_temp;
} sample_t;

/*
 * MP2953B (U26, FPGA core VR) telemetry, read only (AGENTS.md section 12:
 * never write it; it has no PAGE command, so reads need no write). Command
 * codes from the datasheet's PMBus command table (Rev. 1.02, p. 29): READ_VIN
 * 88h, READ_VOUT 8Bh (VID format), READ_IOUT 8Ch, READ_POUT 96h,
 * READ_TEMPERATURE 8Dh (Linear). The datasheet does not define the formats;
 * used here (status reported): Linear = PMBus LINEAR11 (5-bit two's
 * complement exponent N in [15:11], 11-bit two's complement mantissa Y,
 * X = Y * 2^N); VID = Intel VR12.5 (V = 0.50 V + (VID - 1) * 10 mV, VID in
 * [7:0], 0 = off). READ_IIN (89h) is not used: on the lab card it read
 * 0.94 A at 12 V against 3 W output (2026-12-11), so its meaning is unclear.
 */
static const unsigned vr_cmd[5] = { 0x88, 0x8B, 0x8C, 0x96, 0x8D };

static double linear11(unsigned w)
{
    int n = (int)((w >> 11) & 0x1Fu);
    int y = (int)(w & 0x7FFu);
    if (n > 15) n -= 32;
    if (y > 1023) y -= 2048;
    double x = (double)y;
    for (; n > 0; n--) x *= 2.0;
    for (; n < 0; n++) x /= 2.0;
    return x;
}

static double vr125_vid(unsigned w)
{
    unsigned vid = w & 0xFFu;
    return vid ? 0.50 + (double)(vid - 1) * 0.010 : 0.0;
}

static const unsigned lm_cmd[5] = { 0x88, 0x8B, 0x8D, 0xD1, 0xD2 };

static double direct(unsigned y, double m, double b, int r)
{
    double scale = 1.0;
    for (int k = 0; k < -r; k++)
        scale *= 10.0;
    return ((double)y * scale - b) / m;
}

static int read_sample(sample_t *s)
{
    int bus = (int)reg("i2c.sensor_bus");
    unsigned tmp = reg("i2c.tmp411"), lm = reg("i2c.lm25066");
    int bad = 0;
    uint8_t d[4];

    memset(s, 0, sizeof(*s));
    s->die = temp_now();
    if (rd_bytes(bus, tmp, 0x03, 1, &s->cfg) || rd_bytes(bus, tmp, 0x00, 1, &s->lh) ||
        rd_bytes(bus, tmp, 0x15, 1, &s->ll) || rd_bytes(bus, tmp, 0x01, 1, &s->rh) ||
        rd_bytes(bus, tmp, 0x10, 1, &s->rl)) {
        bad++;
    } else {
        double off = (s->cfg & 0x04u) ? 64.0 : 0.0;
        s->tl = s->lh - off + (s->ll >> 4) / 16.0;
        s->tr = s->rh - off + (s->rl >> 4) / 16.0;
        s->tmp_ok = 1;
    }
    s->lm_ok = 1;
    for (unsigned i = 0; i < 5; i++) {
        if (rd_bytes(bus, lm, lm_cmd[i], 2, d)) {
            bad++;
            s->lm_ok = 0;
            break;          /* absent (e.g. unpowered): one message, not five */
        }
        s->raw[i] = (unsigned)(d[0] | (d[1] << 8));
    }
    s->vin = direct(s->raw[0], 22070.0, -1800.0, -2);
    s->vout = direct(s->raw[1], 22070.0, -1800.0, -2);
    s->ltemp = direct(s->raw[2], 16000.0, 0.0, -3);

    if (has_key("i2c.vr")) {
        unsigned vr = reg("i2c.vr");
        s->vr_ok = 1;
        for (unsigned i = 0; i < 5; i++) {
            if (rd_bytes(bus, vr, vr_cmd[i], 2, d)) {
                bad++;
                s->vr_ok = 0;
                break;
            }
            s->vr_raw[i] = (unsigned)(d[0] | (d[1] << 8));
        }
        if (s->vr_ok) {
            s->vr_vin = linear11(s->vr_raw[0]);
            s->vr_vout = vr125_vid(s->vr_raw[1]);
            s->vr_iout = linear11(s->vr_raw[2]);
            s->vr_pout = linear11(s->vr_raw[3]);
            s->vr_temp = linear11(s->vr_raw[4]);
        }
    }
    return bad;
}

/* rs_mohm <= 0: not converted. cl_vdd: CL pin tied to VDD (else GND). */
static int iin_pin(const sample_t *s, double rs_mohm, int cl_vdd, double *a, double *w)
{
    if (rs_mohm <= 0.0)
        return 0;
    *a = direct(s->raw[3], (cl_vdd ? 6854.0 : 13661.0) * rs_mohm, cl_vdd ? -3100.0 : -5200.0, -2);
    *w = direct(s->raw[4], (cl_vdd ? 369.0 : 736.0) * rs_mohm, cl_vdd ? -1900.0 : -3300.0, -2);
    return 1;
}

static void print_sample(const sample_t *s, double rs_mohm, int cl_vdd)
{
    int bus = (int)reg("i2c.sensor_bus");
    unsigned tmp = reg("i2c.tmp411"), lm = reg("i2c.lm25066");
    static const char *names[5] = { "READ_VIN ", "READ_VOUT", "READ_TEMP", "READ_IIN ", "READ_PIN " };

    printf("FPGA die (internal sensor): %.1f degC\n", s->die);
    if (s->tmp_ok) {
        printf("TMP411  bus %d 0x%02X: config 0x%02X (%s range)\n", bus, tmp, s->cfg,
               (s->cfg & 0x04u) ? "extended" : "standard");
        printf("  local  0x00=0x%02X 0x15=0x%02X -> %.2f degC\n", s->lh, s->ll, s->tl);
        printf("  remote 0x01=0x%02X 0x10=0x%02X -> %.2f degC%s\n", s->rh, s->rl, s->tr,
               (s->rl & 0x02u) ? "  (open-diode flag set)" : "");
    }
    if (has_key("i2c.vr")) {
        printf("MP2953B bus %d 0x%02X (FPGA core VR, read only):", bus, (unsigned)reg("i2c.vr"));
        if (!s->vr_ok)
            printf(" no answer\n");
        else
            printf("\n  READ_VIN  0x88 = 0x%04X -> %.3f V\n"
                   "  READ_VOUT 0x8B = 0x%04X -> %.3f V (VR12.5 VID 0x%02X)\n"
                   "  READ_IOUT 0x8C = 0x%04X -> %.2f A\n"
                   "  READ_POUT 0x96 = 0x%04X -> %.2f W\n"
                   "  READ_TEMP 0x8D = 0x%04X -> %.1f degC\n",
                   s->vr_raw[0], s->vr_vin, s->vr_raw[1], s->vr_vout, s->vr_raw[1] & 0xFFu,
                   s->vr_raw[2], s->vr_iout, s->vr_raw[3], s->vr_pout, s->vr_raw[4], s->vr_temp);
    }
    printf("LM25066 bus %d 0x%02X:", bus, lm);
    if (!s->lm_ok) {
        printf(" no answer (values not shown)\n");
        return;
    }
    printf("\n");
    double vals[3] = { s->vin, s->vout, s->ltemp };
    for (unsigned i = 0; i < 3; i++)
        printf("  %s 0x%02X = 0x%04X -> %.3f %s\n", names[i], lm_cmd[i], s->raw[i], vals[i],
               i == 2 ? "degC" : "V");
    double a, w;
    int conv = iin_pin(s, rs_mohm, cl_vdd, &a, &w);
    for (unsigned i = 3; i < 5; i++) {
        if (conv)
            printf("  %s 0x%02X = 0x%04X -> %.3f %s (RS %.3f mOhm, CL = %s: assumed, not verified)\n",
                   names[i], lm_cmd[i], s->raw[i], i == 3 ? a : w, i == 3 ? "A" : "W", rs_mohm,
                   cl_vdd ? "VDD" : "GND");
        else
            printf("  %s 0x%02X = 0x%04X (raw; coefficient needs the sense resistor value)\n",
                   names[i], lm_cmd[i], s->raw[i]);
    }
}

static void csv_line(FILE *f, const sample_t *s, double t, double rs_mohm, int cl_vdd,
                     const char *extra)
{
    char ts[32];
    double a = 0, w = 0;
    int conv = iin_pin(s, rs_mohm, cl_vdd, &a, &w);
    plat_timestamp(ts, sizeof(ts));
    fprintf(f, "%s,%.1f,%.1f,", ts, t, s->die);
    if (s->tmp_ok)
        fprintf(f, "%.2f,%.2f,", s->tl, s->tr);
    else
        fprintf(f, ",,");
    if (s->lm_ok)
        fprintf(f, "%.3f,%.3f,%.2f,%u,%u,", s->vin, s->vout, s->ltemp, s->raw[3], s->raw[4]);
    else
        fprintf(f, ",,,,,");
    if (conv && s->lm_ok)
        fprintf(f, "%.3f,%.3f", a, w);
    else
        fprintf(f, ",");
    if (s->vr_ok)
        fprintf(f, ",%.3f,%.3f,%.2f,%.2f,%.1f", s->vr_vin, s->vr_vout, s->vr_iout, s->vr_pout,
                s->vr_temp);
    else
        fprintf(f, ",,,,,");
    fprintf(f, "%s\n", extra);
    fflush(f);
}

/*
 * i2c sensors [--watch SEC] [--count N] [--csv FILE] [--rsense MOHM --cl gnd|vdd]
 * Without --watch: one human-readable reading. With --watch: one CSV line
 * every SEC seconds on stdout (and appended to FILE), until COUNT lines or
 * Ctrl+C.
 */
static int cmd_sensors(int argc, char **argv)
{
    double interval = 0.0, rs = 0.0;
    long count = 0;
    int cl_vdd = -1;
    const char *csv = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--watch") && i + 1 < argc)
            interval = atof(argv[++i]);
        else if (!strcmp(argv[i], "--count") && i + 1 < argc)
            count = atol(argv[++i]);
        else if (!strcmp(argv[i], "--csv") && i + 1 < argc)
            csv = argv[++i];
        else if (!strcmp(argv[i], "--rsense") && i + 1 < argc)
            rs = atof(argv[++i]);
        else if (!strcmp(argv[i], "--cl") && i + 1 < argc) {
            i++;
            if (!strcmp(argv[i], "gnd"))
                cl_vdd = 0;
            else if (!strcmp(argv[i], "vdd"))
                cl_vdd = 1;
            else {
                fprintf(stderr, "i2c sensors: --cl is gnd or vdd\n");
                return 2;
            }
        } else {
            fprintf(stderr, "i2c sensors: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }
    if ((rs > 0.0) != (cl_vdd >= 0)) {
        fprintf(stderr, "i2c sensors: --rsense and --cl go together (both unknown on this card "
                        "until measured)\n");
        return 2;
    }
    if (cl_vdd < 0)
        cl_vdd = 0;

    sample_t s;
    if (interval <= 0.0 && !csv) {
        int bad = read_sample(&s);
        print_sample(&s, rs, cl_vdd);
        return bad ? 4 : 0;
    }

    FILE *f = NULL;
    if (csv) {
        f = fopen(csv, "a");
        if (!f) {
            fprintf(stderr, "i2c sensors: cannot open %s\n", csv);
            return 2;
        }
    }
    char hdr[512];
    snprintf(hdr, sizeof(hdr), "time,elapsed_s,die_c,tmp411_local_c,tmp411_remote_c,vin_v,vout_v,"
             "lm25066_c,iin_raw,pin_raw,iin_a,pin_w,vr_vin_v,vr_vout_v,vr_iout_a,vr_pout_w,vr_temp_c%s",
             heater_csv_header());
    printf("%s\n", hdr);
    /* Appending to an existing log: write the header only into an empty file. */
    if (f) {
        fseek(f, 0, SEEK_END);
        if (ftell(f) == 0)
            fprintf(f, "%s\n", hdr);
    }
    double t0 = plat_now();
    int bad = 0;
    for (long n = 0;; n++) {
        char extra[96];
        bad += read_sample(&s) != 0;
        heater_csv_fields(extra, sizeof(extra));
        csv_line(stdout, &s, plat_now() - t0, rs, cl_vdd, extra);
        if (f)
            csv_line(f, &s, plat_now() - t0, rs, cl_vdd, extra);
        if (interval <= 0.0 || (count > 0 && n + 1 >= count))
            break;
        double next = t0 + (n + 1) * interval;
        double wait = next - plat_now();
        if (wait > 0)
            plat_sleep_ms((unsigned)(wait * 1000.0));
    }
    if (f)
        fclose(f);
    return bad ? 4 : 0;
}

static void i2c_help(void)
{
    printf("i2c commands (I2C master, CAPS bit 1):\n"
           "  i2c status                        master status, line levels, SCL rate\n"
           "  i2c scan BUS [FIRST LAST]         read-probe 0x08-0x77 (nothing is written)\n"
           "  i2c read BUS ADDR REG [LEN]       command byte, repeated start, read LEN (1-%u)\n"
           "  i2c preg BUS ADDR PAGE REG [LEN]  WRITES PAGE to register 0xFF first, then reads;\n"
           "                                    only for addresses in i2c.preg_allow\n"
           "  i2c sensors [--watch SEC] [--count N] [--csv FILE] [--rsense MOHM --cl gnd|vdd]\n"
           "                                    TMP411 and LM25066 readings (read only); --watch\n"
           "                                    prints CSV every SEC s (heater columns if present)\n"
           "  i2c speed KHZ [CMD ...]           set SCL, 10-400 kHz (kept until reload)\n"
           "BUS is 1 or 2; ADDR, PAGE, REG in hex; LEN decimal. Exit code 4 = NACK/timeout.\n",
           (unsigned)reg("i2c.max_len"));
}

int cmd_i2c(int argc, char **argv)
{
    if (argc == 0 || !strcmp(argv[0], "help")) {
        if (need_cap(CAP_I2C, "i2c") != 0)
            return 3;
        i2c_help();
        return argc == 0 ? 2 : 0;
    }
    if (need_cap(CAP_I2C, "i2c") != 0)
        return 3;

    /* "i2c speed KHZ <command> ..." sets the rate for the command that follows */
    if (!strcmp(argv[0], "speed")) {
        if (argc < 2 || atof(argv[1]) < 10.0 || atof(argv[1]) > 400.0) {
            fprintf(stderr, "i2c speed: KHZ must be 10..400\n");
            return 2;
        }
        double khz = atof(argv[1]);
        double div = (double)reg("i2c.clk_hz") / (khz * 1000.0 * 4.0);
        wr(reg("regs.i2c_div"), (uint32_t)(div + 0.5));
        printf("SCL_DIV = %u (%.1f kHz)\n", (unsigned)(div + 0.5), khz);
        if (argc == 2)
            return 0;
        argc -= 2;
        argv += 2;
    }

    const char *sub = argv[0];
    unsigned maxlen = reg("i2c.max_len");
    int bus;
    unsigned addr, regb, page, len = 1;

    if (!strcmp(sub, "status") && argc == 1)
        return cmd_status();
    if (!strcmp(sub, "sensors"))
        return cmd_sensors(argc, argv);
    if (!strcmp(sub, "scan") && (argc == 2 || argc == 4)) {
        unsigned first = 0x08, last = 0x77;
        if (parse_bus(argv[1], &bus))
            return 2;
        if (argc == 4 && (parse_hex(argv[2], 0x7F, &first) || parse_hex(argv[3], 0x7F, &last) ||
                          first > last)) {
            fprintf(stderr, "i2c scan: FIRST and LAST are 7-bit hex addresses\n");
            return 2;
        }
        return cmd_scan(bus, first, last);
    }
    if (!strcmp(sub, "read") && (argc == 4 || argc == 5)) {
        if (parse_bus(argv[1], &bus))
            return 2;
        if (parse_hex(argv[2], 0x7F, &addr) || parse_hex(argv[3], 0xFF, &regb)) {
            fprintf(stderr, "i2c read: ADDR is 7-bit hex, REG is 8-bit hex\n");
            return 2;
        }
        if (argc == 5)
            len = (unsigned)atoi(argv[4]);
        if (len < 1 || len > maxlen) {
            fprintf(stderr, "i2c read: LEN must be 1..%u\n", maxlen);
            return 2;
        }
        return cmd_read(bus, addr, regb, -1, len);
    }
    if (!strcmp(sub, "preg") && (argc == 5 || argc == 6)) {
        if (parse_bus(argv[1], &bus))
            return 2;
        if (parse_hex(argv[2], 0x7F, &addr) || parse_hex(argv[3], 0xFF, &page) ||
            parse_hex(argv[4], 0xFF, &regb)) {
            fprintf(stderr, "i2c preg: ADDR is 7-bit hex, PAGE and REG are 8-bit hex\n");
            return 2;
        }
        if (argc == 6)
            len = (unsigned)atoi(argv[5]);
        if (len < 1 || len > maxlen) {
            fprintf(stderr, "i2c preg: LEN must be 1..%u\n", maxlen);
            return 2;
        }
        if (!preg_allowed(addr)) {
            fprintf(stderr, "i2c preg: 0x%02X is not in i2c.preg_allow of profile %s; "
                    "refusing to write its register 0xFF\n", addr, g_prof->name);
            return 3;
        }
        return cmd_read(bus, addr, regb, (int)page, len);
    }
    i2c_help();
    return 2;
}
