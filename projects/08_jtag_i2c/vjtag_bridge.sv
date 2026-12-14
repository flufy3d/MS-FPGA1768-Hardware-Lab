`default_nettype none

// --------------------------------------------------------------------------
// vjtag_bridge — register access over a Virtual JTAG node (sld_virtual_jtag)
//
// The host selects the node's virtual IR ACCESS (2'b01) once, then performs
// one 56-bit virtual DR scan per register access. Bits are shifted LSB first.
//
//   DR shifted IN (request)            DR shifted OUT (response)
//   [31:0]  wdata                      [31:0]  rdata of the last completed access
//   [47:32] byte address               [35:32] tag of the last completed access
//   [48]    wr (1 = write)             [36]    done: the last request has completed
//   [49]    go (1 = start an access    [37]    wr of the last completed access
//           at Update-DR)              [38]    dropped: a go arrived while the
//   [53:50] tag (echoed back)                  previous access was still running
//   [55:54] 0                                  and was ignored (cleared by the
//                                              next accepted request)
//                                      [39]    0
//                                      [55:40] 0xA55A marker
//
// The response of a scan belongs to the request of the previous scan: a
// write needs one scan, a read two (the second may carry the next request).
// The host checks marker, done and tag; done = 0 means "scan again" (with
// go = 0, so nothing is started). Other IR values select a 1-bit bypass DR.
//
// Clock domains. The TCK side runs only while the host clocks TCK. A request
// is latched at Update-DR together with a toggle (req_t); clk sees the
// toggle through three synchroniser stages, by which time the request
// fields have been stable for at least two clk cycles. clk performs the
// access, stores the response and toggles ack_t; TCK sees ack_t through two
// stages, so the host must clock at least two TCK cycles (for example in
// Run-Test/Idle) between Update-DR and the next Capture-DR. The response
// fields are stable whenever done = 1.
//
// Addresses with [15:8] != 0 complete without a bus access and read 0.
// --------------------------------------------------------------------------
module vjtag_bridge (
    // Virtual JTAG node (TCK domain)
    input  wire        tck,
    input  wire        tdi,
    output wire        tdo,
    input  wire [1:0]  ir_in,
    input  wire        vs_cdr,         // virtual_state_cdr
    input  wire        vs_sdr,         // virtual_state_sdr
    input  wire        vs_udr,         // virtual_state_udr

    // Register bus master (clk domain)
    input  wire        clk,
    input  wire        rst,
    output reg  [7:0]  bus_address,
    output reg         bus_read,
    output reg         bus_write,
    output reg  [31:0] bus_writedata,
    input  wire [31:0] bus_readdata,
    input  wire        bus_readdatavalid,
    output reg         access          // one-cycle pulse per completed access
);

    localparam int      DR_W   = 56;
    localparam [1:0]    IR_ACCESS = 2'b01;
    localparam [15:0]   MARKER = 16'hA55A;

    // ---------------------------------------------------------------------
    // TCK domain
    // ---------------------------------------------------------------------
    reg [DR_W-1:0] sr     = '0;
    reg            bypass = 1'b0;

    reg [31:0] q_wdata = 32'd0;          // request, stable between requests
    reg [15:0] q_addr  = 16'd0;
    reg        q_wr    = 1'b0;
    reg [3:0]  q_tag   = 4'd0;
    reg        req_t   = 1'b0;
    reg        dropped = 1'b0;

    reg        ack_t = 1'b0;             // clk domain, below
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED" *)
    reg [1:0]  ack_sync = 2'b00;

    reg [31:0] r_rdata = 32'd0;          // clk domain response, below
    reg [3:0]  r_tag   = 4'd0;
    reg        r_wr    = 1'b0;

    wire sel  = (ir_in == IR_ACCESS);
    wire done = (ack_sync[1] == req_t);

    always_ff @(posedge tck) begin
        ack_sync <= {ack_sync[0], ack_t};

        if (sel && vs_cdr)
            sr <= {MARKER, 1'b0, dropped, r_wr & done, done,
                   done ? r_tag : 4'd0, done ? r_rdata : 32'd0};
        else if (sel && vs_sdr)
            sr <= {tdi, sr[DR_W-1:1]};

        if (!sel && vs_sdr)
            bypass <= tdi;

        if (sel && vs_udr && sr[49]) begin
            if (done) begin
                q_wdata <= sr[31:0];
                q_addr  <= sr[47:32];
                q_wr    <= sr[48];
                q_tag   <= sr[53:50];
                req_t   <= ~req_t;
                dropped <= 1'b0;
            end else
                dropped <= 1'b1;
        end
    end

    assign tdo = sel ? sr[0] : bypass;

    // ---------------------------------------------------------------------
    // clk domain
    // ---------------------------------------------------------------------
    (* altera_attribute = "-name SYNCHRONIZER_IDENTIFICATION FORCED" *)
    reg [2:0] req_sync = 3'b000;

    typedef enum logic [1:0] { B_IDLE, B_WAIT, B_DONE } bst_t;
    bst_t bst = B_IDLE;

    always_ff @(posedge clk) begin
        req_sync  <= {req_sync[1:0], req_t};
        bus_read  <= 1'b0;
        bus_write <= 1'b0;
        access    <= 1'b0;

        if (rst) begin
            bst <= B_IDLE;
        end else begin
            case (bst)
            B_IDLE:
                if (req_sync[2] != ack_t) begin
                    bus_address   <= q_addr[7:0];
                    bus_writedata <= q_wdata;
                    r_rdata       <= 32'd0;
                    if (q_addr[15:8] != 8'd0)
                        bst <= B_DONE;              // out of range: no access
                    else if (q_wr) begin
                        bus_write <= 1'b1;
                        bst       <= B_DONE;
                    end else begin
                        bus_read  <= 1'b1;
                        bst       <= B_WAIT;
                    end
                end
            B_WAIT:
                if (bus_readdatavalid) begin
                    r_rdata <= bus_readdata;
                    bst     <= B_DONE;
                end
            B_DONE: begin
                r_tag  <= q_tag;
                r_wr   <= q_wr;
                ack_t  <= ~ack_t;
                access <= 1'b1;
                bst    <= B_IDLE;
            end
            default: bst <= B_IDLE;
            endcase
        end
    end

endmodule

`default_nettype wire
