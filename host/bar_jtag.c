/*
 * bar_jtag.c — register access over JTAG (projects/08_jtag_i2c)
 *
 * Talks to the Virtual JTAG node of a JTAG-only design through the card's
 * on-board FT232H (0403:6014) in MPSSE mode, with no Quartus software at run
 * time. The FTDI D2XX library is loaded when the transport is opened
 * (ftd2xx.dll on Windows — the driver Quartus' JTAG plugin also uses;
 * libftd2xx.so on Linux), so the tool builds without the FTDI SDK.
 *
 * FT232H pins (scripts/jtag_mpsse_idcode.py, verified on this card): ADBUS0
 * TCK, ADBUS1 TDI, ADBUS2 TDO, ADBUS3 TMS. Only these three outputs are
 * driven; ADBUS4-7 and the whole high byte (ACBUS, which reaches the FPGA
 * configuration pins) stay inputs.
 *
 * JTAG and SLD hub (sources in projects/08_jtag_i2c/README.md):
 *   - IR length 10; USER1 = 0x00E selects the hub's virtual IR (VIR),
 *     USER0 = 0x00C its virtual DR (Intel UG-SLDVRTL, "Virtual JTAG Intel
 *     FPGA IP Core User Guide").
 *   - HUB_INFO: shift 64 zeros into USER1, select USER0, then eight 4-bit DR
 *     scans (each through Update-DR), first nibble = least significant:
 *     [31:27] hub version, [26:19] N nodes, [18:8] manufacturer 0x06E,
 *     [7:0] m = widest node VIR. N node-info words follow in the same way:
 *     [31:27] version, [26:19] node ID (0x08 = Virtual JTAG), [18:8]
 *     manufacturer, [7:0] instance. Node k (0-based) has address k + 1.
 *   - VIR scan: USER1 DR of n + m bits = {address[n-1:0], vir[m-1:0]},
 *     n = ceil(log2(N + 1)). After that, USER0 DR scans reach the node.
 *
 * 08 bridge protocol (projects/08_jtag_i2c/vjtag_bridge.sv): VIR 1 = ACCESS,
 * 56-bit DR. In: [31:0] wdata [47:32] address [48] wr [49] go [53:50] tag.
 * Out (result of the previous request): [31:0] rdata [35:32] tag [36] done
 * [37] wr [38] dropped [55:40] marker 0xA55A. One access = request scan, 8
 * idle TCKs, response scan, sent in one USB transfer; the response is
 * re-scanned while done = 0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#define FTAPI WINAPI
#else
#include <dlfcn.h>
#include <dirent.h>
#define FTAPI
#endif

#include "bar_backend.h"

/* ---------------------------------------------------------- D2XX API */

typedef void         *FT_HANDLE;
typedef unsigned long FT_STATUS;      /* ULONG */
typedef unsigned long FT_ULONG;
typedef uint32_t      FT_DWORD;       /* DWORD, 32 bits on both platforms */

static struct {
    FT_STATUS (FTAPI *CreateDeviceInfoList)(FT_DWORD *);
    FT_STATUS (FTAPI *GetDeviceInfoDetail)(FT_DWORD, FT_DWORD *, FT_DWORD *, FT_DWORD *,
                                           FT_DWORD *, void *, void *, FT_HANDLE *);
    FT_STATUS (FTAPI *Open)(int, FT_HANDLE *);
    FT_STATUS (FTAPI *Close)(FT_HANDLE);
    FT_STATUS (FTAPI *ResetDevice)(FT_HANDLE);
    FT_STATUS (FTAPI *SetTimeouts)(FT_HANDLE, FT_ULONG, FT_ULONG);
    FT_STATUS (FTAPI *Purge)(FT_HANDLE, FT_ULONG);
    FT_STATUS (FTAPI *SetBitMode)(FT_HANDLE, unsigned char, unsigned char);
    FT_STATUS (FTAPI *SetLatencyTimer)(FT_HANDLE, unsigned char);
    FT_STATUS (FTAPI *SetUSBParameters)(FT_HANDLE, FT_ULONG, FT_ULONG);
    FT_STATUS (FTAPI *Write)(FT_HANDLE, void *, FT_DWORD, FT_DWORD *);
    FT_STATUS (FTAPI *Read)(FT_HANDLE, void *, FT_DWORD, FT_DWORD *);
    FT_STATUS (FTAPI *GetQueueStatus)(FT_HANDLE, FT_DWORD *);
} ft;

