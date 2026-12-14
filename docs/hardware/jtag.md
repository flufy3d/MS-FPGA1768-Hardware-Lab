# JTAG and the on-board USB programmer

> Status: **working** after a full VBUS power cycle (IDCODE `0x02E060DD` read 2026-11-17,
> re-read 2026-11-19; also read on a second card 2026-12-11 and 2026-12-14). The FT232H can
> latch up after an aborted Quartus programmer session and then needs a full power cycle to
> recover — see the note at the end.
> Last verified: 2026-12-14

## Two ways to reach the FPGA's JTAG port

### 1. On-board FT232H (normal path)

U21 is an FTDI **FT232H** wired to the FPGA's dedicated JTAG pins, with a 12 MHz crystal
(Y2). It appears on the host as a standard FTDI USB device:

```
VID:PID  0403:6014
Driver   FTDIBUS (D2XX), "USB Serial Converter"
Location USB port 5 (on this machine)
```

The FT232H also drives the FPGA configuration pins (`nCONFIG`, `nSTATUS`, `CONF_DONE`), so
the programmer can reset the device before a download.

Quartus **does not recognise this device out of the box** — `jtagd` only looks for Altera
USB-Blaster hardware. A plugin DLL is required; see
[toolchain/onboard-usb-blaster.md](../toolchain/onboard-usb-blaster.md).

### 2. J5 external JTAG header

Standard 10-pin Altera layout:

| Pin | Signal | Pin | Signal |
|-----|--------|-----|--------|
| 1 | TCK | 2 | GND |
| 3 | TDO | 4 | VCC (1.8 V target) |
| 5 | TMS | 6 | NC |
| 7 | NC | 8 | NC |
| 9 | TDI | 10 | GND — **pull low to disable the on-board FT232H** |

Pin 10 is the important one: when the on-board programmer and an external USB-Blaster are
both connected, pull J5 pin 10 to GND to take the FT232H off the chain, otherwise the two
drivers fight.

> Cheap USB-Blaster clones are reported to be unreliable on this board; an original
> Altera/Intel Blaster or a known-good FT232H-based programmer works.

## JTAG chain

Expected on a healthy card:

```
Info:  JTAG chain detected, 1 device
Info:  Device 1: 10AX115 (IDCODE 0x02E060DD)
```

Expected IDCODE: **`0x02E060DD`**. This is the single most useful debug datum: if the chain
scans, the FPGA is alive, powered, and its JTAG pins are intact.

**On this card the chain initially did not respond** (2026-11-17). `jtagconfig`
enumerated the cable as `Microsoft Catapult (64) [USB-0]` but reported `Unable to read
device chain - JTAG chain broken`, and an independent MPSSE scan
(`scripts/jtag_mpsse_idcode.py`) read TDO stuck at `1` for every TCK speed between 100 kHz
and 2 MHz and every TCK/TDI/TMS pin permutation.

After a **full power cycle** (PSU switched off, not a reboot) the same tools read the
correct IDCODE:

```
jtagconfig
1) Microsoft Catapult (64) [USB-0]
  02E060DD   10AT115S(1|2)

python scripts/jtag_mpsse_idcode.py --speed 500000
IDCODE=0x02E060DD
OK: Arria 10 10AX115
```

So the FPGA and the JTAG wiring are fine. The failures were caused by the FT232H being in
a latched state, not by a locked or damaged TAP.

> **Recovery rule.** If JTAG reads `0xFFFFFFFF` after a programmer session (especially one
> that crashed), power the whole machine off at the PSU and back on. `FT_CyclePort`
> (`scripts/ftdi_cycle.py`) re-enumerates the FT232H but does **not** clear this latch.

## Availability of the FT232H (2026-11-19)

- The FT232H is powered from the card. When the card lost power on 2026-11-19 (thermal
  shutdown) the USB device disappeared at the same moment as the BAR0 registers started
  reading `0xFFFFFFFF`, so "FT232H absent" and "card unpowered" are the same observation.
- After an AC power cycle the device is back within a few minutes and stays present while
  a lab bitstream owns the FPGA.
