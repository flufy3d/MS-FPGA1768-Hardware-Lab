/*
 * bar_backend.h — transports behind the bar_* API (bar.c dispatches)
 *
 *   pcie_*   bar_windows.c / bar_linux.c: BAR0 of the PCIe endpoint 1172:E003
 *   jtag_*   bar_jtag.c: the register block of a JTAG-only design
 *            (projects/08_jtag_i2c) through its Virtual JTAG node, over the
 *            on-board FT232H in MPSSE mode
 *
 * Same contracts as the bar_* functions in bar_access.h.
 */
#ifndef BAR_BACKEND_H
#define BAR_BACKEND_H

#include "bar_access.h"

typedef struct pcie pcie_t;
typedef struct jtag jtag_t;

int  pcie_open(pcie_t **bar, const char *select);
void pcie_close(pcie_t *bar);
int  pcie_get_info(pcie_t *bar, bar_info_t *info);
int  pcie_read32(pcie_t *bar, uint32_t offset, uint32_t *value);
int  pcie_write32(pcie_t *bar, uint32_t offset, uint32_t value);
int  pcie_cfg_read32(pcie_t *bar, uint32_t offset, uint32_t *value);
int  pcie_dma_info(pcie_t *bar, bar_dma_info_t *info);
int  pcie_dma_alloc(pcie_t *bar, unsigned n, bar_dma_chunk_t *chunks, uint32_t *chunk_bytes);
int  pcie_dma_free(pcie_t *bar);

int  jtag_open(jtag_t **bar, unsigned tck_hz);
void jtag_close(jtag_t *bar);
int  jtag_get_info(jtag_t *bar, bar_info_t *info);
int  jtag_read32(jtag_t *bar, uint32_t offset, uint32_t *value);
int  jtag_write32(jtag_t *bar, uint32_t offset, uint32_t value);

#endif