#ifdef _WIN32
#define FT_LIB "ftd2xx.dll"
static void *lib_open(void) { return (void *)LoadLibraryA(FT_LIB); }
static void *lib_sym(void *l, const char *n) { return (void *)GetProcAddress((HMODULE)l, n); }
#else
#define FT_LIB "libftd2xx.so"
static void *lib_open(void) { return dlopen(FT_LIB, RTLD_NOW); }
static void *lib_sym(void *l, const char *n) { return dlsym(l, n); }
#endif

static int ft_load(void)
{
    static int loaded;
    if (loaded)
        return 0;
    void *l = lib_open();
    if (!l) {
        fprintf(stderr, "FTDI D2XX library (%s) not found. Install the FTDI driver package "
                        "(the Quartus JTAG plugin needs the same driver).\n", FT_LIB);
        return -1;
    }
#define SYM(f) do { *(void **)&ft.f = lib_sym(l, "FT_" #f); \
                    if (!ft.f) { fprintf(stderr, "%s lacks FT_%s\n", FT_LIB, #f); return -1; } } while (0)
    SYM(CreateDeviceInfoList); SYM(GetDeviceInfoDetail); SYM(Open); SYM(Close);
    SYM(ResetDevice); SYM(SetTimeouts); SYM(Purge); SYM(SetBitMode); SYM(SetLatencyTimer);
    SYM(SetUSBParameters); SYM(Write); SYM(Read); SYM(GetQueueStatus);
#undef SYM
    loaded = 1;
    return 0;
}

/* ------------------------------------------- Quartus JTAG server check */

#ifdef _WIN32
static int service_running(const char *name)
{
    int run = 0;
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm)
        return 0;
    SC_HANDLE s = OpenServiceA(scm, name, SERVICE_QUERY_STATUS);
    if (s) {
        SERVICE_STATUS st;
        if (QueryServiceStatus(s, &st))
            run = st.dwCurrentState != SERVICE_STOPPED;
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return run;
}

static int process_running(const char *exe)
{
    int found = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32 pe;
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32First(snap, &pe); ok && !found; ok = Process32Next(snap, &pe))
        found = _stricmp(pe.szExeFile, exe) == 0;
    CloseHandle(snap);
    return found;
}

/* Returns a description of the running Quartus JTAG server, or NULL. */
static const char *jtag_server(void)
{
    if (service_running("JTAGServer"))
        return "the Windows service JTAGServer (\"Altera JTAG Server\")";
    if (process_running("jtagserver.exe"))
        return "jtagserver.exe";
    if (process_running("jtagd.exe"))
        return "jtagd.exe";
    return NULL;
}
#define STOP_HINT "Stop it from an elevated shell:  sc stop JTAGServer  (or Stop-Service JTAGServer)"
#else
static const char *jtag_server(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    const char *found = NULL;
    while (d && (e = readdir(d)) && !found) {
        char p[300], c[64] = "";
        snprintf(p, sizeof(p), "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (f) {
            if (fgets(c, sizeof(c), f) && !strncmp(c, "jtagd", 5))
                found = "jtagd";
            fclose(f);
        }
    }
    if (d)
        closedir(d);
    return found;
}
#define STOP_HINT "Stop it:  killall jtagd"
#endif

/* --------------------------------------------------------- MPSSE queue */

#define PIN_TCK   0x01u
#define PIN_TDI   0x02u
#define PIN_TMS   0x08u
#define PIN_DIR   (PIN_TCK | PIN_TDI | PIN_TMS)

#define IR_LEN    10
#define IR_USER0  0x00Cu
#define IR_USER1  0x00Eu

#define HUB_MFG   0x06Eu
#define VJTAG_ID  0x08u

#define DR_LEN    56
#define MARKER    0xA55Au
#define VIR_ACCESS 1u
#define IDLE_TCK  8

enum { R_BYTE, R_BITS, R_LAST };

struct jtag {
    FT_HANDLE h;
    unsigned  tck_hz;
    uint8_t   cmd[16384];
    size_t    nc;
    struct { int kind, nbits, off; uint8_t *dst; } rec[512];
    int       nrec, nread;
    unsigned  tag;
    uint32_t  idcode, hub_info;
    unsigned  nodes, m, n, addr, inst;
    char      desc[256];
};

static void put(jtag_t *j, uint8_t b)
{
    if (j->nc < sizeof(j->cmd))
        j->cmd[j->nc++] = b;
}

static void put_rec(jtag_t *j, int kind, int nbits, uint8_t *dst, int off)
{
    if (j->nrec < (int)(sizeof(j->rec) / sizeof(j->rec[0]))) {
        j->rec[j->nrec].kind = kind;
        j->rec[j->nrec].nbits = nbits;
        j->rec[j->nrec].dst = dst;
        j->rec[j->nrec].off = off;
        j->nrec++;
    }
    j->nread++;
}

static void set_bit(uint8_t *v, int i, int b)
{
    if (b) v[i / 8] |= (uint8_t)(1u << (i % 8));
    else   v[i / 8] &= (uint8_t)~(1u << (i % 8));
}

static int get_bit(const uint8_t *v, int i)
{
    return (v[i / 8] >> (i % 8)) & 1;
}

/* Clock n (1..7) TMS bits, LSB first, TDI held low. */
static void q_tms(jtag_t *j, unsigned bits, int n)
{
    put(j, 0x4B);                       /* TMS out, -ve edge, LSB first, bits */
    put(j, (uint8_t)(n - 1));
    put(j, (uint8_t)(bits & 0x7Fu));
}

/*
 * Shift nbits through the selected register (state Shift-IR/DR). The last
 * bit is clocked with TMS = 1 (to Exit1). dout (may be NULL) receives TDO.
 */
static void q_shift(jtag_t *j, const uint8_t *din, int nbits, uint8_t *dout)
{
    int body = nbits - 1, pos = 0;
    uint8_t rd = dout ? 0x20 : 0x00;
    while (body - pos >= 8) {
        int nb = (body - pos) / 8;
        if (nb > 4096)
            nb = 4096;
        put(j, 0x19 | rd);              /* bytes out -ve, in +ve, LSB first */
        put(j, (uint8_t)((nb - 1) & 0xFF));
        put(j, (uint8_t)((nb - 1) >> 8));
        for (int k = 0; k < nb; k++) {
            uint8_t b = 0;
            for (int i = 0; i < 8; i++)
                b |= (uint8_t)(get_bit(din, pos + 8 * k + i) << i);
            put(j, b);
            if (dout)
                put_rec(j, R_BYTE, 8, dout, pos + 8 * k);
        }
        pos += 8 * nb;
    }
    if (body - pos > 0) {
        int nb = body - pos;
        uint8_t b = 0;
        for (int i = 0; i < nb; i++)
            b |= (uint8_t)(get_bit(din, pos + i) << i);
        put(j, 0x1B | rd);              /* bits */
        put(j, (uint8_t)(nb - 1));
        put(j, b);
        if (dout)
            put_rec(j, R_BITS, nb, dout, pos);
        pos += nb;
    }
    /* last bit with TMS = 1; TDI in bit 7 */
    put(j, 0x4B | rd);
    put(j, 0x00);
    put(j, (uint8_t)((get_bit(din, pos) << 7) | 0x01));
    if (dout)
        put_rec(j, R_LAST, 1, dout, pos);
}

/* From Run-Test/Idle: IR or DR scan, back to Run-Test/Idle, then idle clocks. */
static void q_ir(jtag_t *j, unsigned ir)
{
    uint8_t v[2] = { (uint8_t)(ir & 0xFF), (uint8_t)(ir >> 8) };
    q_tms(j, 0x03, 4);                  /* Select-DR, Select-IR, Capture-IR, Shift-IR */
    q_shift(j, v, IR_LEN, NULL);
    q_tms(j, 0x01, 2);                  /* Update-IR, Run-Test/Idle */
}

static void q_dr(jtag_t *j, const uint8_t *din, int nbits, uint8_t *dout, int idle)
{
    q_tms(j, 0x01, 3);                  /* Select-DR, Capture-DR, Shift-DR */
    q_shift(j, din, nbits, dout);
    q_tms(j, 0x01, 2);                  /* Update-DR, Run-Test/Idle */
    while (idle > 0) {
        int n = idle > 7 ? 7 : idle;
        q_tms(j, 0x00, n);
        idle -= n;
    }
}

static int ft_write_all(jtag_t *j, const uint8_t *buf, size_t n)
{
    FT_DWORD done = 0;
    FT_STATUS st = ft.Write(j->h, (void *)buf, (FT_DWORD)n, &done);
    if (st != 0 || done != n) {
        fprintf(stderr, "JTAG: FT_Write failed (status %lu, %u of %u bytes)\n",
                (unsigned long)st, (unsigned)done, (unsigned)n);
        return -1;
    }
    return 0;
}

static int ft_read_all(jtag_t *j, uint8_t *buf, size_t n)
{
    size_t got = 0;
    double t0 = plat_now();
    while (got < n) {
        FT_DWORD r = 0;
        FT_STATUS st = ft.Read(j->h, buf + got, (FT_DWORD)(n - got), &r);
        if (st != 0) {
            fprintf(stderr, "JTAG: FT_Read failed (status %lu)\n", (unsigned long)st);
            return -1;
        }
        got += r;
        if (got < n && plat_now() - t0 > 2.0) {
            fprintf(stderr, "JTAG: read timeout (%u of %u bytes); FT232H not responding\n",
                    (unsigned)got, (unsigned)n);
            return -1;
        }
    }
    return 0;
}

/* Send the queue, read the TDO bytes and scatter them into the records. */
static int flush(jtag_t *j)
{
    static uint8_t in[sizeof(((jtag_t *)0)->cmd)];
    put(j, 0x87);                       /* send immediate */
    if (j->nc >= sizeof(j->cmd)) {
        fprintf(stderr, "JTAG: command queue overflow\n");
        return -1;
    }
    int rc = ft_write_all(j, j->cmd, j->nc);
    if (rc == 0 && j->nread)
        rc = ft_read_all(j, in, (size_t)j->nread);
    if (rc == 0) {
        for (int r = 0; r < j->nrec; r++) {
            uint8_t b = in[r];
            int k = j->rec[r].nbits;
            if (j->rec[r].kind == R_BITS)
                b = (uint8_t)(b >> (8 - k));
            else if (j->rec[r].kind == R_LAST)
                b = (uint8_t)(b >> 7);
            for (int i = 0; i < k; i++)
                set_bit(j->rec[r].dst, j->rec[r].off + i, (b >> i) & 1);
        }
    }
    j->nc = 0;
    j->nrec = 0;
    j->nread = 0;
    return rc;
}

static uint32_t le32(const uint8_t *v)
{
    return (uint32_t)v[0] | ((uint32_t)v[1] << 8) | ((uint32_t)v[2] << 16) | ((uint32_t)v[3] << 24);
}

/* ------------------------------------------------------------ open */

static int find_ft232h(void)
{
    FT_DWORD n = 0;
    if (ft.CreateDeviceInfoList(&n) != 0)
        return -1;
    for (FT_DWORD i = 0; i < n; i++) {
        FT_DWORD flags = 0, type = 0, id = 0, loc = 0;
        char serial[16], desc[64];
        FT_HANDLE h;
        if (ft.GetDeviceInfoDetail(i, &flags, &type, &id, &loc, serial, desc, &h) == 0 &&
            id == 0x04036014u)
            return (int)i;
    }
    return -1;
}

static int mpsse_init(jtag_t *j)
{
    ft.ResetDevice(j->h);
    ft.SetUSBParameters(j->h, 65536, 65536);
    ft.SetTimeouts(j->h, 1000, 1000);
    ft.SetLatencyTimer(j->h, 2);
    ft.Purge(j->h, 3);
    ft.SetBitMode(j->h, 0x00, 0x00);
    plat_sleep_ms(20);
    ft.SetBitMode(j->h, 0x00, 0x02);    /* MPSSE */
    plat_sleep_ms(50);

    /* Synchronise: an invalid opcode (0xAA) is answered with 0xFA 0xAA. */
    uint8_t bad = 0xAA, echo[2];
    if (ft_write_all(j, &bad, 1) || ft_read_all(j, echo, 2) || echo[0] != 0xFA || echo[1] != 0xAA) {
        fprintf(stderr, "JTAG: FT232H did not enter MPSSE mode\n");
        return -1;
    }

    unsigned div = 60000000u / (2u * j->tck_hz);
    div = div ? div - 1 : 0;
    if (div > 0xFFFF)
        div = 0xFFFF;
    j->tck_hz = 60000000u / (2u * (div + 1));
    put(j, 0x8A);                       /* 60 MHz base clock (no /5) */
    put(j, 0x97);                       /* no adaptive clocking */
    put(j, 0x8D);                       /* no three-phase clocking */
    put(j, 0x85);                       /* loopback off */
    put(j, 0x86); put(j, (uint8_t)(div & 0xFF)); put(j, (uint8_t)(div >> 8));
    put(j, 0x80); put(j, PIN_TMS); put(j, PIN_DIR);  /* TCK 0, TDI 0, TMS 1 */
    put(j, 0x82); put(j, 0x00); put(j, 0x00);        /* high byte: all inputs */
    return flush(j);
}

static int hub_enumerate(jtag_t *j)
{
    uint8_t zero[8] = { 0 }, v[8];

    /* Test-Logic-Reset (TMS high for 6 clocks), Run-Test/Idle. IDCODE is
       the instruction after reset. */
    q_tms(j, 0x3F, 7);
    memset(v, 0, sizeof(v));
    q_dr(j, zero, 32, v, 0);
    if (flush(j))
        return -1;
    j->idcode = le32(v);
    if (j->idcode == 0xFFFFFFFFu || j->idcode == 0) {
        fprintf(stderr, "JTAG: IDCODE reads 0x%08X: no TAP response (card unpowered, or the "
                        "FT232H latched; see docs/hardware/jtag.md)\n", (unsigned)j->idcode);
        return -1;
    }

    /* HUB_INFO: 64 zeros into USER1, then USER0 nibbles */
    q_ir(j, IR_USER1);
    q_dr(j, zero, 64, NULL, 0);
    q_ir(j, IR_USER0);
    uint8_t nib[8][1];
    for (int k = 0; k < 8; k++) {
        nib[k][0] = 0;
        q_dr(j, zero, 4, nib[k], 0);
    }
    if (flush(j))
        return -1;
    j->hub_info = 0;
    for (int k = 0; k < 8; k++)
        j->hub_info |= (uint32_t)(nib[k][0] & 0xF) << (4 * k);
    unsigned mfg = (j->hub_info >> 8) & 0x7FFu;
    j->nodes = (j->hub_info >> 19) & 0xFFu;
    j->m = j->hub_info & 0xFFu;
    if (mfg != HUB_MFG || j->nodes == 0 || j->m == 0) {
        fprintf(stderr, "JTAG: IDCODE 0x%08X, but no SLD hub (HUB_INFO 0x%08X). Is a design with a "
                        "Virtual JTAG node loaded (projects/08_jtag_i2c)?\n",
                (unsigned)j->idcode, (unsigned)j->hub_info);
        return -1;
    }

    /* Node info words follow */
    int pos = snprintf(j->desc, sizeof(j->desc),
                       "FT232H 0403:6014, TCK %.1f MHz, IDCODE 0x%08X; SLD hub v%u, %u node(s), m=%u",
                       j->tck_hz / 1e6, (unsigned)j->idcode, (unsigned)(j->hub_info >> 27),
                       j->nodes, j->m);
    j->addr = 0;
    for (unsigned i = 0; i < j->nodes && i < 32; i++) {
        for (int k = 0; k < 8; k++) {
            nib[k][0] = 0;
            q_dr(j, zero, 4, nib[k], 0);
        }
        if (flush(j))
            return -1;
        uint32_t ni = 0;
        for (int k = 0; k < 8; k++)
            ni |= (uint32_t)(nib[k][0] & 0xF) << (4 * k);
        unsigned id = (ni >> 19) & 0xFFu, nm = (ni >> 8) & 0x7FFu, inst = ni & 0xFFu;
        int use = !j->addr && id == VJTAG_ID && nm == HUB_MFG;
        if (use) {
            j->addr = i + 1;
            j->inst = inst;
        }
        if (pos < (int)sizeof(j->desc))
            pos += snprintf(j->desc + pos, sizeof(j->desc) - (size_t)pos,
                            "; node %u: 0x%08X id 0x%02X inst %u%s", i + 1, (unsigned)ni, id, inst,
                            use ? " (Virtual JTAG, used)" : "");
    }
    if (!j->addr) {
        fprintf(stderr, "JTAG: %s\nJTAG: no Virtual JTAG node (id 0x08, manufacturer 0x06E).\n",
                j->desc);
        return -1;
    }
    j->n = 0;
    while ((1u << j->n) < j->nodes + 1)
        j->n++;

    /* Select the node's VIR = ACCESS, then stay on USER0 */
    uint8_t vir[8] = { 0 };
    uint64_t w = ((uint64_t)j->addr << j->m) | VIR_ACCESS;
    for (unsigned i = 0; i < j->n + j->m && i < 64; i++)
        set_bit(vir, (int)i, (int)((w >> i) & 1u));
    q_ir(j, IR_USER1);
    q_dr(j, vir, (int)(j->n + j->m), NULL, 0);
    q_ir(j, IR_USER0);
    memset(v, 0, sizeof(v));
    q_dr(j, zero, DR_LEN, v, IDLE_TCK);   /* no request; check the marker */
    if (flush(j))
        return -1;
    unsigned mk = (unsigned)(v[5] | (v[6] << 8));
    if (mk != MARKER) {
        fprintf(stderr, "JTAG: %s\nJTAG: node %u answers without the 08 bridge marker "
                        "(read 0x%04X, expected 0x%04X): not a projects/08_jtag_i2c design?\n",
                j->desc, j->addr, mk, MARKER);
        return -1;
    }
    return 0;
}

int jtag_open(jtag_t **out, unsigned tck_hz)
{
    *out = NULL;
    if (ft_load())
        return -1;
    jtag_t *j = calloc(1, sizeof(*j));
    if (!j)
        return -1;
    j->tck_hz = tck_hz ? tck_hz : 6000000u;
    if (j->tck_hz < 100000u)
        j->tck_hz = 100000u;
    if (j->tck_hz > 30000000u)
        j->tck_hz = 30000000u;

    const char *srv = jtag_server();
    int idx = find_ft232h();
    if (idx < 0) {
        fprintf(stderr, "No FT232H (0403:6014) found. Is the card powered and its USB cable "
                        "connected?%s%s\n", srv ? " Note: Quartus JTAG server running: " : "",
                srv ? srv : "");
        free(j);
        return -1;
    }
    FT_STATUS st = ft.Open(idx, &j->h);
    if (st != 0) {
        fprintf(stderr, "Cannot open the FT232H (FT_Open status %lu).\n", (unsigned long)st);
        if (srv)
            fprintf(stderr, "The Quartus JTAG server holds it: %s.\n%s\n"
                            "jtagconfig and quartus_pgm start the server again; stop it after "
                            "every programming run.\n", srv, STOP_HINT);
        else
            fprintf(stderr, "Another program has it open (a Quartus tool, a Python JTAG script, "
                            "a serial terminal).\n");
        free(j);
        return -1;
    }
    if (srv)
        fprintf(stderr, "Note: %s is running but did not hold the FT232H. A Quartus tool started "
                        "now would fight for it. %s\n", srv, STOP_HINT);

    if (mpsse_init(j) || hub_enumerate(j)) {
        ft.SetBitMode(j->h, 0x00, 0x00);
        ft.Close(j->h);
        free(j);
        return -1;
    }
    *out = j;
    return 0;
}

void jtag_close(jtag_t *j)
{
    if (!j)
        return;
    ft.SetBitMode(j->h, 0x00, 0x00);
    ft.Close(j->h);
    free(j);
}

int jtag_get_info(jtag_t *j, bar_info_t *info)
{
    snprintf(info->location, sizeof(info->location), "%s", j->desc);
    info->jtag = 1;
    info->bar_length = 0x100;
    return 0;
}

/* --------------------------------------------------------- accesses */

static void build_req(uint8_t *v, int go, int wr, uint32_t addr, uint32_t wdata, unsigned tag)
{
    memset(v, 0, 7);
    for (int i = 0; i < 32; i++)
        set_bit(v, i, (wdata >> i) & 1u);
    for (int i = 0; i < 16; i++)
        set_bit(v, 32 + i, (addr >> i) & 1u);
    set_bit(v, 48, wr);
    set_bit(v, 49, go);
    for (int i = 0; i < 4; i++)
        set_bit(v, 50 + i, (tag >> i) & 1u);
}

static int access(jtag_t *j, int wr, uint32_t offset, uint32_t wdata, uint32_t *rdata)
{
    uint8_t req[7], nop[7], r[7];
    if (offset > 0xFFFFu || (offset & 3u)) {
        fprintf(stderr, "JTAG: offset 0x%X out of range (16-bit, aligned)\n", (unsigned)offset);
        return -1;
    }
    j->tag = j->tag % 15u + 1u;         /* 1..15; 0 is the value after configuration */
    build_req(req, 1, wr, offset, wdata, j->tag);
    build_req(nop, 0, 0, 0, 0, 0);
    memset(r, 0, sizeof(r));
    q_dr(j, req, DR_LEN, NULL, IDLE_TCK);
    q_dr(j, nop, DR_LEN, r, IDLE_TCK);
    if (flush(j))
        return -1;
    for (int tries = 0; !get_bit(r, 36) && tries < 20; tries++) {
        memset(r, 0, sizeof(r));
        q_dr(j, nop, DR_LEN, r, IDLE_TCK);
        if (flush(j))
            return -1;
    }
    unsigned mk = (unsigned)(r[5] | (r[6] << 8));
    unsigned tag = (r[4] & 0x0Fu), done = get_bit(r, 36), rwr = get_bit(r, 37);
    if (mk != MARKER || !done || tag != j->tag || rwr != (unsigned)wr) {
        fprintf(stderr, "JTAG: bad response to %s 0x%04X: marker 0x%04X done %u tag %u (sent %u) "
                        "wr %u dropped %u\n", wr ? "write" : "read", (unsigned)offset, mk, done,
                tag, j->tag, rwr, (unsigned)get_bit(r, 38));
        return -1;
    }
    if (rdata)
        *rdata = le32(r);
    return 0;
}

int jtag_read32(jtag_t *j, uint32_t offset, uint32_t *value)
{
    return access(j, 0, offset, 0, value);
}

int jtag_write32(jtag_t *j, uint32_t offset, uint32_t value)
{
    return access(j, 1, offset, value, NULL);
}
