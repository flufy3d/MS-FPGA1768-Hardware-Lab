# Links

> Status: reported · Checked 2026-11-17

## Repositories

| Link | What |
|------|------|
| <https://github.com/tow3rs/catapult-v3-smartnic-re> | Catapult v3 pinouts, BOM, Quartus projects |
| <https://github.com/thinkoco/microsoft_fpga> | USB-Blaster plugin, PCIe/DDR4 demo, OpenCL BSP |
| <https://github.com/tow3rs/jtag-mpsse-blaster> | generic FTDI MPSSE → Quartus JTAG plugin |
| <https://github.com/j-marjanovic/jtag-quartus-ft232h> | FT232H JTAG for Quartus (Linux) |
| <https://github.com/wirebond/catapult_v2_pikes_peak> | Catapult v2 reverse engineering |
| <https://github.com/MorriganR/Microsoft-Catapult-DDR3L-pinout> | Catapult v2 DDR3 pinout |
| <https://github.com/j-marjanovic/otma-fpga-bringup> | Catapult v2 bring-up |
| <https://github.com/openocd-org/openocd/blob/master/src/target/openrisc/or1k_tap_vjtag.c> | OpenOCD: SLD hub / Virtual JTAG access (hub info parsing, VIR layout), a reference for `projects/08_jtag_i2c` |
| <https://github.com/trabucayre/openFPGALoader/blob/master/src/part.hpp> | openFPGALoader part list (Arria 10 IDCODEs and IR length) |

## Articles and blogs

| Link | What |
|------|------|
| <https://j-marjanovic.io/stratix-v-accelerator-card-from-ebay.html> | Bringing up a Catapult v2 card |
| <https://www.nextplatform.com/2020/02/03/vertical-integration-is-eating-the-datacenter-part-two/> | Photos of the OCP Catapult v3 board |
| <https://forums.servethehome.com/index.php?threads/microsoft-project-olympus-dual-epyc-7003-boards.52730/> | Where surplus cards are discussed |

## Papers

| Link | What |
|------|------|
| <https://www.microsoft.com/en-us/research/uploads/prod/2018/03/Azure_SmartNIC_NSDI_2018.pdf> | "A Cloud-Scale Acceleration Architecture" (NSDI 2018) |
| <https://indico.cern.ch/event/822126/contributions/3500184/attachments/1906428/3148591/Catapult_FastML_Fermilab_2019.pdf> | Catapult / FastML overview (Fermilab 2019) |
| <https://www.opencompute.org/wiki/Server/ProjectOlympus> | OCP Project Olympus |
| <https://www.opencompute.org/documents/microsoft-ocs-v2-tray-mezzanine> | Microsoft OCS v2 tray mezzanine spec |
| <http://files.opencompute.org/oc/public.php?service=files&t=5803e581b55e90e51669410559b91169&download&path=/SmartNIC%20OCP%202016.pdf> | Microsoft SmartNIC OCP 2016 slides |

## Vendor documents

| Link | What |
|------|------|
| <https://www.intel.com/content/www/us/en/docs/programmable/> | Arria 10 documentation |
| <https://www.altera.com/downloads/quartus> | Quartus Prime downloads |
| <https://www.intel.com/content/www/us/en/docs/programmable/683834/25-1/partial-reconfiguration-design-cons.html> | Quartus Prime Pro 25.1 Partial Reconfiguration user guide (used by `projects/04_pcie_hot_update`) |
| <https://www.intel.com/content/www/us/en/docs/programmable/683871.html> | Arria 10 CvP Initialization and Partial Reconfiguration over PCI Express user guide |
| <https://intel.com/content/www/us/en/docs/programmable/683856/18-1.html> | AN 784: Partial Reconfiguration over PCI Express reference design for Arria 10 |
| <https://www.intel.com/content/www/us/en/docs/programmable/683730.html> | AN 813: Hierarchical Partial Reconfiguration over PCI Express for Arria 10 |
| <https://www.intel.com/content/www/us/en/support/programmable/articles/000074842.html> | Intel KB: use PR over PCIe instead of CvP update on Arria 10 |
| <https://ftdichip.com/drivers/d2xx-drivers/> | FTDI D2XX driver |
| <https://ftdichip.com/wp-content/uploads/2021/08/CDM212364_Setup.zip> | FTDI CDM driver package |
| <https://www.ti.com/product/DS250DF810> | Retimer product page |
| <https://www.intel.com/content/www/us/en/docs/programmable/683705/> | Virtual JTAG Intel FPGA IP Core User Guide (UG-SLDVRTL): SLD hub, `USER0`/`USER1`, `HUB_INFO` (used by `projects/08_jtag_i2c`; the intel.com pages returned 404 on 2026-12-11, the 2021.08.12 edition was read from a third-party PDF mirror) |
| <https://www.intel.com/content/www/us/en/docs/programmable/683461/> | Arria 10 Core Fabric and General Purpose I/Os Handbook (JTAG instruction codes, Table 9-2) |

## Tools that help

| Tool | Use |
|------|-----|
| [RWEverything](https://rweverything.com/) | Windows PCI config space / BAR peek and poke |
| [pcimem](https://github.com/billfarrow/pcimem) | Linux BAR access from userspace |
| [flashrom](https://www.flashrom.org/) | External SPI flash dump (with a clip) |
| [Saleae / sigrok](https://sigrok.org/) | Logic analysis of I2C/JTAG if you need it |
| `quartus_stp` | Signal Tap / in-system sources and probes |

## Datasheets in this repo

All under [hardware/datasheets/](../../hardware/datasheets/):

- Arria 10: `a10_datasheet`, `a10_overview`, `arria-10-product-table`, `ug_arria10_xcvr_phy`,
  `a10_registermap.xlsx`
- DDR4: `H5AN4G6NAFR-UHC`
- Flash: `25Q128FV`, `n25q_32mb_3v`, `n25q_1gb_1_8v`
- Clocking: `REN_XU-Family`, `REN_9DBV0241`, `REN_9DBV0441`
- Power: `lm25066`, `MP2953B`, `MP86905`, `csd17570q5b`
- Misc: `ds250df810` (retimer), `FT232H`, `TMP411`, `M24128`, `pca9535`,
  `sn74avc4t774` (level shifter), SEARAY connector
