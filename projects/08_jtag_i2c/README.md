# 08 — Board telemetry and a heater load over JTAG only

Reads the board's sensors (FPGA die temperature, TMP411, the MP2953B core regulator and,
where it answers, the LM25066 hot-swap controller) and
drives a switchable heater load in the FPGA, with the card on an external power supply and
**no PCIe host**. The host reaches the registers through a Virtual JTAG node and the card's
on-board FT232H (USB). Derived from [06_i2c_telemetry](../06_i2c_telemetry/) (I2C master
and register table copied, AGENTS.md §9): PCIe hard IP, PR controller and personas
removed; a Virtual JTAG bridge and the heater added.

**Only compiling and loading the `.sof` need Quartus / the Quartus Programmer. At run time
the host needs nothing from Quartus**: the shared host tool (`host/`, `fpga1768 --jtag`)
drives the FT232H directly through the FTDI D2XX driver.

| Item | Value |
|------|-------|
| Top-level entity | `jtag_i2c` |
| Device | `10AXF40AA` (Arria 10) |
| Clock | `clk_100` (`AP20`, 100 MHz) only; no PCIe reference clock, no PERST# |
| Host link | Virtual JTAG node (`sld_virtual_jtag`, `ip/vjtag.ip`) over the on-board FT232H `0403:6014` |
| SHELL_ID / CAPS | `0x4A323038` ("J208") / `0x00000022` (bit 1 I2C, bit 5 heater) |
| Host profile | [host/profiles/08_jtag_i2c.ini](../../host/profiles/08_jtag_i2c.ini) |
| Configuration | volatile `.sof` over JTAG, or a `.jic` in the configuration flash (`quartus_cpf -c -d EPCQL1024 -s 10AXF40AA -m ASx4`). The second card boots this design from flash since 2026-12-14 ([lab log addendum](../../lab-log/2026-12-14-08-jtag-i2c.md#addendum-2026-12-14-later-the-same-day-project-08-written-to-the-configuration-flash)) |
| Status | **verified on hardware 2026-12-11 / 2026-12-14** (second card, external 12 V supply; JTAG register access, sensors, heater levels 0–8 — [lab log](../../lab-log/2026-12-14-08-jtag-i2c.md)). The over-temperature trip is verified in simulation only |
| Prebuilt | `.sof`, Windows host tool and profile: GitHub release [`08_jtag_i2c-v1`](https://github.com/flufy3d/MS-FPGA1768-Hardware-Lab/releases/tag/08_jtag_i2c-v1) (see [Quick test](#quick-test-with-the-release)) |

## Purpose

1. Read the board telemetry over JTAG when the card is not in a PC (external 12 V supply on
   a PCIe riser board).
2. Measure how well the fan and heatsink cool the FPGA, and whether the 12 V / 3 A supply is
   enough, with a known, switchable load: the heater (levels 0–8).
3. Calibrate the LM25066 input current and power readings against an external power meter
   (the sense resistor value is `unknown`, [docs/hardware/power.md](../../docs/hardware/power.md)).
   On the card tested on 2026-12-14 the LM25066 did not answer; the MP2953B core-rail
   telemetry (read only) gave the load per level instead.

## Block diagram

```
FT232H (USB) ── JTAG pins ── SLD hub ── Virtual JTAG node (ip/vjtag.ip, VIR 2 bits)
                                              │ TCK domain
                                        vjtag_bridge.sv  (56-bit DR, toggle handshake)
                                              │ clk_100 domain
                               csr_regs.sv ───┼── i2c_master.sv ── I2C bus 1 / bus 2
                                              ├── die temperature sensor (ip/temp_sense.ip)
                                              └── heater.sv ── 8 x clock control block
                                                               (ip/heater_clkctrl.ip)
                                                               └─ 8 x 160 tiles
```

## Register map

32-bit registers in `csr_regs.sv`, clocked by `clk_100`. Offsets 0x00–0x94 are those of
project 06 (same meaning), so the shared host tool's I2C and temperature code works
unchanged.

| Offset | Name | Access | Description |
|--------|------|--------|-------------|
| `0x00` | `SHELL_ID` | RO | `0x4A323038` ("J208") — host contract |
| `0x04` | `CAPS` | RO | `0x00000022`: bit 1 I2C, bit 5 heater |
| `0x08` | `CAPS2` | RO | `0` |
| `0x30` | `COUNTER` | RO | free-running 100 MHz counter |
| `0x34` | `ACCESSES` | RO | completed register accesses over JTAG |
| `0x40` | `ID` | RO | `0x50434945` (kept from 06; the host tool's `write` command checks it) |
| `0x50` | `TEMP` | RO | die temperature sensor, fields as in [project 03](../03_pcie_gen3/README.md); °C = `code * 693 / 1024 - 265` (vendor formula, `reported`) |
| `0x60`–`0x94` | I2C master | | `CTRL`, `ADDR`, `PAGE`, `REG`, `LEN`, `DATA` (28 bytes), `STATUS`, `SCL_DIV`: unchanged from [project 06](../06_i2c_telemetry/README.md#register-map-bar0) |
| `0xB0` | `HEATER_CTRL` | RW | `[3:0]` level 0–8 (larger values act as 8; ignored while tripped). Write `[8] = 1`: clear the trip latch and set the level to 0 |
| `0xB4` | `HEATER_STATUS` | RO | `[3:0]` requested level `[7:4]` running level `[8]` tripped `[9]` cause over-temperature `[10]` cause stale sensor `[11]` cause watchdog `[12]` over the limit now `[13]` sensor valid `[31:16]` seconds since the last JTAG access |
| `0xB8` | `HEATER_LIMIT` | RO | `[9:0]` trip code (`532` = 95.0 °C) `[23:16]` `TRIP_C` `[31:24]` number of levels |
| `0xBC` | `HEATER_WDOG` | RW | `[15:0]` watchdog in seconds, `0` = off; `30` after configuration |
| `0xC0` | `HEATER_SIG` | RO | XOR signature, 4 bits per group; changes while the group runs |

Unmapped offsets read `0`; the old persona registers `0xA0`–`0xAC` of project 06 are gone.

## JTAG access path

### JTAG and the SLD hub

Status: **verified** 2026-12-11 on the second card with `fpga1768 --jtag probe`: `HUB_INFO`
hub version 1, 1 node, m = 4; node word `0x00406E00` (ID `0x08` Virtual JTAG, manufacturer
`0x06E`, instance 0), the same as `jtagconfig -n` shows. Sources of the protocol:

| Fact | Value | Source |
|------|-------|--------|
| Instruction register length | 10 bits | Intel *Virtual JTAG Intel FPGA IP Core User Guide* (UG-SLDVRTL, 683705, 2021.08.12), p. 21: "The Instruction Register length for all Intel FPGAs and CPLDs is 10-bits long"; openFPGALoader `src/part.hpp` (IR length 10 for every Arria 10) |
| `USER1` / `USER0` | `0x00E` / `0x00C` | UG-SLDVRTL p. 21 and Table 11 (`00 0000 1110`, `00 0000 1100`); OpenOCD `src/target/openrisc/or1k_tap_vjtag.c` (`ALTERA_CYCLONE_CMD_USER1 0x0E`, `USER0 0x0C`) |
| `IDCODE` / `BYPASS` | `0x006` / `0x3FF` | *Arria 10 Core Fabric and General Purpose I/Os Handbook*, JTAG chapter, Table 9-2 |
| Virtual IR (`USER1` DR) | `{node address[n-1:0], VIR value[m-1:0]}`, `n = ceil(log2(N + 1))`, hub address 0 | UG-SLDVRTL Table 12; OpenOCD `or1k_tap_vjtag.c` (`dr_length = guess_addr_width(nb_nodes) + m_width`) |
| `HUB_INFO` | shift 64 zeros into `USER1`, select `USER0`, eight 4-bit DR scans each through Update-DR, first nibble least significant; `[31:27]` version, `[26:19]` N, `[18:8]` manufacturer `0x06E`, `[7:0]` m | UG-SLDVRTL p. 33 and Table 13; OpenOCD (`hub_info >> 4 \| nibble << 28`). The guide's text calls `[7:0]` "sum(m, n)"; its table, an Intel knowledge-base correction and OpenOCD use m |
| Node info | follows `HUB_INFO` in the same nibble sequence; `[26:19]` node ID (`0x08` = Virtual JTAG), `[18:8]` manufacturer (`0x6E`), `[7:0]` instance; node k (0-based) has address k + 1 | UG-SLDVRTL Tables 14–15 |
| Virtual DR | `USER0` DR scans reach the selected node; no extra hub bit; LSB first | UG-SLDVRTL p. 21 (`device_virtual_dr_shift` example) and Figure 18 |
| Quartus Prime Pro 25.1 SLD fabric on Arria 10 | same on-wire protocol | **verified** 2026-12-11 (probe above) |

### Bridge protocol (`vjtag_bridge.sv`)

The host selects the node's virtual IR `ACCESS` (`2'b01`) once; other VIR values select a
1-bit bypass. Each register access is one 56-bit virtual DR scan, LSB first:

| Bits | Shifted in (request) | Shifted out (response to the **previous** request) |
|------|----------------------|------------------------------------------------------|
| `[31:0]` | write data | read data (0 unless `done`) |
| `[47:32]` / `[35:32]` | byte address (16 bits; `[15:8] != 0` reads 0, no access) | tag of the completed request |
| `[48]` / `[36]` | `wr` | `done`: the last request has completed |
| `[49]` / `[37]` | `go`: start an access at Update-DR | `wr` of the completed request |
| `[53:50]` / `[38]` | tag (echoed back) | `dropped`: a `go` arrived while busy and was ignored |
| `[55:54]` / `[55:40]` | 0 | marker `0xA55A` |

- A request is latched at Update-DR and handed to `clk_100` with a toggle through three
  synchroniser stages; the completion comes back with a toggle through two stages in the
  TCK domain. TCK runs only while the host clocks it, so the host clocks 8 TCK cycles in
  Run-Test/Idle after each scan.
- The host sends request scan, 8 idle TCKs and a response scan (`go = 0`) in one USB
  transfer, checks marker, `done`, tag and `wr`, and re-scans while `done = 0`.
- Simulation at 6 MHz TCK: with no idle TCK between Update-DR and the next scan the
  response shows `done = 0`; with one or more it shows the result. The access itself takes
  about 6 `clk_100` cycles (three synchroniser stages, the register read, the response).

## Heater

`heater.sv`: `LEVELS = 8` groups of `TILES = 160` tiles. Level L runs groups `0 … L-1`.

- **Tile**: a 64-bit xorshift generator (one step per clock, unique seed per tile)
  feeding a registered 27 × 27 multiplier (one DSP block) and a 512 × 40 RAM (one M20K)
  written and read at pseudo-random addresses. All tile outputs are XOR-reduced into
  `HEATER_SIG`, so synthesis keeps them.
- **Gating**: each group has its own clock control block (`altclkctrl`, global clock,
  enable latched on the falling edge). A stopped group has no clock, so level 0 adds only
  static power.
- **Size**: 1280 tiles in all = 1280 of 1518 DSP blocks and 1280 M20Ks. Measured power
  per level: see "Hardware test".

### Protection (in the FPGA, `clk_100`)

| Condition | When | Effect |
|-----------|------|--------|
| over-temperature | latched die sensor code `>= 532` (95.0 °C, parameter `TRIP_C`), at any level | trip |
| stale sensor | level ≠ 0 and no new sensor conversion for 1 s (one every 0.17 s normally), or none since configuration | trip |
| watchdog | level ≠ 0, `HEATER_WDOG` ≠ 0 and no JTAG register access for `HEATER_WDOG` seconds (30 after configuration) | trip |

A trip sets the level to 0 in the same cycle and latches the cause; level writes are
ignored until the host clears it (`HEATER_CTRL[8]`, `fpga1768 --jtag heater clear`). If the
condition is still present, the latch sets again at once. The level is 0 after
configuration. The watchdog makes sure that a host program that dies does not leave the
heater running; `i2c sensors --watch` keeps it alive.

## Pins used

| Signal | Pin | I/O standard | Notes |
|--------|-----|--------------|-------|
| `clk_100` | `AP20` | 1.8 V | 100 MHz board oscillator |
| `i2c1_sda` / `i2c1_scl` | `L20` / `K20` | 1.8 V, open drain, 8 mA, slow slew | bus 1 (verified with project 06) |
| `i2c2_sda` / `i2c2_scl` | `K21` / `J23` | 1.8 V, open drain, 8 mA, slow slew | bus 2 (verified with project 06) |
| `led[8:0]` | `AL18 AK18 AK16 AK17 AJ16 AH17 AJ18 AH18 AM17` | 1.8 V | `led[0]` heartbeat (about 0.75 Hz); `led[1..8]` heater groups running; all of `led[1..8]` blink (about 3 Hz) while tripped |
| JTAG | dedicated pins | — | through the SLD hub; no user pins |

No PCIe pins are used; the transceiver channels stay unused.

## Build

From the repository root:

```powershell
. .\scripts\env.ps1
.\scripts\build.ps1 -Project projects\08_jtag_i2c\jtag_i2c.qpf
```

Regenerate the IP variants (only after changing a parameter in `make_ip.ps1`):

```powershell
. ..\..\scripts\env.ps1
.\make_ip.ps1        # ip-deploy vjtag, temp_sense, heater_clkctrl; quartus_ipgenerate
```

## Simulation

```powershell
. ..\..\scripts\env.ps1
.\sim\run_sim.ps1
```

`sim/tb_jtag_i2c.sv` (Questa 2024.1):

- **Part A**: the I2C tests of project 06 unchanged (100 kHz read, clock stretching, NACK,
  write-free scan probe, paged read, 28-byte read, write path, SCL timeout, abort with bus
  clear, bus isolation) on the register bus.
- **Part B**: the bridge, driven by a TCK-level model of the Virtual JTAG node signals
  (`tck`, `tdi`, `ir_in`, `virtual_state_cdr/sdr/udr`) at 6 MHz. Identity registers and
  an I2C read through JTAG; marker, tag and `done`; `done = 0` when the host scans without
  idle clocks, then the result; `dropped` when a `go` arrives while busy; out-of-range
  addresses; 1-bit bypass for other VIR values.
- **Part C**: the heater with 3 levels × 4 tiles and scaled timing. Group clocks run only
  for enabled groups; `HEATER_SIG` changes only for those; level clamping; trip at code
  532 but not 531; trip latch, level writes ignored, clear, immediate re-trip while still
  hot; stale-sensor trip (only with the heater on); watchdog trip and `WDOG = 0`.

Result 2026-12-11: `==== PASSED: 0 failure(s)`.

`sim/heater_clkctrl_model.sv` stands in for the clock control IP (enable latched on the
falling edge, as configured). The Virtual JTAG IP itself, the SLD hub and the temperature
sensor are not simulated.

## Program and test

From the repository root:

```powershell
. .\scripts\env.ps1
quartus_pgm -m jtag -o "p;projects\08_jtag_i2c\output_files\jtag_i2c.sof"   # volatile
sc.exe stop JTAGServer                                     # elevated: free the FT232H
host\build\fpga1768.exe --jtag probe
host\build\fpga1768.exe --jtag i2c status
host\build\fpga1768.exe --jtag i2c scan 2 20 77           # skip 0x1F, see project 06
host\build\fpga1768.exe --jtag i2c sensors
host\build\fpga1768.exe --jtag heater 1
host\build\fpga1768.exe --jtag i2c sensors --watch 1 --csv heater.csv
```

- The Quartus JTAG server (`jtagd`; on this Windows host the auto-start service
  `JTAGServer`) holds the FT232H while it runs. Stop it before using `--jtag`;
  `jtagconfig` and `quartus_pgm` start it again. The tool says so when it cannot open the
  device.
- Volatile load. A power cycle returns the card to its flash image.
- `i2c sensors` without `--watch` exits with code 4 when a device (for example the
  LM25066) does not answer; the values it could read are still printed.
- No warm reboot is needed (there is no PCIe link).

## Expected observation

- `led[0]` blinks once the `.sof` is loaded; `led[1..8]` are off (level 0).
- `probe`: IDCODE `0x02E060DD`, SLD hub with one node, node ID `0x08` (Virtual JTAG),
  SHELL_ID `0x4A323038`, CAPS `0x00000022 (I2C HEATER)`, counter changing, temperature
  plausible, I2C idle, heater level 0 with no trip.
- `i2c status`: all four lines high — **if** the riser board powers the bus 2 pull-ups
  (bus 2 is reported to be powered from the PCIe 3.3 V rail; `unknown` on the riser). If
  `STATUS[19:16]` shows a line low, do not scan; measure first.
- `heater N`: `led[1..N]` on, `SIG` shows N groups changing, die temperature and the
  MP2953B core current rise with N (about 1.8 A per level on the tested card).
- Over-temperature: at 95 °C the heater switches off by itself, `led[1..8]` blink, `heater
  status` reports `over-temperature`.

## If it fails

| Symptom | Likely cause |
|---------|--------------|
| `Cannot open the FT232H` | the Quartus JTAG server holds it: `sc stop JTAGServer` (elevated) |
| `IDCODE reads 0xFFFFFFFF` | card unpowered, or the FT232H latched after an aborted programmer run (full power cycle, [jtag.md](../../docs/hardware/jtag.md)) |
| `no SLD hub` / no Virtual JTAG node | the `.sof` is not loaded (the flash image has no hub), or the hub protocol differs from the documented one (record HUB_INFO) |
| `node answers without the 08 bridge marker` | another design with a Virtual JTAG node is loaded, or a bit-order problem |
| `bad response … done 0` | TCK too fast for the response path, or `clk_100` not running; try `--tck 1e6` |
| `LM25066 … no answer` | seen on the second card (2026-12-11/14, 12 V through a PCIe riser): cause `unknown`. The other sensors and the MP2953B telemetry still work |
| `led[0]` dark after programming | the design did not start (opening the FT232H does not reconfigure the FPGA: verified 2026-12-11) |
| heater trips with `stale-sensor` | the temperature sensor stopped converting: do not override |
| heater trips with `watchdog` | no register access for `HEATER_WDOG` seconds: run `i2c sensors --watch 1` while heating |

## Thermal and power warning

The heater exists to load the card on purpose. Keep the fan on the heatsink, raise the
level one step at a time, and watch the die temperature and the supply current. The
hardware trip at 95 °C is a last resort, not a test point: stop well before it unless the
trip itself is being tested. Without airflow the die reached 130 °C with a 15 W design
(project 05, 2026-11-19).

## Quick test with the release

For checking a card (JTAG, sensors, cooling) without building anything. Needs the card on
12 V (PCIe slot or riser with an external supply), a USB cable to the on-board FT232H, the
Quartus Programmer (any edition with Arria 10 support, plus the
[FT232H JTAG plugin](../../docs/toolchain/onboard-usb-blaster.md)) for the load, and the
FTDI D2XX driver (`ftd2xx.dll`, installed with the plugin's driver) for the host tool.

1. Download `jtag_i2c.sof` and `fpga1768-win64.zip` from the release
   [`08_jtag_i2c-v1`](https://github.com/flufy3d/MS-FPGA1768-Hardware-Lab/releases/tag/08_jtag_i2c-v1)
   and check the SHA-256 given there. Unzip; keep `profiles\` next to `fpga1768.exe`.
2. `jtagconfig` must show `02E060DD`. Load (volatile, about 6 minutes at the plugin's TCK):
   `quartus_pgm -m jtag -o "p;jtag_i2c.sof"`. `led[0]` starts to blink.
3. Free the FT232H: `sc stop JTAGServer` (elevated).
4. `fpga1768 --jtag probe` must end with `Probe: OK`; `fpga1768 --jtag i2c sensors` prints
   the temperatures and the core regulator readings.
5. Cooling test: in one shell `fpga1768 --jtag heater 4`, then
   `fpga1768 --jtag i2c sensors --watch 1 --csv run.csv` (keeps the watchdog alive). Raise
   the level step by step and compare with the table under "Hardware test". Ctrl+C stops
   logging; the heater stops by itself 30 s later (watchdog), or at once with
   `fpga1768 --jtag heater 0`.

Each heater command opens the FT232H for its own run, so the level is set between logging
runs, not while `--watch` holds the device.

The release `.sof` is volatile only: nothing is written to the configuration flash, and a
power cycle brings back whatever image the card boots.

## Results

Build of 2026-12-11 (Quartus Prime Pro 25.1.0 Build 129, about 55 minutes on the lab PC):

| Item | Value |
|------|-------|
| Timing | **met**. `clk_100` setup slack +2.412 ns, hold +0.025 ns; `altera_reserved_tck` (33.333 ns) setup +12.325 ns, hold +0.017 ns |
| Logic | 106,728 / 427,200 ALMs (25 %), 90,109 registers |
| Memory | 1,280 / 2,713 M20K (47 %) |
| DSP | 1,280 / 1,518 (84 %) |
| Critical warnings | 48 unused RX and 48 unused TX transceiver channels; `clk_100` on the CLKUSR pin `AP20` (it is the 100 MHz board clock, inside the 100–125 MHz the calibration needs) — the same as in the other projects |
| `jtag_i2c.sof` SHA-256 | `17525B91AC586DFB49A414B4C2770830075F0DBF49C5D2A0464B3C65788478F5` |

A first build failed timing by 0.321 ns on seven paths from the heater group enables to the
clock control blocks: the enable is latched on the falling edge inside the block, so a
rising-edge register left half a cycle minus about 4 ns of clock skew. The enables are now
launched on the falling edge (`heater.sv`), which gives a full cycle.

## Hardware test

Status: **verified** 2026-12-14 on the second card (bought new; PCB marking not recorded),
card on a PCIe riser board fed by an external 12 V / 3 A supply, fan on the heatsink,
build above. Details and the raw CSV: [lab log](../../lab-log/2026-12-14-08-jtag-i2c.md).

- `probe`: IDCODE `0x02E060DD`, SLD hub v1 with one Virtual JTAG node, SHELL_ID, CAPS,
  counter, temperature, I2C and heater all `ok`. One register access takes about 0.1 ms
  at 6 MHz TCK.
- I2C bus 2 answers at `0x0C 0x40 0x4C 0x51 0x6D`; the LM25066 (`0x42`) and `0x4F` do not
  (both answered on the first card). Bus 1: `0x22`.
- Heater, each level held 2 minutes; values at the end of each step (die temperature from
  the FPGA sensor, the rest over I2C; core current and power from the MP2953B):

| Level | Die °C | TMP411 local / remote °C | Core V | Core A | Core W | VR °C | 12 V in |
|-------|--------|--------------------------|--------|--------|--------|-------|---------|
| 0 | 38.2 | 35.0 / 36.5 | 0.970 | 2.75 | 2 | 45 | 12.125 |
| 1 | 40.9 | 36.0 / 38.6 | 0.960 | 4.50 | 4 | 47 | 12.125 |
| 2 | 42.2 | 37.0 / 40.2 | 0.960 | 6.25 | 5 | 48 | 12.125 |
| 3 | 43.6 | 38.5 / 42.3 | 0.960 | 8.00 | 7 | 50 | 12.125 |
| 4 | 46.3 | 40.0 / 44.6 | 0.960 | 9.75 | 9 | 52 | 12.125 |
| 5 | 49.0 | 41.0 / 47.2 | 0.960 | 11.75 | 11 | 55 | 12.000 |
| 6 | 51.0 | 42.5 / 49.6 | 0.960 | 13.50 | 12 | 57 | 12.000 |
| 7 | 53.8 | 44.0 / 52.3 | 0.960 | 15.25 | 14 | 59 | 12.000 |
| 8 | 56.5 | 46.0 / 55.2 | 0.960 | 17.25 | 16 | 62 | 11.875 |
| 0, 2 min later | 44.3 | 41.5 / 42.4 | 0.960 | 3.50 | 3 | 52 | 12.125 |

- Each level adds about 1.8 A on the core rail (about 1.7 W); level 8 adds about 14 W.
  The die was still rising slowly at the end of each 2-minute step, so the temperatures
  are not steady-state values.
- The 12 V input was not measured (no LM25066, no power meter); the card did not brown
  out at level 8 on the 3 A supply.
- The heater ran with no trip; the over-temperature trip was not provoked on hardware
  (owner's decision, 2026-12-14). It is covered by the simulation (Part C).

## Attribution

Pins from `hardware/pinouts/csv/` of this repository. I2C master and register layout from
project 06. Device register addresses from the vendor datasheets under
`hardware/datasheets/` (TMP411, LM25066 Table 41). JTAG/SLD hub protocol: Intel
UG-SLDVRTL, the Arria 10 handbook, OpenOCD and openFPGALoader as cited above (linked from
[docs/reference/links.md](../../docs/reference/links.md)); no code copied.
