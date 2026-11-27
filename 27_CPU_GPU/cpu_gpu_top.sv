// ============================================================================
//  cpu_gpu_top -- integrated RV32I CPU + reduced 2D Tiny GPU, Tang Nano 20K
// ----------------------------------------------------------------------------
//  This is a NEW top level. Neither 19_CPU/cpu_fpga_top.sv nor any file under
//  third_party/tang-tiny-gpu/rtl/ is modified here.
//
//  WHAT IS INSTANTIATED
//    CPU                19_CPU/CPU.sv                     (unchanged)
//    uart_transmitter   20_UART/uart_tx.sv                (unchanged)
//    button_input       26_physical_pins/button_input.sv   (unchanged)
//    gpu                third_party/tang-tiny-gpu/rtl/vdp/gpu.sv (GPU3D=0)
//    fb_line            .../rtl/gpu3d/fb_line.sv           (unchanged)
//    vdp_video/video_timing/vdp_core, dvi_tx, tmds_encoder
//                       .../rtl/vdp, .../rtl/gowin           (unchanged)
//    sdram_ctrl         .../rtl/vdp/sdram_ctrl.sv          (unchanged, 63 MHz)
//    cpu_gpu_clocks     27_CPU_GPU/cpu_gpu_clocks.sv        (new)
//    sdram_arb_rr       27_CPU_GPU/sdram_arb_rr.sv          (new)
//    cpu_mem_adapter    27_CPU_GPU/cpu_mem_adapter.sv       (new)
//    cpu_gpu_mmio       27_CPU_GPU/cpu_gpu_mmio.sv          (new)
//    uart_rx            27_CPU_GPU/uart_rx.sv               (new)
//    program_loader     27_CPU_GPU/program_loader.sv        (new)
//
//  WHAT IS NOT INSTANTIATED (see GPU_extension.md section 5)
//    line_compositor (the 40-BSRAM 2D VDP compositor), tile_layer,
//    sprite_layer, mode7_layer, audio_out, mem_test, frame_crc, vdp_regs,
//    spi_slave, hstx_rx, the whole rtl/gpu3d/ 3D path, the CPU's HDMI path
//    (24_HDMI + 25_framebuffer) and the CPU's own SDRAM service
//    (23_SDRAM/sdram_service.sv + sdram.v).
//
//  BOOT FLOW (see program_loader.sv for the protocol)
//    1. reset: the CPU is held in reset; GPU and display run normally.
//    2. program_loader receives an image over uart_rx at 115200 and writes it
//       into SDRAM through client "d" of sdram_arb_rr (one word per
//       sdram_ctrl transaction), starting at CPU 0x0008_0000.
//    3. after the checksum matches, the loader replies 'K' on the shared UART
//       transmitter and releases the CPU.
//    4. the CPU fetches word 0 of its 4 KiB BRAM, which is the single
//       instruction `jal zero, 0x80000` (software/boot_stub.hex), and runs the
//       loaded program from SDRAM.
//    A rejected transfer sends 'E' + code and the CPU stays in reset. Nothing
//    can overwrite a running program: only a successful transfer ends the
//    loader for that power cycle, and S1 resets everything.
//
//  CLOCK / RESET
//    clk_sys  63.0 MHz : CPU, GPU command + register logic, arbiter, SDRAM
//                        controller, UART, line composer (system side).
//    clk_pix  25.2 MHz : video timing, TMDS encoder, line buffer read side.
//    clk_ser 126.0 MHz : TMDS serialiser only.
//    rst_sys / rst_pix are active high, asynchronous assert / synchronous
//    release from cpu_gpu_clocks.
// ============================================================================

