// --------------------------------------------------------------------------
// heater_clkctrl — simulation model of ip/heater_clkctrl.ip (altclkctrl,
// one clock input, ena registered on the falling edge of inclk). Simulation
// only; synthesis uses the generated IP.
// --------------------------------------------------------------------------
`timescale 1ns/1ps
module heater_clkctrl (
    input  wire inclk,
    input  wire ena,
    output wire outclk
);
    reg ena_q = 1'b0;
    always @(negedge inclk) ena_q <= ena;
    assign outclk = inclk & ena_q;
endmodule
