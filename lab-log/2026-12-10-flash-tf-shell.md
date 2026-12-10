# 2026-12-10 — writing TritFabric's `tf_shell` to the configuration flash

> Status: verified (write, CRC check, and boot from flash after a full power-off — see the section appended at the end)
> Source: measured on this card
> Last verified: 2026-12-10

- **Date:** 2026-12-10
- **Board:** Microsoft FPGA 1768 (Catapult v3 Longs Peak), PCB `M1003380-005`; fan on the
  heatsink
- **Host:** ASUS X99-E, i7-5820K, Windows 10 Pro 19045; card in the x8 slot, Gen3, Above 4G
  Decoding on. Driver `pcie_bar.sys` 1.1.0.0
- **Toolchain:** Quartus Prime Pro 25.1.0 Build 129 patches 0.36, on-board FT232H at
  10 MHz TCK (`msftdi.cfg`: `frequency=10000000`). All commands ran from a non-elevated
  shell
- **Goal:** make the card boot [TritFabric](https://github.com/flufy3d/TritFabric)'s
  `tf_shell` (flat PCIe + 2 x DDR4 shell with the matrix core, 175 MHz, `1172:E003`) from
  its flash, so that a power cycle no longer needs an 8-minute JTAG load followed by a warm
  reboot. Requested by the card's owner. The flash held `projects/05_ddr4` (`shell.jic`,
  written 2026-11-19); the Microsoft factory image had been gone since then.

## What was done

1. 16:22:12–16:22:32: `quartus_cpf -c -d EPCQL1024 -s 10AXF40AA -m ASx4 tf_shell.sof
   tf_shell.jic` — 20 s, 0 errors, 0 warnings, 134 217 969 bytes.
2. 16:22:51: stopped the host application that uses the card, so that nothing accesses
   BAR0 while and after the FPGA is reconfigured.
3. 16:23:06–16:31:16: `quartus_pgm -m jtag -o "p;firmware\prebuilt\Catapult_v3_sfl.sof"` —
   8 min 10 s, file checksum `0x306EFE5B`, `Configuration succeeded`, 0 errors.
4. 16:31:40–16:39:53: `quartus_pgm -m jtag -o "p;tf_shell.jic"` — 8 min 13 s, 0 errors,
   0 warnings:

   ```
   Info (213011): Using programming file .../tf_shell.jic with checksum 0xA2EADC8C for device 10AXF40AA@1
   Info (19845): Start Serial Flash Loader programming
   Info (209018): Device 1 silicon ID is 0x21
   Info (209044): Erasing ASP configuration device(s)
   Info (209023): Programming device(s)
   Info (19845): End Serial Flash Loader programming
   ```

5. 16:40:13–16:41:00: `quartus_pgm -m jtag -o "v;tf_shell.jic"` with the loader still in
   the FPGA — 47 s, `Info (209021): Performing CRC verification on device(s)`,
   `Successfully performed operation(s)`, 0 errors.
6. 16:41:19–16:49:35: `quartus_pgm -m jtag -o "p;tf_shell.sof"` (volatile, file checksum
   `0x368C43C7`) — 8 min 16 s, `Configuration succeeded`. The FPGA runs `tf_shell` again,
   as before step 3.
7. `jtagconfig` afterwards: `02E060DD  10AT115S(1|2)`. The host was **not** rebooted or
   power-cycled in this session, and BAR0 was not accessed after step 3.

## Observations

- **The write and its CRC check succeeded.** The message sequence of step 4 is the one of
  the 2026-11-19 write, and step 5 adds a check that 2026-11-19 did not have: `v;<file>.jic`
  verifies the flash through the serial flash loader in under a minute (a CRC
  verification, not a byte-for-byte read-back).
- **The previous flash content can be written back.** Converting
  `projects/05_ddr4/output_files/shell.sof` (SHA-256
  `48821F89D294E9A1888286EFB147E8507BC18EFCED1E35822A726CE11A4D7E5B`) with the command of
  step 1 gives a `.jic` with SHA-256
  `A355CA324DFAF45D5972A5CDB97E963C484624829E30D20711331463F6810A02`: exactly the file that
  was written on 2026-11-19. The flash itself was not dumped before this write (`tf_shell`
  has no flash window).