module cpu_gpu_top #(
    // The 4 KiB BRAM now holds only the jump stub into SDRAM. The path is
    // resolved relative to the tool's working directory, so synthesis and
    // simulation are run from the repository root (as CPU_GPU_build.sh does).
    parameter          INIT_FILE    = "27_CPU_GPU/software/boot_stub.hex",
    parameter logic [31:0] RESET_MTVEC = 32'h0000_0100,
    parameter int      BUF_WORDS    = 4,     // 1 disables the read-ahead line
    // 1 = UART-loader boot: the CPU waits in reset for a verified image.
    // 0 = boot straight from INIT_FILE, as the previous integration did.
    parameter logic    HOLD_CPU_UNTIL_LOADED = 1'b1
) (
    // ---- board ----
    input  logic        clk,          // 27 MHz oscillator, pin 4
    input  logic        btn_s1,       // S1, active high: system reset
    input  logic        button_n,     // active low button, CPU GPIO input
    output logic        uart_tx,      // pin 69
    input  logic        uart_rx,      // pin 70
    output logic [5:0]  led,          // active low

    // ---- HDMI / DVI (GPU owns the display pipeline) ----
    output logic        tmds_clk_p,
    output logic        tmds_clk_n,
    output logic [2:0]  tmds_d_p,
    output logic [2:0]  tmds_d_n,

    // ---- in-package SDRAM (GPU owns the only controller) ----
    output logic        O_sdram_clk,
    output logic        O_sdram_cke,
    output logic        O_sdram_cs_n,
    output logic        O_sdram_ras_n,
    output logic        O_sdram_cas_n,
    output logic        O_sdram_wen_n,
    output logic [1:0]  O_sdram_ba,
    output logic [10:0] O_sdram_addr,
    output logic [3:0]  O_sdram_dqm,
    inout  wire  [31:0] IO_sdram_dq
);

    // ==================================================================
    // 1. Clocks and resets
    // ==================================================================
    logic clk_sys;
    logic clk_pix;
    logic clk_ser;
    logic clk_sdram;
    logic rst_sys;
    logic rst_pix;
    logic pll_locked;

    // Shared SDRAM side signals, declared once here because the CPU adapter,
    // the GPU, the display and the arbiter all reference them.
    logic [31:0] mem_rdata32;      // read data broadcast by sdram_ctrl
    logic        sdram_init_done;  // sdram_ctrl power-on init finished

    cpu_gpu_clocks u_clocks (
        .clk_27m   (clk),
        .rst_req   (btn_s1),
        .clk_sys   (clk_sys),
        .clk_pix   (clk_pix),
        .clk_ser   (clk_ser),
        .clk_sdram (clk_sdram),
        .rst_sys   (rst_sys),
        .rst_pix   (rst_pix),
        .pll_locked(pll_locked)
    );

    // ==================================================================
    // 2. Loader interface, CPU (unmodified) and its peripherals
    // ==================================================================
    // program_loader is instantiated in section 3; its outputs are declared
    // here because the CPU reset, the shared UART transmitter and the status
    // register all use them.
    logic        app_ready;          // image verified, CPU may start
    logic        loader_fault;
    logic        loader_tx_pending;
    logic        loader_tx_start;
    logic [7:0]  loader_tx_data;
    logic        loader_rx_pop;

    // Dedicated startup/enable mechanism, not a clock gate: the CPU sits in its
    // existing synchronous reset until an image has been verified, then it is
    // released and fetches the BRAM stub, which jumps to 0x0008_0000. A failed
    // or interrupted transfer leaves cpu_reset asserted, so a half-written
    // image is never executed.
    logic        cpu_reset;
    assign cpu_reset = rst_sys | (HOLD_CPU_UNTIL_LOADED && !app_ready);

    logic [31:0] cpu_result;

    logic        cpu_uart_wr;
    logic [7:0]  cpu_uart_data;
    logic        uart_busy;

    logic        cpu_sdram_req;
    logic        cpu_sdram_ready;
    logic        cpu_sdram_we;
    logic [22:0] cpu_sdram_addr;
    logic [7:0]  cpu_sdram_wdata;
    logic        cpu_sdram_done;
    logic [31:0] cpu_sdram_rdata;

    // The CPU's legacy display MMIO (0x1000_0010..0x1000_001C) is not wired to
    // anything in this design: the GPU owns the display. Writes are ignored
    // and VIDEO_STATUS reads back display_valid = 1, base_valid = 0,
    // enable = 0. Existing programs that use it will not fault.
    /* verilator lint_off UNUSEDSIGNAL */
    logic [31:0] cpu_video_fb_base;
    logic        cpu_video_enable;
    /* verilator lint_on UNUSEDSIGNAL */

    logic        button_pressed;

    CPU #(
        .INIT_FILE  (INIT_FILE),
        .RESET_MTVEC(RESET_MTVEC)
    ) u_cpu (
        .clk          (clk_sys),
        .reset        (cpu_reset),
        .result       (cpu_result),
        .uart_wr_en   (cpu_uart_wr),
        .uart_wr_data (cpu_uart_data),
        // The CPU also sees the line busy while a loader reply is queued, so
        // its first output byte cannot collide with the loader's 'K'.
        .uart_busy    (uart_busy | loader_tx_pending),
        .sdram_mem_req   (cpu_sdram_req),
        .sdram_mem_ready (cpu_sdram_ready),
        .sdram_mem_we    (cpu_sdram_we),
        .sdram_mem_addr  (cpu_sdram_addr),
        .sdram_mem_wdata (cpu_sdram_wdata),
        .sdram_mem_done  (cpu_sdram_done),
        .sdram_mem_rdata (cpu_sdram_rdata),
        .video_fb_base   (cpu_video_fb_base),
        .video_enable    (cpu_video_enable),
        .video_display_valid(1'b1),
        .gpio_input      (button_pressed)
    );

    // 20_UART/uart_tx.sv defaults to CLK_HZ = 27 MHz; on clk_sys it must be 63.
    // The transmitter is shared between the CPU and the program loader. The
    // loader only transmits its reply while the CPU is still in reset, so the
    // priority mux cannot lose CPU output; loader_tx_start already includes
    // the !tx_busy qualification.
    logic        uart_start;
    logic [7:0]  uart_data;

    assign uart_start = loader_tx_pending ? loader_tx_start
                                          : (cpu_uart_wr && !uart_busy);
    assign uart_data  = loader_tx_pending ? loader_tx_data : cpu_uart_data;

    uart_transmitter #(
        .CLK_HZ (63_000_000),
        .BAUD   (115_200)
    ) u_uart_tx (
        .clk    (clk_sys),
        .rst    (rst_sys),
        .data_in(uart_data),
        .start  (uart_start),
        .tx     (uart_tx),
        .busy   (uart_busy)
    );

    // 26_physical_pins/button_input.sv de-bounced 270_000 cycles at 27 MHz;
    // 630_000 keeps the same ~10 ms at 63 MHz.
    button_input #(
        .DEBOUNCE_CYCLES(630_000)
    ) u_button (
        .clk           (clk_sys),
        .reset         (rst_sys),
        .button_n      (button_n),
        .button_pressed(button_pressed)
    );

    // ==================================================================
    // 3. UART receiver (program download, see GPU_extension.md sections 3 and 9)
    // ==================================================================
    logic [7:0] uart_rx_data;
    logic       uart_rx_valid;
    logic       uart_rx_pop;
    logic       uart_rx_overrun;

    uart_rx #(
        .CLK_HZ(63_000_000),
        .BAUD  (115_200)
    ) u_uart_rx (
        .clk     (clk_sys),
        .rst     (rst_sys),
        .rx      (uart_rx),
        .data    (uart_rx_data),
        .valid   (uart_rx_valid),
        .pop     (uart_rx_pop),
        .overrun (uart_rx_overrun)
    );

    // ==================================================================
    // 3b. Program loader: UART image -> SDRAM client "d" -> CPU release
    // ==================================================================
    // Loader writes go through the same sdram_arb_rr -> sdram_ctrl path as the
    // display, the GPU and the CPU. There is exactly one SDRAM controller and
    // no second memory interface.
    logic        ldr_req, ldr_we, ldr_ack;
    logic [20:0] ldr_addr;
    logic [31:0] ldr_wdata;
    logic [3:0]  ldr_wmask;
    logic [8:0]  ldr_len;
    logic        mmio_rx_pop;

    program_loader u_loader (
        .clk            (clk_sys),
        .rst            (rst_sys),
        .rx_data        (uart_rx_data),
        .rx_valid       (uart_rx_valid),
        .rx_pop         (loader_rx_pop),
        .tx_start       (loader_tx_start),
        .tx_data        (loader_tx_data),
        .tx_busy        (uart_busy),
        .tx_pending     (loader_tx_pending),
        .mem_req        (ldr_req),
        .mem_we         (ldr_we),
        .mem_addr       (ldr_addr),
        .mem_wdata      (ldr_wdata),
        .mem_wmask      (ldr_wmask),
        .mem_len        (ldr_len),
        .mem_ack        (ldr_ack),
        .app_ready      (app_ready),
        .fault          (loader_fault)
    );

    // uart_rx's one-byte holding register has two consumers: the loader while
    // it is receiving an image, and the CPU's UART_RX_DATA register afterwards.
    // The loader only pops in its receive states and the CPU is in reset until
    // the loader is finished, so the two can never pop the same byte.
    assign uart_rx_pop = loader_rx_pop | mmio_rx_pop;

    // ==================================================================
    // 4. CPU memory path: adapter -> {SDRAM client c | register window}
    // ==================================================================
    logic        c_req;
    logic        c_we;
    logic [20:0] c_addr;
    logic [31:0] c_wdata;
    logic [3:0]  c_wmask;
    logic [8:0]  c_len;
    logic        c_ack;
    logic        c_rvalid;

    logic        mmio_req;
    logic        mmio_we;
    logic [11:0] mmio_addr;
    logic [7:0]  mmio_wdata;
    logic        mmio_done;
    logic [31:0] mmio_rdata;

    cpu_mem_adapter #(
        .BUF_WORDS(BUF_WORDS)
    ) u_mem (
        .clk        (clk_sys),
        .rst        (rst_sys),
        .req        (cpu_sdram_req),
        .req_ready  (cpu_sdram_ready),
        .we         (cpu_sdram_we),
        .addr       (cpu_sdram_addr),
        .wdata      (cpu_sdram_wdata),
        .done       (cpu_sdram_done),
        .rdata      (cpu_sdram_rdata),
        .mem_req    (c_req),
        .mem_we     (c_we),
        .mem_addr   (c_addr),
        .mem_wdata  (c_wdata),
        .mem_wmask  (c_wmask),
        .mem_len    (c_len),
        .mem_ack    (c_ack),
        .mem_rvalid (c_rvalid),
        .mem_rdata  (mem_rdata32),
        .mmio_req   (mmio_req),
        .mmio_we    (mmio_we),
        .mmio_addr  (mmio_addr),
        .mmio_wdata (mmio_wdata),
        .mmio_done  (mmio_done),
        .mmio_rdata (mmio_rdata)
    );

    // ==================================================================
    // 5. GPU register / command interface
    // ==================================================================
    logic [6:0]  gpu_addr;
    logic [7:0]  gpu_wdata;
    logic        gpu_we;
    logic        gpu_re;
    logic [7:0]  gpu_rdata;

    logic        cmd_valid;
    logic [31:0] cmd_word;
    logic        cmd_ready;

    logic [7:0]  underflow_count;

    cpu_gpu_mmio u_mmio (
        .clk            (clk_sys),
        .rst            (rst_sys),
        .req            (mmio_req),
        .done           (mmio_done),
        .we             (mmio_we),
        .addr           (mmio_addr),
        .wdata          (mmio_wdata),
        .rdata          (mmio_rdata),
        .gpu_addr       (gpu_addr),
        .gpu_wdata      (gpu_wdata),
        .gpu_we         (gpu_we),
        .gpu_re         (gpu_re),
        .gpu_rdata      (gpu_rdata),
        .cmd_valid      (cmd_valid),
        .cmd_word       (cmd_word),
        .cmd_ready      (cmd_ready),
        .sdram_init_done(sdram_init_done),
        .pll_locked     (pll_locked),
        .app_ready      (app_ready),
        .loader_fault   (loader_fault),
        .underflow      (underflow_count),
        .rx_valid       (uart_rx_valid),
        .rx_pop         (mmio_rx_pop),
        .rx_data        (uart_rx_data),
        .rx_overrun     (uart_rx_overrun)
    );

    // ==================================================================
    // 6. GPU (reduced 2D configuration: GPU3D = 0)
    // ==================================================================
    logic        g_req, g_we, g_ack, g_wnext, g_rvalid;
    logic [20:0] g_addr;
    logic [31:0] g_wdata;
    logic [3:0]  g_wmask;
    logic [8:0]  g_len;

    logic [12:0] fb_base;
    logic        base_latched;
    logic [15:0] bg_color;
    logic [5:0]  layer_ctrl;
    logic [15:0] bitmap_key;
    logic        mark_req;
    logic        line_start;
    logic [7:0]  line_num;

    // The ports deliberately left open are the ones that belong to the parts of
    // the GPU that are not in this configuration: tile / sprite / Mode 7 /
    // palette / light-map outputs (consumers: line_compositor, excluded), the
    // audio and PCM registers (audio_out, excluded), the 3D triangle words
    // (raster3d/tri_engine, excluded) and the GPU_STATUS READY line. They are
    // listed one by one in GPU_extension.md section 5.
    /* verilator lint_off PINMISSING */
    gpu u_gpu (
        .clk       (clk_sys),
        .rst       (rst_sys),
        .addr      (gpu_addr),
        .wdata     (gpu_wdata),
        .we        (gpu_we),
        .re        (gpu_re),
        .rdata     (gpu_rdata),
        .ext_valid (cmd_valid),
        .ext_word  (cmd_word),
        .ext_ready (cmd_ready),
        .mem_req   (g_req),
        .mem_we    (g_we),
        .mem_addr  (g_addr),
        .mem_wdata (g_wdata),
        .mem_wmask (g_wmask),
        .mem_len   (g_len),
        .mem_ack   (g_ack),
        .mem_wnext (g_wnext),
        .mem_rvalid(g_rvalid),
        .mem_rdata (mem_rdata32),
        .fb_base   (fb_base),
        .base_latched(base_latched),
        .bg_color  (bg_color),
        .layer_ctrl(layer_ctrl),
        .bitmap_key(bitmap_key),
        .mark_req  (mark_req),
        .line_start(line_start),
        .line_num  (line_num),
        .t3_busy   (1'b0),
        .t3_error  (1'b0)
    );
    /* verilator lint_on PINMISSING */

    // ==================================================================
    // 7. Display: fb_line (bitmap layer only) -> vdp_video timing -> dvi_tx
    // ==================================================================
    logic        fb_req;
    logic [20:0] fb_addr;
    logic [8:0]  fb_len;
    logic        fb_ack;
    logic        fb_rvalid;
    logic        mark_toggle;

    logic [10:0] vx;
    logic [9:0]  vy;
    logic [23:0] fb_rgb;

    logic [7:0]  vid_r, vid_g, vid_b;
    logic        vid_de, vid_hs, vid_vs;

    fb_line u_fb_line (
        .clk_sys        (clk_sys),
        .rst_sys        (rst_sys),
        .fb_base        (fb_base),
        .base_latched   (base_latched),
        .bg_color       (bg_color),
        .layer_ctrl     (layer_ctrl[1:0]),
        .bitmap_key     (bitmap_key),
        .mark_req       (mark_req),
        .mark_toggle    (mark_toggle),
        .line_start     (line_start),
        .line_num       (line_num),
        .mem_req        (fb_req),
        .mem_addr       (fb_addr),
        .mem_len        (fb_len),
        .mem_ack        (fb_ack),
        .mem_rvalid     (fb_rvalid),
        .mem_rdata      (mem_rdata32),
        .underflow_count(underflow_count),
        .clk_pix        (clk_pix),
        .rst_pix        (rst_pix),
        .x              (vx),
        .y              (vy),
        .rgb            (fb_rgb)
    );

    // vdp_video with fb_en tied to 1: the framebuffer is always displayed and
    // the test-pattern core (vdp_core) is optimised away. Timing is the
    // GPU's unchanged 640x480@60 Hz mode 0 / 25.2 MHz pixel clock.
    /* verilator lint_off PINMISSING */
    vdp_video u_video (
        .clk_pix (clk_pix),
        .rst     (rst_pix),
        .freeze  (1'b0),
        .fb_en   (1'b1),
        .fb_rgb  (fb_rgb),
        .x       (vx),
        .y       (vy),
        .r       (vid_r),
        .g       (vid_g),
        .b       (vid_b),
        .de      (vid_de),
        .hsync   (vid_hs),
        .vsync   (vid_vs)
    );
    /* verilator lint_on PINMISSING */

    dvi_tx u_dvi (
        .clk_pix   (clk_pix),
        .clk_ser   (clk_ser),
        .rst       (rst_pix),
        .r         (vid_r),
        .g         (vid_g),
        .b         (vid_b),
        .de        (vid_de),
        .hsync     (vid_hs),
        .vsync     (vid_vs),
        .tmds_clk_p(tmds_clk_p),
        .tmds_clk_n(tmds_clk_n),
        .tmds_d_p  (tmds_d_p),
        .tmds_d_n  (tmds_d_n)
    );

    // ==================================================================
    // 8. SDRAM: display (a) + GPU draw (b) + CPU (c) -> 63 MHz controller
    // ==================================================================
    logic        mem_req, mem_we, mem_ack, mem_rvalid, mem_wnext;
    logic [20:0] mem_addr;
    logic [31:0] mem_wdata;
    logic [3:0]  mem_wmask;
    logic [8:0]  mem_len;

    logic [31:0] sdram_dq_out;
    logic        sdram_dq_oe;

    sdram_arb_rr u_arb (
        .clk     (clk_sys),
        .rst     (rst_sys),
        .a_req   (fb_req),
        .a_we    (1'b0),
        .a_addr  (fb_addr),
        .a_wdata (32'h0),
        .a_wmask (4'h0),
        .a_len   (fb_len),
        .a_ack   (fb_ack),
        .a_rvalid(fb_rvalid),
        .a_wnext (),
        .b_req   (g_req),
        .b_we    (g_we),
        .b_addr  (g_addr),
        .b_wdata (g_wdata),
        .b_wmask (g_wmask),
        .b_len   (g_len),
        .b_ack   (g_ack),
        .b_rvalid(g_rvalid),
        .b_wnext (g_wnext),
        .c_req   (c_req),
        .c_we    (c_we),
        .c_addr  (c_addr),
        .c_wdata (c_wdata),
        .c_wmask (c_wmask),
        .c_len   (c_len),
        .c_ack   (c_ack),
        .c_rvalid(c_rvalid),
        .c_wnext (),
        .d_req   (ldr_req),
        .d_we    (ldr_we),
        .d_addr  (ldr_addr),
        .d_wdata (ldr_wdata),
        .d_wmask (ldr_wmask),
        .d_len   (ldr_len),
        .d_ack   (ldr_ack),
        .d_rvalid(),
        .d_wnext (),
        .m_req   (mem_req),
        .m_we    (mem_we),
        .m_addr  (mem_addr),
        .m_wdata (mem_wdata),
        .m_wmask (mem_wmask),
        .m_len   (mem_len),
        .m_ack   (mem_ack),
        .m_rvalid(mem_rvalid),
        .m_wnext (mem_wnext)
    );

    // rd_sample = 5 is the only sampling point the GPU project measured as
    // correct for burst reads at 63 MHz on this board (sdram_ctrl.sv header:
    // "on the real board at 63 MHz only h = 5 reads a burst correctly"; it is
    // the reset value of MCU mem_test's MEM_CFG register). It is hard-wired
    // here because mem_test is not part of the reduced configuration.
    sdram_ctrl #(
        .CLK_HZ(63_000_000)
    ) u_sdram (
        .clk        (clk_sys),
        .rst        (rst_sys),
        .req        (mem_req),
        .we         (mem_we),
        .addr       (mem_addr),
        .wdata      (mem_wdata),
        .wmask      (mem_wmask),
        .len        (mem_len),
        .wnext      (mem_wnext),
        .ack        (mem_ack),
        .rvalid     (mem_rvalid),
        .rdata      (mem_rdata32),
        .init_done  (sdram_init_done),
        .rd_sample  (3'd5),
        .sdram_cke  (O_sdram_cke),
        .sdram_cs_n (O_sdram_cs_n),
        .sdram_ras_n(O_sdram_ras_n),
        .sdram_cas_n(O_sdram_cas_n),
        .sdram_we_n (O_sdram_wen_n),
        .sdram_ba   (O_sdram_ba),
        .sdram_addr (O_sdram_addr),
        .sdram_dqm  (O_sdram_dqm),
        .sdram_dq_out(sdram_dq_out),
        .sdram_dq_oe (sdram_dq_oe),
        .sdram_dq_in (IO_sdram_dq)
    );

    assign IO_sdram_dq = sdram_dq_oe ? sdram_dq_out : 32'bz;

    // Physical SDRAM clock: same trick as top_core.sv -- drive 0 on the rising
    // edge and 1 on the falling edge of the PLL's phase-shifted output, which
    // with PSDA = 0 gives the 180 degree clock the controller expects.
    ODDR u_sdram_clk (
        .D0 (1'b0),
        .D1 (1'b1),
        .TX (1'b0),
        .CLK(clk_sdram),
        .Q0 (O_sdram_clk),
        .Q1 ()
    );

    // ==================================================================
    // 9. Debug LEDs (active low)
    // ==================================================================
    // led[3] goes off when a verified image has released the CPU; led[2] goes
    // off if the loader rejected a transfer (send the image again, or press S1
    // to clear). Everything else is unchanged from the previous integration.
    assign led = ~{
        button_pressed,     // led[5] CPU GPIO button pressed
        |underflow_count,   // led[4] display line underflow has happened
        app_ready,          // led[3] image verified, CPU released
        ~loader_fault,      // led[2] on = last transfer rejected
        sdram_init_done,    // led[1] SDRAM initialisation finished
        pll_locked          // led[0] both PLLs locked
    };

endmodule