- **Reported, not proven:** with the factory image running, the FT232H was present 4
  minutes after boot, but absent 15 minutes after boot while the card was still powered and
  enumerated on PCIe (`1414:B204`, Gen3 x8). That suggests the factory image disables the
  programmer. Test it with one USB check per minute before concluding; if true, program
  the FPGA within the first minutes after a cold boot.
- A killed programmer session leaves `jtagserver` wedged and every later run fails with
  `Error when scanning hardware - Server error`; see
  [troubleshooting.md](../troubleshooting.md).

## Reconfiguration behaviour

- Loading a `.sof` over JTAG clears the current FPGA configuration and replaces it
  (volatile). The config flash is not touched.
- If the application design does not instantiate the JTAG debug fabric, `jtagconfig` still
  sees the device (the JTAG TAP is always present).
- `nCONFIG` pulsing by the programmer produces a full reconfiguration from flash, which is
  how you return to the factory image without a reboot:
  `quartus_pgm --mode=jtag --operation="p;Catapult_v3_sfl.sof"` also works, but the
  simplest reset is a power cycle.

## Register access from the design over JTAG (SLD hub)

> Status: verified 2026-12-11 (second card, project 08 `fpga1768 --jtag probe`); protocol
> details reported (sources below)
> Source: Intel *Virtual JTAG Intel FPGA IP Core User Guide* (UG-SLDVRTL, 683705),
> *Arria 10 Core Fabric and General Purpose I/Os Handbook* (JTAG chapter), OpenOCD
> `src/target/openrisc/or1k_tap_vjtag.c`, openFPGALoader `src/part.hpp`

A design that instantiates a Virtual JTAG node (`sld_virtual_jtag`) can be read and
written over the same FT232H, with no PCIe link and no Quartus software at run time:
[projects/08_jtag_i2c](../../projects/08_jtag_i2c/) does this, and the host tool reaches it
with `fpga1768 --jtag` ([host/README.md](../../host/README.md#jtag-transport---jtag)).

| Fact | Value |
|------|-------|
| Instruction register length | 10 bits |
| `IDCODE` / `BYPASS` | `0x006` / `0x3FF` (Arria 10 handbook, Table 9-2) |
| `USER1` / `USER0` | `0x00E` (SLD hub virtual IR) / `0x00C` (virtual DR) |
| Virtual IR | `USER1` DR = `{node address, VIR value}`, address width `ceil(log2(N + 1))`, hub = address 0 |
| Hub discovery | 64 zeros into `USER1`, then `USER0` and eight 4-bit DR scans per word: `HUB_INFO` (`[26:19]` N nodes, `[18:8]` manufacturer `0x06E`, `[7:0]` m), then one word per node (`[26:19]` node ID, `0x08` = Virtual JTAG) |

Details and the per-value citations are in the project 08 README. Verified 2026-12-11:
with project 08 loaded, `HUB_INFO` read hub version 1, one node, m = 4, and the node word
`0x00406E00` (Virtual JTAG, instance 0) — the same node `jtagconfig -n` lists. Opening the
FT232H in MPSSE mode did not reconfigure the FPGA, and one 56-bit register access (one USB
round trip) took about 0.1 ms at 6 MHz TCK
([lab log](../../lab-log/2026-12-14-08-jtag-i2c.md)).

The Quartus JTAG server (`jtagd`; on the Windows lab host the auto-start service
`JTAGServer`) keeps the FT232H open. Stop it (`sc stop JTAGServer`, elevated) before any
tool that drives the FT232H directly, including `scripts/jtag_mpsse_idcode.py`;
`jtagconfig` and `quartus_pgm` start it again.

## Signal integrity

- The FT232H runs at a fixed 15 MHz TCK (in the community plugin) / 6 MHz in some builds;
  the FPGA's JTAG TAP is 1.8 V. Level shifting is on the board.
- Long USB cables are fine; the TCK is generated by the FT232H, not the host.
- If `jtagconfig` reports "unable to lock", try another USB port (the FT232H is USB 2.0
  high-speed) and make sure no serial terminal has the device open.
