// ============================================================================
//  cpu_gpu_clocks -- clock and reset generation for the CPU + Tiny GPU system
// ----------------------------------------------------------------------------
//  The serialiser and pixel clocks retain the GPU clock tree. The CPU/GPU/SDRAM
//  system domain now runs directly from the board's 27 MHz oscillator because
//  the integrated SDRAM path failed at 63 MHz and passed at 27 MHz on hardware.
//
//    27 MHz pin --+----------------------------------------> clk_sys 27 MHz
//                 |                                          (CPU, GPU command/
//                 |                                           register logic,
//                 |                                           SDRAM controller)
//                 |                                          \
//                 |                                           +-> ODDR inverse
//                 |                                               -> SDRAM clock
//                 +-- rPLL -> clk_ser 126 MHz -> CLKDIV /5 -> clk_pix 25.2 MHz
//
//  Only the serialiser rPLL is instantiated here; the system clock is the
//  board oscillator. This also leaves room for future PLL use on this device.
//
//  Three clock domains exist in the integrated system:
//    clk_sys : CPU, GPU command/register logic, GPU SDRAM arbiter + controller,
//              fb_line line composer, UART.
//    clk_pix : video timing, TMDS encoder, fb_line line buffer read port.
//    clk_ser : TMDS serialiser.
//  Crossings are the GPU's fb_line request/line-buffer path and dvi_tx pixel-
//  to-serial path.
// ============================================================================

module cpu_gpu_clocks (
    input  logic clk_27m,    // 27 MHz board oscillator, pin 4 on Tang Nano 20K
    input  logic rst_req,    // asynchronous reset request, active high

    output logic clk_sys,    // 27 MHz system / SDRAM controller clock
    output logic clk_pix,    // 25.2 MHz pixel clock
    output logic clk_ser,    // 126 MHz TMDS serialiser clock
    output logic clk_sdram,  // 27 MHz oscillator, only used by the ODDR in the top

    output logic rst_sys,    // clk_sys domain reset, active high
    output logic rst_pix,    // clk_pix domain reset, active high
    output logic pll_locked  // serialiser PLL locked; system clock is oscillator
);

    logic pll_ser_lock;
    logic pll_sys_lock;

    // ------------------------------------------------------------------
    // Serialiser PLL: 126 MHz (unchanged from top_core.sv)
    // ------------------------------------------------------------------
    rPLL #(
        .FCLKIN     ("27"),
        .IDIV_SEL   (2),        // /3
        .FBDIV_SEL  (13),       // x14  -> 126 MHz
        .ODIV_SEL   (4),        // VCO = 504 MHz
        .DEVICE     ("GW2AR-18C")
    ) u_pll_ser (
        .CLKIN    (clk_27m),
        .CLKOUT   (clk_ser),
        .LOCK     (pll_ser_lock),
        .CLKOUTP  (),
        .CLKOUTD  (),
        .CLKOUTD3 (),
        .RESET    (1'b0),
        .RESET_P  (1'b0),
        .CLKFB    (1'b0),
        .FBDSEL   (6'b0),
        .IDSEL    (6'b0),
        .ODSEL    (6'b0),
        .PSDA     (4'b0),
        .DUTYDA   (4'b0),
        .FDLY     (4'b0)
    );

    // The on-board SDRAM passes read/write diagnostics with the controller
    // clocked directly from the 27 MHz oscillator. The 63 MHz PLL-derived
    // clock returned all ones even in a direct single-word controller test.
    // Keep the SDRAM and all synchronous system clients in this one domain.
    assign clk_sys      = clk_27m;
    assign clk_sdram    = clk_27m;
    assign pll_sys_lock = 1'b1;

    // ------------------------------------------------------------------
    // Pixel clock: 126 MHz / 5 = 25.2 MHz (unchanged from top_core.sv)
    // ------------------------------------------------------------------
    CLKDIV #(
        .DIV_MODE ("5")
    ) u_clkdiv (
        .HCLKIN (clk_ser),
        .RESETN (pll_ser_lock),
        .CALIB  (1'b0),
        .CLKOUT (clk_pix)
    );

    // ------------------------------------------------------------------
    // Reset synchronisers (same 3-stage structure as top_core.sv).
    // Asynchronous assert, synchronous release per domain.
    // ------------------------------------------------------------------
    logic [3:0] rst_pix_sync;
    always_ff @(posedge clk_pix or negedge pll_ser_lock) begin
        if (!pll_ser_lock) rst_pix_sync <= 4'hF;
        else               rst_pix_sync <= {rst_pix_sync[2:0], rst_req};
    end
    assign rst_pix = rst_pix_sync[3];

    logic [3:0] rst_sys_sync = 4'hF;
    always_ff @(posedge clk_sys or negedge pll_sys_lock) begin
        if (!pll_sys_lock) rst_sys_sync <= 4'hF;
        else               rst_sys_sync <= {rst_sys_sync[2:0], rst_req};
    end
    assign rst_sys = rst_sys_sync[3];

    assign pll_locked = pll_ser_lock & pll_sys_lock;

endmodule
