`default_nettype none

// --------------------------------------------------------------------------
// jtag_i2c — board telemetry and a heater load, reached over JTAG only
//
// Derived from 06_i2c_telemetry without PCIe, PR controller and persona.
// The host talks to a Virtual JTAG node (ip/vjtag.ip) through the on-board
// FT232H; vjtag_bridge.sv turns 56-bit virtual DR scans into accesses to the
// register block csr_regs.sv (clk_100 domain):
//
//   0x00 SHELL_ID 0x4A323038 ("J208")   0x04 CAPS 0x00000022 (I2C, heater)
//   0x08 CAPS2 0                        0x30 COUNTER   0x34 ACCESSES
//   0x40 ID 0x50434945                  0x50 TEMP (same fields as project 03)
//   0x60..0x94 I2C master (unchanged from project 06)
//   0xB0..0xC0 heater (heater.sv)
//
// LEDs: led[0] heartbeat (about 0.75 Hz) — shows that this image is running;
// led[1..8] heater groups running (bar); all of led[1..8] blink at about 3 Hz
// while the heater trip latch is set.
//
// I2C pads are open drain. Bus 1: SDA L20 / SCL K20; bus 2: SDA K21 /
// SCL J23 (hardware/pinouts/csv/fpga_8_I2C.csv, verified with project 06).
// --------------------------------------------------------------------------
module jtag_i2c #(
    parameter int HEATER_LEVELS = 8,
    parameter int HEATER_TILES  = 160,     // per level
    parameter int TRIP_C        = 95       // over-temperature trip, degrees C
) (
    input  wire        clk_100,        // AP20, 100 MHz board oscillator

    inout  wire        i2c1_scl,       // K20, bus 1
    inout  wire        i2c1_sda,       // L20, bus 1
    inout  wire        i2c2_scl,       // J23, bus 2
    inout  wire        i2c2_sda,       // K21, bus 2

    output wire [8:0]  led             // active high
);

    // ----------------------------------------------------------------------
    // Power-on reset (no external reset pin)
    // ----------------------------------------------------------------------
    reg [7:0] por_cnt = 8'd0;
    reg       rst     = 1'b1;
    always_ff @(posedge clk_100) begin
        if (por_cnt != 8'hFF) por_cnt <= por_cnt + 8'd1;
        rst <= (por_cnt != 8'hFF);
    end

    reg [31:0] counter = 32'd0;
    always_ff @(posedge clk_100) counter <= counter + 32'd1;

    // ----------------------------------------------------------------------
    // Internal temperature sensor (as in projects 03 and 06). One conversion
    // every 2^24 clk_100 cycles (about 0.17 s); the code is latched 128
    // cycles after eoc rises.
    // ----------------------------------------------------------------------
    wire [9:0] ts_tempout;
    wire       ts_eoc;
    reg  [23:0] ts_timer = 24'd0;
    reg         ts_reset = 1'b1;
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED" *) reg [2:0] ts_eoc_sync = 3'd0;
    reg  [9:0]  ts_raw_m = 10'd0, ts_raw = 10'd0;
    reg  [9:0]  ts_code = 10'd0;
    reg  [3:0]  ts_count = 4'd0;
    reg  [7:0]  ts_settle = 8'd0;

    always_ff @(posedge clk_100) begin
        ts_timer    <= ts_timer + 24'd1;
        ts_reset    <= (ts_timer[23:16] == 8'd0);
        ts_eoc_sync <= {ts_eoc_sync[1:0], ts_eoc};
        ts_raw_m    <= ts_tempout;
        ts_raw      <= ts_raw_m;
        if (ts_eoc_sync[2:1] == 2'b01)
            ts_settle <= 8'd128;
        else if (ts_settle != 8'd0) begin
            ts_settle <= ts_settle - 8'd1;
            if (ts_settle == 8'd1) begin
                ts_code  <= ts_raw;
                ts_count <= ts_count + 4'd1;
            end
        end
    end

    wire [31:0] temp_word = {ts_count, ts_eoc_sync[2], 1'b0, ts_raw, 6'd0, ts_code};

    temp_sense u_temp (
        .corectl (1'b1),
        .reset   (ts_reset),
        .tempout (ts_tempout),
        .eoc     (ts_eoc)
    );

    // ----------------------------------------------------------------------
    // I2C pads: open drain, inputs through two-stage synchronisers
    // ----------------------------------------------------------------------
    wire scl1_oe, sda1_oe, scl2_oe, sda2_oe;
    assign i2c1_scl = scl1_oe ? 1'b0 : 1'bz;
    assign i2c1_sda = sda1_oe ? 1'b0 : 1'bz;
    assign i2c2_scl = scl2_oe ? 1'b0 : 1'bz;
    assign i2c2_sda = sda2_oe ? 1'b0 : 1'bz;

    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED" *)
    reg [3:0] i2c_in_meta = 4'hF;
    reg [3:0] i2c_in      = 4'hF;      // {sda2, scl2, sda1, scl1}
    always_ff @(posedge clk_100) begin
        i2c_in_meta <= {i2c2_sda, i2c2_scl, i2c1_sda, i2c1_scl};
        i2c_in      <= i2c_in_meta;
    end

    // ----------------------------------------------------------------------
    // Virtual JTAG node and bridge
    // ----------------------------------------------------------------------
    wire       vj_tck, vj_tdi, vj_tdo;
    wire [1:0] vj_ir_in;
    wire       vj_cdr, vj_sdr, vj_udr;

    vjtag u_vjtag (
        .tdi                (vj_tdi),
        .tdo                (vj_tdo),
        .ir_in              (vj_ir_in),
        .ir_out             (vj_ir_in),    // VIR capture reads back the VIR
        .virtual_state_cdr  (vj_cdr),
        .virtual_state_sdr  (vj_sdr),
        .virtual_state_e1dr (),
        .virtual_state_pdr  (),
        .virtual_state_e2dr (),
        .virtual_state_udr  (vj_udr),
        .virtual_state_cir  (),
        .virtual_state_uir  (),
        .tck                (vj_tck)
    );

    wire [7:0]  bus_addr;
    wire        bus_read, bus_write, bus_rvalid, bus_access;
    wire [31:0] bus_wdata, bus_rdata;

    vjtag_bridge u_bridge (
        .tck               (vj_tck),
        .tdi               (vj_tdi),
        .tdo               (vj_tdo),
        .ir_in             (vj_ir_in),
        .vs_cdr            (vj_cdr),
        .vs_sdr            (vj_sdr),
        .vs_udr            (vj_udr),
        .clk               (clk_100),
        .rst               (rst),
        .bus_address       (bus_addr),
        .bus_read          (bus_read),
        .bus_write         (bus_write),
        .bus_writedata     (bus_wdata),
        .bus_readdata      (bus_rdata),
        .bus_readdatavalid (bus_rvalid),
        .access            (bus_access)
    );

    reg [31:0] accesses = 32'd0;
    always_ff @(posedge clk_100) if (bus_access) accesses <= accesses + 32'd1;

    // ----------------------------------------------------------------------
    // Register block, I2C master, heater
    // ----------------------------------------------------------------------
    wire         i2c_start, i2c_abort, i2c_bus, i2c_rw, i2c_no_reg, i2c_page_en;
    wire [6:0]   i2c_addr;
    wire [7:0]   i2c_reg, i2c_page, i2c_bytes, rbuf_data;
    wire [5:0]   i2c_len;
    wire [15:0]  i2c_div;
    wire [223:0] i2c_wbuf;
    wire         rbuf_we;
    wire [4:0]   rbuf_idx;
    wire         i2c_busy, i2c_done, i2c_ack_error, i2c_timeout, i2c_aborted;

    wire         h_ctrl_we, h_wdog_we;
    wire [31:0]  h_wdata, h_ctrl, h_status, h_limit, h_wdog, h_sig;

    csr_regs u_regs (
        .clk            (clk_100),
        .rst            (rst),
        .address        (bus_addr),
        .read           (bus_read),
        .write          (bus_write),
        .writedata      (bus_wdata),
        .readdata       (bus_rdata),
        .readdatavalid  (bus_rvalid),
        .counter        (counter),
        .accesses       (accesses),
        .temp           (temp_word),
        .heater_ctrl_we (h_ctrl_we),
        .heater_wdog_we (h_wdog_we),
        .heater_wdata   (h_wdata),
        .heater_ctrl    (h_ctrl),
        .heater_status  (h_status),
        .heater_limit   (h_limit),
        .heater_wdog    (h_wdog),
        .heater_sig     (h_sig),
        .i2c_start      (i2c_start),
        .i2c_abort      (i2c_abort),
        .i2c_bus        (i2c_bus),
        .i2c_rw         (i2c_rw),
        .i2c_no_reg     (i2c_no_reg),
        .i2c_addr       (i2c_addr),
        .i2c_reg        (i2c_reg),
        .i2c_page_en    (i2c_page_en),
        .i2c_page       (i2c_page),
        .i2c_len        (i2c_len),
        .i2c_div        (i2c_div),
        .i2c_wbuf       (i2c_wbuf),
        .i2c_rbuf_we    (rbuf_we),
        .i2c_rbuf_idx   (rbuf_idx),
        .i2c_rbuf_data  (rbuf_data),
        .i2c_busy       (i2c_busy),
        .i2c_done       (i2c_done),
        .i2c_ack_error  (i2c_ack_error),
        .i2c_timeout    (i2c_timeout),
        .i2c_aborted    (i2c_aborted),
        .i2c_bytes      (i2c_bytes),
        .i2c_lines      (i2c_in)
    );

    i2c_master u_i2c (
        .clk       (clk_100),
        .rst       (rst),
        .start     (i2c_start),
        .abort     (i2c_abort),
        .bus       (i2c_bus),
        .rw        (i2c_rw),
        .no_reg    (i2c_no_reg),
        .addr      (i2c_addr),
        .reg_byte  (i2c_reg),
        .page_en   (i2c_page_en),
        .page      (i2c_page),
        .len       (i2c_len),
        .div       (i2c_div),
        .wbuf      (i2c_wbuf),
        .rbuf_we   (rbuf_we),
        .rbuf_idx  (rbuf_idx),
        .rbuf_data (rbuf_data),
        .busy      (i2c_busy),
        .done      (i2c_done),
        .ack_error (i2c_ack_error),
        .timeout   (i2c_timeout),
        .aborted   (i2c_aborted),
        .bytes     (i2c_bytes),
        .scl1_in   (i2c_in[0]),
        .sda1_in   (i2c_in[1]),
        .scl2_in   (i2c_in[2]),
        .sda2_in   (i2c_in[3]),
        .scl1_oe   (scl1_oe),
        .sda1_oe   (sda1_oe),
        .scl2_oe   (scl2_oe),
        .sda2_oe   (sda2_oe)
    );

    heater #(
        .LEVELS (HEATER_LEVELS),
        .TILES  (HEATER_TILES),
        .TRIP_C (TRIP_C)
    ) u_heater (
        .clk         (clk_100),
        .rst         (rst),
        .ctrl_we     (h_ctrl_we),
        .wdog_we     (h_wdog_we),
        .wdata       (h_wdata),
        .access      (bus_access),
        .ts_code     (ts_code),
        .ts_count    (ts_count),
        .ctrl_word   (h_ctrl),
        .status_word (h_status),
        .limit_word  (h_limit),
        .wdog_word   (h_wdog),
        .sig_word    (h_sig)
    );

    // ----------------------------------------------------------------------
    // LEDs
    // ----------------------------------------------------------------------
    wire [3:0] level_run = h_status[7:4];
    wire       tripped   = h_status[8];
    reg  [8:0] led_q = 9'd0;
    always_ff @(posedge clk_100) begin
        led_q[0] <= counter[26];                       // 2^27 cycles per period, about 0.75 Hz
        for (int k = 1; k <= 8; k++)
            led_q[k] <= tripped ? counter[24] : (level_run >= k);
    end
    assign led = led_q;

endmodule

`default_nettype wire
