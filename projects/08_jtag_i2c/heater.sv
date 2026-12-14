`default_nettype none

// --------------------------------------------------------------------------
// heater — switchable dummy load with over-temperature protection
//
// LEVELS groups of TILES tiles. Each group has its own clock, gated by a
// clock control block (heater_clkctrl, altclkctrl with ena): level L runs
// groups 0..L-1, a stopped group draws static power only. A tile is a 64-bit
// xorshift generator feeding a registered 27 x 27 multiplier (one DSP block)
// and a 512 x 40 RAM (one M20K) written and read at pseudo-random addresses.
// All tile outputs are XOR-reduced into HEATER_SIG, so synthesis cannot
// remove them and the host can see that the selected groups are running.
//
// Protection (all in clk):
//   - over-temperature: the latched die sensor code (TEMP[9:0]) at or above
//     TRIP_CODE trips, whatever the level. TRIP_CODE is the smallest code
//     whose temperature (code * 693 / 1024 - 265, the vendor formula used in
//     project 03) is >= TRIP_C.
//   - stale sensor: while the level is not 0, no new sensor conversion for
//     STALE_CYCLES (or none since configuration) trips.
//   - watchdog: while the level is not 0 and WDOG != 0, WDOG seconds without
//     any register access over JTAG trip.
// A trip sets the level to 0 at once and is latched with its cause; level
// writes are ignored until the host clears it (HEATER_CTRL bit 8). If the
// condition is still present the latch sets again in the next cycle.
// The level is 0 after configuration.
//
// Registers (offsets in csr_regs.sv):
//   0xB0 CTRL    [3:0] level (write: values above LEVELS act as LEVELS;
//                ignored while tripped). Write [8] = 1: clear the trip latch
//                and set the level to 0 (the level field is ignored).
//   0xB4 STATUS  [3:0] requested level [7:4] running level [8] tripped
//                [9] cause over-temperature [10] cause stale sensor
//                [11] cause watchdog [12] over the limit now
//                [13] sensor valid (conversion within STALE_CYCLES)
//                [31:16] seconds since the last JTAG access (saturating)
//   0xB8 LIMIT   [9:0] TRIP_CODE [23:16] TRIP_C [31:24] LEVELS
//   0xBC WDOG    [15:0] watchdog seconds, 0 = off (reset WDOG_DEFAULT)
//   0xC0 SIG     4 bits per group (group g at [4g+3:4g]), sampled in clk
// --------------------------------------------------------------------------
module heater #(
    parameter int LEVELS       = 8,            // 1..8
    parameter int TILES        = 160,          // per level, multiple of 4
    parameter int TRIP_C       = 95,           // degrees C
    parameter int CLK_HZ       = 100_000_000,
    parameter int STALE_CYCLES = 100_000_000,  // 1 s at 100 MHz
    parameter int WDOG_DEFAULT = 30            // seconds
) (
    input  wire        clk,
    input  wire        rst,

    // From csr_regs
    input  wire        ctrl_we,
    input  wire        wdog_we,
    input  wire [31:0] wdata,
    input  wire        access,          // completed JTAG register access

    // Die temperature sensor (clk domain, from the top level)
    input  wire [9:0]  ts_code,
    input  wire [3:0]  ts_count,

    output wire [31:0] ctrl_word,
    output wire [31:0] status_word,
    output wire [31:0] limit_word,
    output wire [31:0] wdog_word,
    output wire [31:0] sig_word
);

    localparam int TRIP_CODE_I = ((TRIP_C + 265) * 1024 + 692) / 693;
    localparam [9:0] TRIP_CODE = TRIP_CODE_I[9:0];

    // ---------------------------------------------------------------------
    // Sensor freshness
    // ---------------------------------------------------------------------
    reg [3:0]  ts_count_q = 4'd0;
    reg        ts_seen    = 1'b0;
    reg [31:0] stale_cnt  = 32'd0;
    wire       ts_valid   = ts_seen && (stale_cnt < STALE_CYCLES);
    wire       over_now   = ts_valid && (ts_code >= TRIP_CODE);

    always_ff @(posedge clk) begin
        ts_count_q <= ts_count;
        if (ts_count != ts_count_q) begin
            ts_seen   <= 1'b1;
            stale_cnt <= 32'd0;
        end else if (stale_cnt != 32'hFFFF_FFFF)
            stale_cnt <= stale_cnt + 32'd1;
    end

    // ---------------------------------------------------------------------
    // Watchdog: seconds since the last access
    // ---------------------------------------------------------------------
    reg [31:0] presc    = 32'd0;
    reg [15:0] idle_sec = 16'd0;
    reg [15:0] wdog     = WDOG_DEFAULT[15:0];

    always_ff @(posedge clk) begin
        if (rst || access) begin
            presc    <= 32'd0;
            idle_sec <= 16'd0;
        end else if (presc == CLK_HZ - 1) begin
            presc <= 32'd0;
            if (idle_sec != 16'hFFFF) idle_sec <= idle_sec + 16'd1;
        end else
            presc <= presc + 32'd1;

        if (rst)
            wdog <= WDOG_DEFAULT[15:0];
        else if (wdog_we)
            wdog <= wdata[15:0];
    end

    // ---------------------------------------------------------------------
    // Level and trip latch
    // ---------------------------------------------------------------------
    reg [3:0] level      = 4'd0;
    reg       tripped    = 1'b0;
    reg       c_over     = 1'b0, c_stale = 1'b0, c_wdog = 1'b0;

    wire stale_trip = (level != 4'd0) && !ts_valid;
    wire wdog_trip  = (level != 4'd0) && (wdog != 16'd0) && (idle_sec >= wdog);

    always_ff @(posedge clk) begin
        if (rst) begin
            level   <= 4'd0;
            tripped <= 1'b0;
            c_over  <= 1'b0; c_stale <= 1'b0; c_wdog <= 1'b0;
        end else begin
            if (ctrl_we && wdata[8]) begin
                tripped <= 1'b0;
                c_over  <= 1'b0; c_stale <= 1'b0; c_wdog <= 1'b0;
                level   <= 4'd0;
            end else if (ctrl_we && !tripped)
                level <= (wdata[3:0] > LEVELS) ? 4'(LEVELS) : wdata[3:0];

            // A trip wins over a level write in the same cycle.
            if (over_now || stale_trip || wdog_trip) begin
                tripped <= 1'b1;
                level   <= 4'd0;
                if (over_now)   c_over  <= 1'b1;
                if (stale_trip) c_stale <= 1'b1;
                if (wdog_trip)  c_wdog  <= 1'b1;
            end
        end
    end

    // Group enables for the clock control blocks, launched on the FALLING
    // edge of clk. The clock control block latches ena on the falling edge
    // of its input clock (ENA_REGISTER_MODE 1), and its input is clk_100
    // before the global buffer, about 4 ns earlier than the clock of a core
    // register. From a rising-edge register the path had half a period and
    // failed setup by up to 0.32 ns (build of 2026-12-11); from a
    // falling-edge register it has a full period.
    reg [LEVELS-1:0] ena = '0;
    reg [3:0]        level_run = 4'd0;
    always_ff @(negedge clk) begin
        for (int l = 0; l < LEVELS; l++)
            ena[l] <= !rst && !tripped && (level > l);
    end
    always_ff @(posedge clk) begin
        level_run <= 4'd0;
        for (int l = 0; l < LEVELS; l++)
            if (ena[l]) level_run <= 4'(l + 1);
    end

    assign ctrl_word   = {28'd0, level};
    assign status_word = {idle_sec, 2'b00, ts_valid, over_now, c_wdog, c_stale,
                          c_over, tripped, level_run, level};
    assign limit_word  = {8'(LEVELS), 8'(TRIP_C), 6'd0, TRIP_CODE};
    assign wdog_word   = {16'd0, wdog};

    // ---------------------------------------------------------------------
    // Groups of tiles, one gated clock each
    // ---------------------------------------------------------------------
    localparam int Q = TILES / 4;
    wire [4*LEVELS-1:0] gsig;

    genvar l, t;
    generate
        for (l = 0; l < LEVELS; l++) begin : g_level
            wire gclk;
            heater_clkctrl u_gate (
                .inclk  (clk),
                .ena    (ena[l]),
                .outclk (gclk)
            );

            wire [TILES-1:0] tout;
            for (t = 0; t < TILES; t++) begin : g_tile
                heater_tile #(
                    .SEED(64'h9E3779B97F4A7C15 * 64'(l * TILES + t + 1))
                ) u_tile (
                    .clk (gclk),
                    .out (tout[t])
                );
            end

            reg [3:0] lsig = 4'd0;
            always_ff @(posedge gclk)
                for (int k = 0; k < 4; k++)
                    lsig[k] <= ^tout[k*Q +: Q];
            assign gsig[4*l +: 4] = lsig;
        end
    endgenerate

    // SIG into clk: the bits change only while a group runs; a torn sample
    // is harmless (the host only checks that SIG changes).
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED" *)
    reg [4*LEVELS-1:0] sig_meta = '0;
    reg [4*LEVELS-1:0] sig_q    = '0;
    always_ff @(posedge clk) begin
        sig_meta <= gsig;
        sig_q    <= sig_meta;
    end
    assign sig_word = 32'(sig_q);

endmodule

// --------------------------------------------------------------------------
// heater_tile — one DSP block, one M20K and a 64-bit xorshift generator
// --------------------------------------------------------------------------
module heater_tile #(
    parameter [63:0] SEED = 64'h1
) (
    input  wire clk,
    output reg  out
);
    // xorshift64 (13, 7, 17), one step per clock. SEED is non-zero and
    // differs per tile, so no two tiles are equivalent registers.
    reg  [63:0] x = SEED;
    wire [63:0] a = x ^ (x << 13);
    wire [63:0] b = a ^ (a >> 7);
    wire [63:0] c = b ^ (b << 17);

    reg  [26:0] ma = 27'd0, mb = 27'd0;
    reg  [53:0] p  = 54'd0;

    (* ramstyle = "M20K, no_rw_check" *) reg [39:0] mem [0:511];
    reg  [39:0] q = 40'd0;

    // Zero contents at configuration (also keeps simulation free of X).
    // Plain always (not always_ff): the initial block also writes mem.
    initial for (int i = 0; i < 512; i++) mem[i] = 40'd0;

    always @(posedge clk) begin
        x  <= c;
        ma <= x[26:0];
        mb <= x[53:27];
        p  <= ma * mb;
        mem[x[8:0]] <= x[63:24];
        q  <= mem[x[17:9]];
        out <= (^p) ^ (^q);
    end
endmodule

`default_nettype wire
