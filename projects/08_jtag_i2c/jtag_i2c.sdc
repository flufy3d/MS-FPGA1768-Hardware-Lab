# 100 MHz board oscillator U59 (AP20). Clocks the register block, the I2C
# master, the bridge's bus side and, through one clock control block per
# group (ip/heater_clkctrl.ip), the heater tiles. The gated group clocks are
# the same clock as clk_100 as far as timing analysis is concerned; Timing
# Analyzer propagates clk_100 through the clock control blocks.
create_clock -name clk_100 -period 10.000 [get_ports clk_100]

# JTAG TCK (altera_reserved_tck, the FPGA's dedicated TCK pin). 33.333 ns =
# 30 MHz, the FT232H's highest MPSSE TCK (the host uses 6 MHz by default).
# Without this line Quartus adds a 30 ns default constraint of its own after
# this file has been read, and the clock group below would match nothing.
# Quartus collections are handles: test them with get_collection_size, not
# llength (llength of a handle is always 1).
create_clock -name altera_reserved_tck -period 33.333 [get_ports altera_reserved_tck]

derive_clock_uncertainty

# TCK and clk_100 are unrelated. vjtag_bridge.sv crosses between them with
# toggle handshakes (req_sync, ack_sync) and multi-bit fields that are
# stable for several cycles of the receiving clock before they are used.
set_clock_groups -asynchronous -group [get_clocks clk_100] \
                               -group [get_clocks altera_reserved_tck]

# The Arria 10 temperature sensor runs on its own internal 1 MHz clock.
# tempout and eoc are sampled through two-stage synchronisers in
# jtag_i2c.sv, and the code is latched only after eoc has been stable for
# 128 clk_100 cycles (as in projects 03 and 06).
set_false_path -to [get_registers {ts_raw_m[*]}]
set_false_path -to [get_registers {ts_eoc_sync[0]}]

# I2C (100 kHz, open drain): inputs through two-stage synchronisers, outputs
# change at most once per quarter SCL period. Board-level timing is set by
# the pull-ups.
set_false_path -from [get_ports {i2c1_scl i2c1_sda i2c2_scl i2c2_sda}]
set_false_path -to   [get_ports {i2c1_scl i2c1_sda i2c2_scl i2c2_sda}]

# LEDs: slow outputs, no timing requirement.
set_false_path -to [get_ports {led[*]}]

# Heater signature: sampled from the gated group clocks into clk_100 through
# a two-stage synchroniser; only "does it change" matters.
set_false_path -to [get_registers {*u_heater|sig_meta[*]}]
