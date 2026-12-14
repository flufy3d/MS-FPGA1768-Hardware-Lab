// --------------------------------------------------------------------------
// tb_jtag_i2c — vjtag_bridge + csr_regs + i2c_master + heater
//
// Part A: the I2C tests of project 06 (tb_i2c.sv), driven directly on the
//         register bus, against the same behavioural targets:
//         bus 1: 0x22 (paged, like the DS250DF810 retimer);
//         bus 2: 0x4C (TMP411-like), 0x42 (LM25066-like, stretches SCL 3 us).
// Part B: the virtual JTAG bridge. A TCK-level model of the sld_virtual_jtag
//         node signals (tck, tdi, ir_in, virtual_state_cdr/sdr/udr) shifts
//         56-bit DRs LSB first, as the host does. Identity registers, an I2C
//         read through JTAG, response marker / tag / done, done = 0 when the
//         host scans too early, dropped requests, out-of-range addresses,
//         the bypass DR of other IR values.
// Part C: the heater, through JTAG: levels and clamping, gated group clocks,
//         SIG, over-temperature trip / latch / clear / re-trip, stale sensor,
//         watchdog.
//
// Scaled parameters (simulation only): heater 3 levels x 4 tiles, one
// "second" = 1000 clk cycles, stale sensor after 2000 cycles.
// --------------------------------------------------------------------------
`timescale 1ns/1ps
module tb_jtag_i2c;
    // ---- clock / reset ----
    reg clk = 0, rst = 1;
    always #5 clk = ~clk;          // 100 MHz

    // ---- buses with pull-ups ----
    tri1 scl1, sda1, scl2, sda2;
    reg  hold_scl1 = 1'b0;
    assign scl1 = hold_scl1 ? 1'b0 : 1'bz;

    // ---- register bus: direct (part A) or through the bridge (B, C) ----
    reg         via_jtag = 1'b0;
    reg  [7:0]  av_addr = 0;
    reg         av_read = 0, av_write = 0;
    reg  [31:0] av_wdata = 0;
    wire [31:0] av_rdata;
    wire        av_rvalid;

    wire [7:0]  b_addr;
    wire        b_read, b_write, b_access;
    wire [31:0] b_wdata;

    wire [7:0]  m_addr  = via_jtag ? b_addr  : av_addr;
    wire        m_read  = via_jtag ? b_read  : av_read;
    wire        m_write = via_jtag ? b_write : av_write;
    wire [31:0] m_wdata = via_jtag ? b_wdata : av_wdata;

    // ---- virtual JTAG node model ----
    reg        tck = 0, tdi = 0;
    reg  [1:0] ir_in = 2'b01;
    reg        vs_cdr = 0, vs_sdr = 0, vs_udr = 0;
    wire       tdo;
    localparam real TCK_HALF = 83.333;   // 6 MHz

    vjtag_bridge u_bridge (
        .tck(tck), .tdi(tdi), .tdo(tdo), .ir_in(ir_in),
        .vs_cdr(vs_cdr), .vs_sdr(vs_sdr), .vs_udr(vs_udr),
        .clk(clk), .rst(rst),
        .bus_address(b_addr), .bus_read(b_read), .bus_write(b_write),
        .bus_writedata(b_wdata), .bus_readdata(av_rdata),
        .bus_readdatavalid(av_rvalid), .access(b_access)
    );

    // ---- I2C master + registers ----
    wire        i2c_start, i2c_abort, i2c_bus, i2c_rw, i2c_no_reg, i2c_page_en;
    wire [6:0]  i2c_addr;
    wire [7:0]  i2c_reg, i2c_page;
    wire [5:0]  i2c_len;
    wire [15:0] i2c_div;
    wire [223:0] i2c_wbuf;
    wire        rbuf_we;
    wire [4:0]  rbuf_idx;
    wire [7:0]  rbuf_data, i2c_bytes;
    wire        busy, done, ack_error, timeout, aborted;
    wire        scl1_oe, sda1_oe, scl2_oe, sda2_oe;

    wire        h_ctrl_we, h_wdog_we;
    wire [31:0] h_wdata, h_ctrl, h_status, h_limit, h_wdog, h_sig;

    reg  [9:0]  ts_code  = 10'd400;      // 12.6 degC
    reg  [3:0]  ts_count = 4'd0;
    reg         ts_freeze = 1'b0;
    always begin
        #5000;                           // a "conversion" every 500 cycles
        if (!ts_freeze) ts_count = ts_count + 4'd1;
    end

    reg [1:0] s_scl1, s_sda1, s_scl2, s_sda2;
    always @(posedge clk) begin
        s_scl1 <= {s_scl1[0], scl1 !== 1'b0};
        s_sda1 <= {s_sda1[0], sda1 !== 1'b0};
        s_scl2 <= {s_scl2[0], scl2 !== 1'b0};
        s_sda2 <= {s_sda2[0], sda2 !== 1'b0};
    end
    assign scl1 = scl1_oe ? 1'b0 : 1'bz;
    assign sda1 = sda1_oe ? 1'b0 : 1'bz;
    assign scl2 = scl2_oe ? 1'b0 : 1'bz;
    assign sda2 = sda2_oe ? 1'b0 : 1'bz;

    reg [31:0] n_access = 0;
    always @(posedge clk) if (b_access) n_access <= n_access + 1;

    csr_regs u_regs (
        .clk(clk), .rst(rst),
        .address(m_addr), .read(m_read), .write(m_write),
        .writedata(m_wdata), .readdata(av_rdata), .readdatavalid(av_rvalid),
        .counter(32'h12345678), .accesses(n_access), .temp({4'd0, 18'd0, ts_code}),
        .heater_ctrl_we(h_ctrl_we), .heater_wdog_we(h_wdog_we), .heater_wdata(h_wdata),
        .heater_ctrl(h_ctrl), .heater_status(h_status), .heater_limit(h_limit),
        .heater_wdog(h_wdog), .heater_sig(h_sig),
        .i2c_start(i2c_start), .i2c_abort(i2c_abort), .i2c_bus(i2c_bus),
        .i2c_rw(i2c_rw), .i2c_no_reg(i2c_no_reg), .i2c_addr(i2c_addr),
        .i2c_reg(i2c_reg), .i2c_page_en(i2c_page_en), .i2c_page(i2c_page),
        .i2c_len(i2c_len), .i2c_div(i2c_div), .i2c_wbuf(i2c_wbuf),
        .i2c_rbuf_we(rbuf_we), .i2c_rbuf_idx(rbuf_idx), .i2c_rbuf_data(rbuf_data),
        .i2c_busy(busy), .i2c_done(done), .i2c_ack_error(ack_error),
        .i2c_timeout(timeout), .i2c_aborted(aborted), .i2c_bytes(i2c_bytes),
        .i2c_lines({s_sda2[1], s_scl2[1], s_sda1[1], s_scl1[1]})
    );

    i2c_master #(.TIMEOUT_CYCLES(20_000)) u_i2c (
        .clk(clk), .rst(rst),
        .start(i2c_start), .abort(i2c_abort), .bus(i2c_bus), .rw(i2c_rw),
        .no_reg(i2c_no_reg), .addr(i2c_addr), .reg_byte(i2c_reg),
        .page_en(i2c_page_en), .page(i2c_page), .len(i2c_len), .div(i2c_div),
        .wbuf(i2c_wbuf), .rbuf_we(rbuf_we), .rbuf_idx(rbuf_idx), .rbuf_data(rbuf_data),
        .busy(busy), .done(done), .ack_error(ack_error), .timeout(timeout),
        .aborted(aborted), .bytes(i2c_bytes),
        .scl1_in(s_scl1[1]), .sda1_in(s_sda1[1]),
        .scl2_in(s_scl2[1]), .sda2_in(s_sda2[1]),
        .scl1_oe(scl1_oe), .sda1_oe(sda1_oe),
        .scl2_oe(scl2_oe), .sda2_oe(sda2_oe)
    );

    heater #(
        .LEVELS(3), .TILES(4), .TRIP_C(95),
        .CLK_HZ(1000), .STALE_CYCLES(2000), .WDOG_DEFAULT(30)
    ) u_heater (
        .clk(clk), .rst(rst),
        .ctrl_we(h_ctrl_we), .wdog_we(h_wdog_we), .wdata(h_wdata),
        .access(b_access), .ts_code(ts_code), .ts_count(ts_count),
        .ctrl_word(h_ctrl), .status_word(h_status), .limit_word(h_limit),
        .wdog_word(h_wdog), .sig_word(h_sig)
    );

    // ---- targets ----
    i2c_slave_model #(.ADDR(7'h22))                    t_retimer (.scl(scl1), .sda(sda1));
    i2c_slave_model #(.ADDR(7'h4C))                    t_tmp411  (.scl(scl2), .sda(sda2));
    i2c_slave_model #(.ADDR(7'h42), .STRETCH_NS(3000)) t_lm25066 (.scl(scl2), .sda(sda2));

    // ---- bus isolation monitor (as in project 06) ----
    int iso_errors = 0;
    bit saw_clear = 0;
    always @(posedge clk) if (u_i2c.st == u_i2c.S_CLEAR) saw_clear = 1;
    always @(posedge clk) if (!rst && busy) begin
        if (u_i2c.bus_q == 1'b1 && (scl1_oe || sda1_oe)) iso_errors++;
        if (u_i2c.bus_q == 1'b0 && (scl2_oe || sda2_oe)) iso_errors++;
    end

    // ---- heater group clock edge counters ----
    int gclk_edges [0:2];
    initial foreach (gclk_edges[i]) gclk_edges[i] = 0;
    always @(posedge u_heater.g_level[0].gclk) gclk_edges[0]++;
    always @(posedge u_heater.g_level[1].gclk) gclk_edges[1]++;
    always @(posedge u_heater.g_level[2].gclk) gclk_edges[2]++;

    // ---- register offsets ----
    localparam [7:0] R_SHELL_ID = 8'h00, R_CAPS = 8'h04, R_CAPS2 = 8'h08,
                     R_COUNTER = 8'h30, R_ACCESSES = 8'h34, R_ID = 8'h40, R_TEMP = 8'h50,
                     R_CTRL = 8'h60, R_ADDR = 8'h64, R_PAGE = 8'h68,
                     R_REG = 8'h6C, R_LEN = 8'h70, R_DATA = 8'h74,
                     R_STATUS = 8'h90, R_DIV = 8'h94,
                     R_H_CTRL = 8'hB0, R_H_STATUS = 8'hB4, R_H_LIMIT = 8'hB8,
                     R_H_WDOG = 8'hBC, R_H_SIG = 8'hC0;
    localparam [31:0] C_START = 32'h1, C_BUS2 = 32'h2, C_READ = 32'h4,
                      C_ABORT = 32'h8, C_NOREG = 32'h10;

    int failures = 0;

    task automatic check(input string what, input logic [31:0] got, input logic [31:0] exp);
        if (got !== exp) begin
            $display("FAIL %s: got 0x%08h expected 0x%08h", what, got, exp);
            failures++;
        end else
            $display("ok   %s = 0x%08h", what, got);
    endtask

    // ------------------------------------------------------------------
    // JTAG model. One rising TCK edge per JTAG state visited; the
    // virtual_state_* signals are high during the edge of their state.
    // ------------------------------------------------------------------
    task automatic tck_edge();
        #(TCK_HALF) tck = 1'b1;
        #(TCK_HALF) tck = 1'b0;
    endtask

    // Select-DR, Capture-DR, Shift-DR x 56, Exit1-DR, Update-DR, then
    // `idle` edges in Run-Test/Idle. Returns the captured DR.
    task automatic vdr_scan(input [55:0] din, output [55:0] dout, input int idle = 8,
                            input int len = 56);
        dout = '0;
        tck_edge();                                   // Select-DR-Scan
        vs_cdr = 1'b1; tck_edge(); vs_cdr = 1'b0;     // Capture-DR
        vs_sdr = 1'b1;
        for (int i = 0; i < len; i++) begin
            tdi = din[i];
            dout[i] = tdo;                            // TDO valid before the edge
            tck_edge();
        end
        vs_sdr = 1'b0;
        tck_edge();                                   // Exit1-DR
        vs_udr = 1'b1; tck_edge(); vs_udr = 1'b0;     // Update-DR
        repeat (idle) tck_edge();                     // Run-Test/Idle
    endtask

    function automatic [55:0] req(input bit go, input bit w, input [15:0] a,
                                  input [31:0] d, input [3:0] tag);
        req = {2'b00, tag, go, w, a, d};
    endfunction

    bit [3:0] tag_n = 4'd0;
    int jtag_errors = 0;

    // One access: request scan, then response scans (go = 0) until done.
    task automatic jtag_access(input bit w, input [15:0] a, input [31:0] d,
                               output [31:0] q);
        bit [55:0] r;
        int tries;
        tag_n++;
        vdr_scan(req(1'b1, w, a, d, tag_n), r);
        tries = 0;
        do begin
            vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r);
            tries++;
        end while (!r[36] && tries < 20);
        if (r[55:40] != 16'hA55A || !r[36] || r[35:32] != tag_n || r[37] != w) begin
            $display("FAIL jtag access a=0x%04h: response 0x%014h (tag %0d)", a, r, tag_n);
            jtag_errors++;
        end
        q = r[31:0];
    endtask

    // ---- register access, direct or through JTAG ----
    task automatic wr(input [7:0] a, input [31:0] d);
        logic [31:0] q;
        if (via_jtag) jtag_access(1'b1, {8'd0, a}, d, q);
        else begin
            @(posedge clk);
            av_addr <= a; av_wdata <= d; av_write <= 1'b1;
            @(posedge clk);
            av_write <= 1'b0;
        end
    endtask

    task automatic rd(input [7:0] a, output [31:0] d);
        if (via_jtag) jtag_access(1'b0, {8'd0, a}, 32'd0, d);
        else begin
            @(posedge clk);
            av_addr <= a; av_read <= 1'b1;
            @(posedge clk);
            av_read <= 1'b0;
            while (!av_rvalid) @(posedge clk);
            d = av_rdata;
        end
    endtask

    task automatic run(input [31:0] ctrl, output [31:0] status, input int max_us = 2000);
        int t;
        wr(R_CTRL, ctrl | C_START);
        t = 0;
        do begin
            #1000; t++;
            rd(R_STATUS, status);
        end while (!status[2] && t < max_us);
    endtask

    task automatic setup(input [6:0] a, input [7:0] r, input [5:0] n, input [8:0] pg = 0);
        wr(R_ADDR, a); wr(R_REG, r); wr(R_LEN, n); wr(R_PAGE, pg);
    endtask

    // ---- tests ----
    initial begin
        logic [31:0] v, s, sig0, sig1;
        logic [55:0] r;
        int n0, e0, e1, e2;
        repeat (10) @(posedge clk);
        rst <= 1'b0;
        repeat (10) @(posedge clk);

        // ============ Part A: register block + I2C (direct) ============
        rd(R_SHELL_ID, v); check("A SHELL_ID (J208)", v, 32'h4A323038);
        rd(R_CAPS, v);     check("A CAPS (I2C | heater)", v, 32'h00000022);
        rd(R_CAPS2, v);    check("A CAPS2", v, 32'h00000000);
        rd(R_ID, v);       check("A ID", v, 32'h50434945);
        rd(R_COUNTER, v);  check("A COUNTER", v, 32'h12345678);
        rd(R_DIV, v);      check("A SCL_DIV reset (100 kHz)", v, 32'd250);
        rd(R_STATUS, v);   check("A STATUS idle, lines high", v, 32'h000F0000);
        rd(8'hA0, v);      check("A 0xA0 unmapped (persona removed)", v, 32'h0);

        setup(7'h4C, 8'h00, 6'd1);
        run(C_BUS2 | C_READ, s, 4000);
        check("A1 status (done, 1 byte)", s & 32'hFFFF, 32'h0104);
        rd(R_DATA, v);  check("A1 TMP411 reg 0x00", v & 32'hFF, 32'h03);

        wr(R_DIV, 32'd25);

        setup(7'h42, 8'h88, 6'd2);
        run(C_BUS2 | C_READ, s);
        check("A2 status (done, 2 bytes)", s & 32'hFFFF, 32'h0204);
        rd(R_DATA, v);  check("A2 READ_VIN bytes", v & 32'hFFFF,
                              {8'(8'h89 * 7 + 3), 8'(8'h88 * 7 + 3)});

        setup(7'h33, 8'h00, 6'd1);
        run(C_BUS2 | C_READ, s);
        check("A3 NACK status", s & 32'hFFFF, 32'h0006);
        rd(R_STATUS, v); check("A3 lines released", v[19:16], 4'hF);

        n0 = t_tmp411.n_ptr_writes + t_tmp411.n_data_writes;
        setup(7'h4C, 8'h00, 6'd1);
        run(C_BUS2 | C_READ | C_NOREG, s);
        check("A4 probe 0x4C ack", s & 32'hFFFF, 32'h0104);
        check("A4 probe wrote nothing", t_tmp411.n_ptr_writes + t_tmp411.n_data_writes, n0);
        setup(7'h4D, 8'h00, 6'd1);
        run(C_BUS2 | C_READ | C_NOREG, s);
        check("A4 probe 0x4D nack", s & 32'hFFFF, 32'h0006);

        setup(7'h22, 8'h01, 6'd2, {1'b1, 8'h05});
        run(C_READ, s);
        check("A5 paged status", s & 32'hFFFF, 32'h0204);
        check("A5 page register", t_retimer.page, 8'h05);
        rd(R_DATA, v);  check("A5 paged data", v & 32'hFFFF,
                              {8'(8'h02 * 7 + 3 + 5), 8'(8'h01 * 7 + 3 + 5)});

        check("A6 TMP411 data writes", t_tmp411.n_data_writes, 0);
        check("A6 LM25066 data writes", t_lm25066.n_data_writes, 0);
        check("A6 retimer data writes", t_retimer.n_data_writes, 0);

        setup(7'h4C, 8'h10, 6'd28);
        run(C_BUS2 | C_READ, s);
        check("A7 status (28 bytes)", s & 32'hFFFF, 32'h1C04);
        rd(R_DATA + 8'd24, v);
        check("A7 last word", v, {8'(8'h2B*7+3), 8'(8'h2A*7+3), 8'(8'h29*7+3), 8'(8'h28*7+3)});

        wr(R_DATA, 32'h00C0FFEE);
        setup(7'h22, 8'h10, 6'd3);
        run(32'h0, s);
        check("A8 write status", s & 32'hFFFF, 32'h0304);
        check("A8 written bytes", {t_retimer.mem[8'h12], t_retimer.mem[8'h11], t_retimer.mem[8'h10]},
              24'hC0FFEE);

        hold_scl1 = 1'b1;
        setup(7'h22, 8'h00, 6'd1);
        run(C_READ, s);
        check("A9 timeout status", s & 32'hFFFF, 32'h000C);
        check("A9 master released lines", {scl1_oe, sda1_oe}, 2'b00);
        hold_scl1 = 1'b0;
        #20000;

        setup(7'h4C, 8'h00, 6'd28);
        wr(R_CTRL, C_BUS2 | C_READ | C_START);
        #50000;
        wait (t_tmp411.sda_drv && u_i2c.st == u_i2c.S_RDATA);
        wr(R_CTRL, C_ABORT);
        do rd(R_STATUS, s); while (s[0]);
        check("A10 abort status (done + aborted)", s & 32'h1F, 32'h14);
        check("A10 lines released", {scl2_oe, sda2_oe}, 2'b00);
        check("A10 bus 2 idle high", s[19:18], 2'b11);
        check("A10 bus clear used", saw_clear, 1);

        setup(7'h42, 8'h00, 6'd1);
        run(C_BUS2 | C_READ, s);
        check("A11 recovery read status", s & 32'hFFFF, 32'h0104);
        check("A bus isolation violations", iso_errors, 0);

        // ============ Part B: virtual JTAG bridge ============
        via_jtag = 1'b1;
        repeat (4) @(posedge clk);

        // First capture after configuration: nothing done yet, but done = 1
        // (req and ack both 0), marker present.
        vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r);
        check("B1 first capture marker", r[55:40], 16'hA55A);
        check("B1 first capture done", r[36], 1'b1);

        rd(R_SHELL_ID, v); check("B2 SHELL_ID over JTAG", v, 32'h4A323038);
        rd(R_CAPS, v);     check("B2 CAPS over JTAG", v, 32'h00000022);
        rd(R_ID, v);       check("B2 ID over JTAG", v, 32'h50434945);
        rd(R_TEMP, v);     check("B2 TEMP over JTAG", v[9:0], 10'd400);
        wr(R_LEN, 32'd17); rd(R_LEN, v); check("B3 write/read LEN", v, 32'd17);
        wr(R_LEN, 32'd0);

        // ACCESSES counts completed bridge accesses
        rd(R_ACCESSES, s); rd(R_ACCESSES, v);
        check("B4 ACCESSES +1 per access", v - s, 32'd1);

        // I2C read through JTAG (LM25066-like, clock stretching)
        setup(7'h42, 8'h8B, 6'd2);
        run(C_BUS2 | C_READ, s);
        check("B5 I2C over JTAG status", s & 32'hFFFF, 32'h0204);
        rd(R_DATA, v);  check("B5 I2C over JTAG data", v & 32'hFFFF,
                              {8'(8'h8C * 7 + 3), 8'(8'h8B * 7 + 3)});

        // Scan too early: no idle TCK after Update-DR -> done = 0, then 1.
        tag_n++;
        vdr_scan(req(1'b1, 1'b0, 16'h0000, 32'd0, tag_n), r, 0);
        vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r, 8);
        check("B6 early capture: done = 0", r[36], 1'b0);
        check("B6 early capture: rdata hidden", r[31:0], 32'd0);
        vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r, 8);
        check("B6 next capture: done", r[36], 1'b1);
        check("B6 next capture: tag", r[35:32], tag_n);
        check("B6 next capture: data", r[31:0], 32'h4A323038);

        // A go while the previous access is still running is dropped. The clk
        // side is held in reset so that the first access cannot complete.
        rst <= 1'b1;
        tag_n++;
        vdr_scan(req(1'b1, 1'b0, 16'h0004, 32'd0, tag_n), r);
        vdr_scan(req(1'b1, 1'b0, 16'h0040, 32'd0, 4'hF), r);
        check("B7 capture while busy: done = 0", r[36], 1'b0);
        rst <= 1'b0;
        #2000;
        repeat (4) tck_edge();      // Run-Test/Idle: lets ack_sync see the completion
        vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r);
        check("B7 response done", r[36], 1'b1);
        check("B7 dropped flag", r[38], 1'b1);
        check("B7 first request completed (tag)", r[35:32], tag_n);
        check("B7 first request data (CAPS)", r[31:0], 32'h00000022);
        rd(R_SHELL_ID, v);
        vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r);
        check("B7 dropped cleared by next request", r[38], 1'b0);

        // Out of range address: completes, reads 0, no bus access.
        tag_n++;
        vdr_scan(req(1'b1, 1'b0, 16'h0100, 32'd0, tag_n), r);
        vdr_scan(req(1'b0, 1'b0, 16'd0, 32'd0, 4'd0), r);
        check("B8 out of range: done, tag", {r[36], r[35:32]}, {1'b1, tag_n});
        check("B8 out of range: data", r[31:0], 32'd0);

        // Other IR values: 1-bit bypass (TDI comes back one bit later).
        ir_in = 2'b00;
        vdr_scan(56'h00_0000_0000_00F5, r, 8, 9);
        check("B9 bypass DR delays TDI by one bit", r[8:1], 8'hF5);
        ir_in = 2'b01;
        rd(R_SHELL_ID, v); check("B9 ACCESS again after bypass", v, 32'h4A323038);

        // ============ Part C: heater ============
        rd(R_H_LIMIT, v);  check("C1 LIMIT {LEVELS, TRIP_C, code}", v, {8'd3, 8'd95, 6'd0, 10'd532});
        rd(R_H_WDOG, v);   check("C1 WDOG default", v, 32'd30);
        rd(R_H_STATUS, v); check("C1 STATUS level 0, sensor valid", v & 32'hFFFF, 32'h2000);
        e0 = gclk_edges[0];
        #2000;
        check("C1 group 0 clock stopped at level 0", gclk_edges[0], e0);

        wr(R_H_CTRL, 32'd2);
        #2000;
        rd(R_H_STATUS, v); check("C2 level 2 requested and running", v & 32'h1FF, 32'h022);
        e0 = gclk_edges[0]; e1 = gclk_edges[1]; e2 = gclk_edges[2];
        rd(R_H_SIG, sig0); #3000; rd(R_H_SIG, sig1);
        check("C2 group 0 clock runs", gclk_edges[0] > e0, 1);
        check("C2 group 1 clock runs", gclk_edges[1] > e1, 1);
        check("C2 group 2 clock stopped", gclk_edges[2], e2);
        check("C2 SIG groups 0-1 change", (sig0[7:0] != sig1[7:0]), 1);
        check("C2 SIG group 2 constant", sig1[11:8], sig0[11:8]);
        check("C2 tiles never X", $isunknown(u_heater.g_level[0].lsig), 0);

        wr(R_H_CTRL, 32'd9);
        rd(R_H_CTRL, v);   check("C3 level 9 clamps to LEVELS", v, 32'd3);
        wr(R_H_CTRL, 32'd1);

        // Over-temperature: 531 (94.35 degC) is below the limit, 532 trips.
        ts_code = 10'd531;
        #20000;
        rd(R_H_STATUS, v); check("C4 531: no trip", v[8], 1'b0);
        ts_code = 10'd532;
        #2000;
        rd(R_H_STATUS, v);
        check("C4 532: tripped, cause over, over now, level 0", v & 32'h17FF, 32'h1300);
        e0 = gclk_edges[0]; #2000;
        check("C4 group 0 clock stopped after trip", gclk_edges[0], e0);
        wr(R_H_CTRL, 32'd2);
        rd(R_H_CTRL, v);   check("C4 level write ignored while tripped", v, 32'd0);
        wr(R_H_CTRL, 32'h100);
        rd(R_H_STATUS, v); check("C4 clear while still hot: trips again", v[9:8], 2'b11);
        ts_code = 10'd500;
        #2000;
        wr(R_H_CTRL, 32'h100);
        rd(R_H_STATUS, v); check("C4 clear when cool: no trip, level 0", v & 32'h1FFF, 32'h0000);
        wr(R_H_CTRL, 32'd1);
        rd(R_H_STATUS, v); check("C4 heater on again", v[3:0], 4'd1);

        // Stale sensor: no conversion for STALE_CYCLES with the heater on.
        ts_freeze = 1'b1;
        #25000;
        ts_freeze = 1'b0;
        #6000;
        rd(R_H_STATUS, v); check("C5 stale sensor trip (cause stale)", v & 32'h7FF, 32'h500);
        wr(R_H_CTRL, 32'h100);

        // Stale sensor with the heater off does not trip.
        ts_freeze = 1'b1;
        #25000;
        rd(R_H_STATUS, v); check("C5 stale, level 0: no trip, sensor invalid", v & 32'h3FFF, 32'h0000);
        ts_freeze = 1'b0;
        #6000;

        // Watchdog: WDOG = 6 "seconds" (6000 cycles, 60 us) without access
        // trips. One JTAG access takes about 23 us here (two 68-edge scans).
        wr(R_H_WDOG, 32'd6);
        wr(R_H_CTRL, 32'd1);
        #15000;
        rd(R_H_STATUS, v); check("C6 accesses keep the watchdog quiet", v[8], 1'b0);
        #80000;
        rd(R_H_STATUS, v); check("C6 watchdog trip (cause wdog)", v & 32'h9FF, 32'h900);
        wr(R_H_CTRL, 32'h100);
        wr(R_H_WDOG, 32'd0);
        wr(R_H_CTRL, 32'd1);
        #50000;
        rd(R_H_STATUS, v); check("C6 WDOG = 0: no trip", v & 32'h1FF, 32'h011);
        check("C6 idle seconds since the previous access (6..8)",
              (v[31:16] >= 6 && v[31:16] <= 8), 1);
        wr(R_H_CTRL, 32'd0);

        check("JTAG access errors", jtag_errors, 0);

        if (failures == 0 && jtag_errors == 0) $display("==== PASSED: 0 failure(s)");
        else $display("==== FAILED: %0d failure(s), %0d JTAG error(s)", failures, jtag_errors);
        $finish;
    end

    initial begin
        #400_000_000;
        $display("==== FAILED: global timeout");
        $finish;
    end
endmodule