- **How to tell a healthy `quartus_pgm` from a stuck one.** With its output piped,
  `quartus_pgm` printed nothing until it exited. Five minutes into step 3 it had used
  11.5 s of CPU, 0 write operations, and its counters did not move for 25 s — which looks
  like the stuck state described in `docs/troubleshooting.md` ("11 s after 24 minutes means
  it never started"). It was healthy: the work is done by `jtagserver.exe`, whose CPU time
  grew by about 20 s per 20 s of wall time (one core busy driving the FT232H), and
  `quartus_pgm` held an established TCP connection to port 1309. `jtagserver`'s CPU time
  (`Win32_Process.KernelModeTime + UserModeTime`, readable without elevation) is the
  progress signal; the client's CPU time is not.
- `jtagconfig -n` lists no SLD nodes for `tf_shell`, and its JTAG user code is `0xFFFFFFFF`
  (assembler report), so JTAG alone cannot tell a running `tf_shell` from an unconfigured
  device.
- After steps 3–6 Windows still lists `PCI\VEN_1172&DEV_E003` as present with status OK:
  the stale device node of the configuration before step 3. As with every JTAG load on
  this host, the endpoint is usable again only after a reboot assigns its 64-bit BAR.

## Result

*(As written before the power cycle; the observation it asks for is in the appended section below.)*

**Flash written and CRC-verified; boot from flash not yet observed.** The card's
configuration flash now holds TritFabric's `tf_shell` instead of `projects/05_ddr4`. What
is still missing is the observation that counts: a full power cycle after which Windows
enumerates `1172:E003` without any JTAG operation and the TritFabric server starts on the
FPGA backend. The same conversion and write booted `projects/05_ddr4` from flash on this
card and host on 2026-11-19, and `tf_shell` copies that project's configuration settings
(`ACTIVE SERIAL X4`, 100 MHz). Append the power-cycle observation to this log when it is
made.

If the card does not come up from flash: JTAG does not depend on the flash content. Load
`tf_shell.sof` over JTAG and warm-reboot, as before.

## Artifacts

- `tf_shell.sof`, 36 930 035 bytes, SHA-256
  `BBB61CDD93FE55F5F638F7180A9E9801DDFA9B8923BCB3D5596B02FD1717EB4F` (TritFabric v1.0.0 /
  v1.1.0 release asset `tf_shell-175MHz.sof.zip`)
- `tf_shell.jic`, 134 217 969 bytes, SHA-256
  `A2C61B4FF77145A8110F7CBEB1F3C31AEA7D55CE05C970F3DCC8889E669BCDDB`
- `Catapult_v3_sfl.sof`, SHA-256
  `5BC96927EB0AB1BA50F501BC222CE854681B7FE04F1295CD719B9EE7A3BEC4B8`
- programmer logs and both `.jic` files: `E:\Projects\TritFabric\runs\fpga-flash\`
  (outside this repository)

## Appended 2026-12-10, 17:20 — power cycle: the card boots `tf_shell` from flash

1. 16:57:22: host application stopped. 16:57:30: `shutdown /s /t 120` (a full shutdown, not
   the hybrid one of the Start menu); the event log stopped at 16:59:36. The owner then cut
   the power and switched the machine on again. No JTAG operation was made after power-on.
2. Windows booted at 17:01:40. `PCI\VEN_1172&DEV_E003` arrived at 17:01:45: status OK,
   problem code 0, link Gen3 x8, driver `pcie_bar.sys` 1.1.0.0. The FT232H is present.
3. 17:05:55: TritFabric's `start_server.ps1` (automatic backend choice) started the server
   on the FPGA: BAR0 contract accepted, core clock 175 MHz, DDR4 image load 4.499 GiB with
   a read-back of 75 pieces / 295.0 MiB and 0 mismatches, die 54.4 °C.
4. 40 seeded requests through that server gave the same text as the run made on the
   JTAG-loaded image earlier the same day (40 / 40, 3,657 tokens each time).
5. 17:14: TritFabric's Gate G4 re-check on the live board (`fpga_gate_g4_verify --live --set
   all`), all PASS: shell ID `0x54460100`, 175 MHz, `DDR_STATUS 0x00000103` (both channels
   calibrated); 78 / 78 golden vectors bit-exact; DDR4 read min 33.57 GB/s over the four
   bandwidth-gated vectors, 36.47 GB/s on `lm_head` B1 (the value measured on the JTAG-loaded
   image); `OP_NOP` round trip median 3.60 us; H2D / D2H loopback bit-exact at 7.07 GB/s on
   both channels; die 57.1 → 56.5 °C.

**Result: success.** The card configures itself with `tf_shell` from its flash at power-up
and enumerates without JTAG; function and DDR4 bandwidth are those of the JTAG-loaded image.

A host-side transient, not a board effect: the 40 requests of step 4 decoded at a median
of 15.4 tok/s five minutes after power-on, against 18.7 tok/s on the JTAG-loaded image
before the flash write. The extra time was in a host step bound by memory bandwidth
(23.4 ms per token instead of 17.1). Repeated fifteen minutes after power-on, with nothing
changed on the board, the same requests gave 18.7 tok/s and 17.2 ms again, and the same
text (40 / 40).
