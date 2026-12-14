/*
 * bar.c — bar_* API: dispatch to the PCIe or the JTAG transport
 *
 * PCIe is the default. `fpga1768 --jtag` (bar_use_jtag) selects the JTAG
 * transport for JTAG-only designs (projects/08_jtag_i2c): no PCI
 * configuration space and no DMA memory there, so those calls fail with a
 * message.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bar_backend.h"

struct bar {
    pcie_t *pcie;
    jtag_t *jtag;
};

static int      g_use_jtag;
static unsigned g_tck_hz;

void bar_use_jtag(unsigned tck_hz)
{
    g_use_jtag = 1;
    if (tck_hz)
        g_tck_hz = tck_hz;          /* --tck and --jtag in any order */
}

int bar_is_jtag(void)
{
    return g_use_jtag;
}

int bar_open(bar_t **out, const char *select)
{
    *out = NULL;
    bar_t *b = calloc(1, sizeof(*b));
    if (!b)
        return -1;
    int rc = g_use_jtag ? jtag_open(&b->jtag, g_tck_hz) : pcie_open(&b->pcie, select);
    if (rc != 0) {
        free(b);
        return -1;
    }
    *out = b;
    return 0;
}

void bar_close(bar_t *b)
{
    if (!b)
        return;
    if (b->jtag)
        jtag_close(b->jtag);
    if (b->pcie)
        pcie_close(b->pcie);
    free(b);
}

int bar_get_info(bar_t *b, bar_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->link_speed = -1;
    info->link_width = -1;
    return b->jtag ? jtag_get_info(b->jtag, info) : pcie_get_info(b->pcie, info);
}

int bar_read32(bar_t *b, uint32_t offset, uint32_t *value)
{
    return b->jtag ? jtag_read32(b->jtag, offset, value) : pcie_read32(b->pcie, offset, value);
}

int bar_write32(bar_t *b, uint32_t offset, uint32_t value)
{
    return b->jtag ? jtag_write32(b->jtag, offset, value) : pcie_write32(b->pcie, offset, value);
}

static int no_pcie(const char *what)
{
    fprintf(stderr, "%s: not available over JTAG (the design has no PCIe endpoint).\n", what);
    return -1;
}

int bar_cfg_read32(bar_t *b, uint32_t offset, uint32_t *value)
{
    return b->jtag ? no_pcie("PCI configuration space") : pcie_cfg_read32(b->pcie, offset, value);
}

int bar_dma_info(bar_t *b, bar_dma_info_t *info)
{
    return b->jtag ? no_pcie("DMA memory") : pcie_dma_info(b->pcie, info);
}

int bar_dma_alloc(bar_t *b, unsigned n, bar_dma_chunk_t *chunks, uint32_t *chunk_bytes)
{
    return b->jtag ? no_pcie("DMA memory") : pcie_dma_alloc(b->pcie, n, chunks, chunk_bytes);
}

int bar_dma_free(bar_t *b)
{
    return b->jtag ? no_pcie("DMA memory") : pcie_dma_free(b->pcie);
}
