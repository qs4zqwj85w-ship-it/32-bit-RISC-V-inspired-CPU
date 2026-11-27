// ---------------------------------------------------------------------------
//  tb_cpu_gpu_path -- integration test for the NEW CPU + GPU memory path
//
//  DUT (all real RTL, nothing stubbed except SDRAM):
//    19_CPU/CPU.sv                     instruction fetch + load/store from SDRAM
//    27_CPU_GPU/cpu_mem_adapter.sv     address split, read-ahead line, byte masks
//    27_CPU_GPU/cpu_gpu_mmio.sv        register window, command-word assembly
//    27_CPU_GPU/sdram_arb_rr.sv        display / GPU / CPU arbitration
//    third_party/tang-tiny-gpu/rtl/vdp/gpu.sv the real command engine (GPU3D = 0)
//
//  NOT in this testbench (verified elsewhere or by inspection):
//    cpu_gpu_clocks.sv, sdram_ctrl.sv, dvi_tx.sv, vdp_video.sv, fb_line.sv.
//    The last four are unmodified GPU modules; the PLLs and the SDRAM pin
//    timing only make sense on the board.
//
//  SDRAM is replaced by sdram_contract_model, which implements the
//  req/ack/rvalid/wnext contract documented in
//  third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv with a fixed latency. It performs
//  masked word writes and burst reads so byte lanes and burst lengths are
//  really exercised.
//
//  The test program (sim/prog/) is linked at CPU address 0x0008_0000, which is
//  SDRAM byte offset 0x0007_F000 (the CPU's SDRAM_BASE is 0x1000). A four-byte
//  stub in BRAM jumps there, so this test also proves that the CPU fetches and
//  executes instructions out of SDRAM.
//
//  Run it with sim/run_sim.sh.
// ---------------------------------------------------------------------------
`timescale 1ns/1ps

module sdram_contract_model #(
    parameter int LAT = 6            // cycles from req to the first data word
) (
    input  logic        clk,
    input  logic        rst,
    input  logic        req,
    input  logic        we,
    input  logic [20:0] addr,
    input  logic [31:0] wdata,
    input  logic [3:0]  wmask,
    input  logic [8:0]  len,
    output logic        ack,
    output logic        rvalid,
    output logic        wnext,
    output logic [31:0] rdata
);
    logic [31:0] mem [0:(1 << 21) - 1];

    typedef enum logic [2:0] {
        M_IDLE, M_WAIT, M_RD, M_RACK, M_WR, M_WACK
    } mstate_t;

    mstate_t     st;
    logic [20:0] la;
    logic [31:0] lwdata;
    logic [3:0]  lwmask;
    logic [8:0]  ln;
    logic        lwe;
    logic [8:0]  k;
    logic [15:0] t;

    assign rvalid = (st == M_RD);
    assign wnext  = (st == M_WR);
    assign ack    = (st == M_RACK) || (st == M_WACK);
    assign rdata  = mem[la + k];

    always_ff @(posedge clk) begin
        if (rst) begin
            st <= M_IDLE;
            t  <= 16'd0;
        end else begin
            case (st)
                M_IDLE: if (req) begin
                    la     <= addr;
                    ln     <= len;
                    lwe    <= we;
                    lwdata <= wdata;
                    lwmask <= wmask;
                    k      <= 9'd0;
                    t      <= 16'(LAT);
                    st     <= M_WAIT;
                end
                M_WAIT: if (t == 16'd0) st <= lwe ? M_WR : M_RD;
                        else            t  <= t - 16'd1;
                M_RD: begin
                    if (k + 9'd1 == ln) st <= M_RACK;
                    else                k  <= k + 9'd1;
                end
                M_RACK: st <= M_IDLE;
                M_WR: begin
                    for (int b = 0; b < 4; b++)
                        if (lwmask[b])
                            mem[la + k][8 * b +: 8] <= lwdata[8 * b +: 8];
                    if (k + 9'd1 == ln) st <= M_WACK;
                    else                k  <= k + 9'd1;
                end
                M_WACK: st <= M_IDLE;
                default: st <= M_IDLE;
            endcase
        end
    end
endmodule


module tb #(
    parameter int BUF_WORDS  = 4,
    parameter     BOOT_HEX   = "boot.hex",
    parameter     TEXT_HEX   = "text.hex",
    parameter int TEXT_WORDS = 51
);
    // ------------------------------------------------------------------
    // Clock / reset
    // ------------------------------------------------------------------
    logic clk = 1'b0;
    logic rst = 1'b1;
    always #7.94 clk = ~clk;         // ~63 MHz

    integer cycles = 0;
    always_ff @(posedge clk) cycles <= cycles + 1;

    // ------------------------------------------------------------------
    // CPU (unmodified)
    // ------------------------------------------------------------------
    logic [31:0] cpu_result;
    logic        cpu_uart_wr;
    logic [7:0]  cpu_uart_data;
    logic        cpu_sdram_req, cpu_sdram_ready, cpu_sdram_we, cpu_sdram_done;
    logic [22:0] cpu_sdram_addr;
    logic [7:0]  cpu_sdram_wdata;
    logic [31:0] cpu_sdram_rdata;

    CPU #(.INIT_FILE(BOOT_HEX)) u_cpu (
        .clk             (clk),
        .reset           (rst),
        .result          (cpu_result),
        .uart_wr_en      (cpu_uart_wr),
        .uart_wr_data    (cpu_uart_data),
        .uart_busy       (1'b0),
        .sdram_mem_req   (cpu_sdram_req),
        .sdram_mem_ready (cpu_sdram_ready),
        .sdram_mem_we    (cpu_sdram_we),
        .sdram_mem_addr  (cpu_sdram_addr),
        .sdram_mem_wdata (cpu_sdram_wdata),
        .sdram_mem_done  (cpu_sdram_done),
        .sdram_mem_rdata (cpu_sdram_rdata),
        .video_fb_base   (),
        .video_enable    (),
        .video_display_valid(1'b1),
        .gpio_input      (1'b0)
    );

    // ------------------------------------------------------------------
    // CPU memory path
    // ------------------------------------------------------------------
    logic        c_req, c_we, c_ack, c_rvalid;
    logic [20:0] c_addr;
    logic [31:0] c_wdata;
    logic [3:0]  c_wmask;
    logic [8:0]  c_len;

    logic        mmio_req, mmio_we, mmio_done;
    logic [11:0] mmio_addr;
    logic [7:0]  mmio_wdata;
    logic [31:0] mmio_rdata;

    cpu_mem_adapter #(.BUF_WORDS(BUF_WORDS)) u_mem (
        .clk        (clk),
        .rst        (rst),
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

    // ------------------------------------------------------------------
    // GPU register / command interface
    // ------------------------------------------------------------------
    logic [6:0]  gpu_addr;
    logic [7:0]  gpu_wdata, gpu_rdata;
    logic        gpu_we, gpu_re;
    logic        cmd_valid, cmd_ready;
    logic [31:0] cmd_word;

    cpu_gpu_mmio u_mmio (
        .clk            (clk),
        .rst            (rst),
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
        .sdram_init_done(1'b1),
        .pll_locked     (1'b1),
        // no program loader in this testbench: the CPU is never held back
        .app_ready      (1'b0),
        .loader_fault   (1'b0),
        .underflow      (8'h00),
        .rx_valid       (1'b0),
        .rx_pop         (),
        .rx_data        (8'h00),
        .rx_overrun     (1'b0)
    );

    // ------------------------------------------------------------------
    // GPU command engine + arbiter + SDRAM model
    // ------------------------------------------------------------------
    logic        b_req, b_we, b_ack, b_rvalid, b_wnext;
    logic [20:0] b_addr;
    logic [31:0] b_wdata;
    logic [3:0]  b_wmask;
    logic [8:0]  b_len;

    logic [12:0] fb_base;
    logic        base_latched = 1'b0;
    logic [15:0] bg_color;
    logic [5:0]  layer_ctrl;
    logic [15:0] bitmap_key;
    logic        mark_req, line_start;
    logic [7:0]  line_num = 8'h00;

    logic        mem_req, mem_we, mem_ack, mem_rvalid, mem_wnext;
    logic [20:0] mem_addr;
    logic [31:0] mem_wdata, mem_rdata32;
    logic [3:0]  mem_wmask;
    logic [8:0]  mem_len;

    // no display in this testbench: the display client stays idle
    logic        a_ack, a_rvalid, a_wnext;

    /* verilator lint_off PINMISSING */
    gpu u_gpu (
        .clk       (clk),
        .rst       (rst),
        .addr      (gpu_addr),
        .wdata     (gpu_wdata),
        .we        (gpu_we),
        .re        (gpu_re),
        .rdata     (gpu_rdata),
        .ext_valid (cmd_valid),
        .ext_word  (cmd_word),
        .ext_ready (cmd_ready),
        .mem_req   (b_req),
        .mem_we    (b_we),
        .mem_addr  (b_addr),
        .mem_wdata (b_wdata),
        .mem_wmask (b_wmask),
        .mem_len   (b_len),
        .mem_ack   (b_ack),
        .mem_wnext (b_wnext),
        .mem_rvalid(b_rvalid),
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

    sdram_arb_rr u_arb (
        .clk     (clk),
        .rst     (rst),
        .a_req   (1'b0),
        .a_we    (1'b0),
        .a_addr  (21'h0),
        .a_wdata (32'h0),
        .a_wmask (4'h0),
        .a_len   (9'd1),
        .a_ack   (a_ack),
        .a_rvalid(a_rvalid),
        .a_wnext (a_wnext),
        .b_req   (b_req),
        .b_we    (b_we),
        .b_addr  (b_addr),
        .b_wdata (b_wdata),
        .b_wmask (b_wmask),
        .b_len   (b_len),
        .b_ack   (b_ack),
        .b_rvalid(b_rvalid),
        .b_wnext (b_wnext),
        .c_req   (c_req),
        .c_we    (c_we),
        .c_addr  (c_addr),
        .c_wdata (c_wdata),
        .c_wmask (c_wmask),
        .c_len   (c_len),
        .c_ack   (c_ack),
        .c_rvalid(c_rvalid),
        .c_wnext (),
        // the loader client is idle here; it is exercised by tb_program_loader
        .d_req   (1'b0),
        .d_we    (1'b0),
        .d_addr  (21'h0),
        .d_wdata (32'h0),
        .d_wmask (4'h0),
        .d_len   (9'd1),
        .d_ack   (),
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

    sdram_contract_model u_sdram (
        .clk   (clk),
        .rst   (rst),
        .req   (mem_req),
        .we    (mem_we),
        .addr  (mem_addr),
        .wdata (mem_wdata),
        .wmask (mem_wmask),
        .len   (mem_len),
        .ack   (mem_ack),
        .rvalid(mem_rvalid),
        .wnext (mem_wnext),
        .rdata (mem_rdata32)
    );

    // ------------------------------------------------------------------
    // Preload the program image at SDRAM word 0x1FC00 (CPU address 0x80000)
    // ------------------------------------------------------------------
    logic [31:0] preload [0:1023];

    initial begin
        for (int i = 0; i < (1 << 21); i++) u_sdram.mem[i] = 32'h0000_0000;
        $readmemh(TEXT_HEX, preload);
        for (int i = 0; i < TEXT_WORDS; i++)
            u_sdram.mem[21'h1_FC00 + i] = preload[i];
    end

    // ------------------------------------------------------------------
    // Monitors
    // ------------------------------------------------------------------
    logic [7:0]  uart_bytes [0:15];
    integer      uart_n = 0;
    integer      cmd_pushes = 0;
    integer      gpu_wr_bursts = 0;
    logic [20:0] gpu_wr_last = 21'h0;

    always_ff @(posedge clk) begin
        if (!rst) begin
            if (cpu_uart_wr) begin
                uart_bytes[uart_n] <= cpu_uart_data;
                uart_n <= uart_n + 1;
            end
            if (cmd_valid && cmd_ready) cmd_pushes <= cmd_pushes + 1;
            if (b_ack && b_we) begin
                gpu_wr_bursts <= gpu_wr_bursts + 1;
                gpu_wr_last   <= b_addr;
            end
        end
    end

    // Watchdog: shout if the bus goes quiet while the program has not ended.
    integer quiet = 0;
    always_ff @(posedge clk) begin
        if (rst || cpu_sdram_req || cpu_sdram_done) quiet <= 0;
        else if (quiet < 2000) quiet <= quiet + 1;
        else if (quiet == 2000) begin
            $display("[tb] STALL: pc=%08x cpu_fsm=%0d adapter=%0d result=%08x",
                     u_cpu.pc_out, u_cpu.control_fsm_inst.state,
                     u_mem.state, cpu_result);
            quiet <= 2001;
        end
    end

    // ------------------------------------------------------------------
    // Stimulus / checks
    // ------------------------------------------------------------------
    integer      i;
    logic [31:0] expected_t;

    initial begin
        expected_t = 32'h5566_7787;

        repeat (20) @(posedge clk);
        rst <= 1'b0;

        fork : wait_run
            begin
                wait (cpu_result == 32'h5A5A_5A5A);
            end
            begin
                #4_000_000;
                $fatal(1, "timeout at cycle %0d (result=%08x uart_n=%0d)",
                       cycles, cpu_result, uart_n);
            end
        join_any
        disable wait_run;

        repeat (10) @(posedge clk);

        // The program reports, in this order:
        //   [0]   SYS_STATUS low byte   (init_done | pll_locked | cmd_ready)
        //   [1]   GPU register 0x48 read-back (BG_COLOR low byte)
        //   [2:5] the SDRAM arithmetic result, little endian
        if (uart_n != 6)
            $fatal(1, "expected 6 UART bytes, got %0d", uart_n);

        // 1. MMIO read path (SYS_STATUS)
        if (uart_bytes[0] !== 8'h07)
            $fatal(1, "SYS_STATUS low byte = %02x, expected 07", uart_bytes[0]);
        $display("[tb] SYS_STATUS read OK: %02x", uart_bytes[0]);

        // 2. MMIO byte-register write + read-back of GPU 0x48 (BG_COLOR)
        if (bg_color !== 16'h001F)
            $fatal(1, "GPU bg_color = %04x, expected 001f", bg_color);
        if (uart_bytes[1] !== 8'h1F)
            $fatal(1, "GPU register 0x48 read-back = %02x, expected 1f", uart_bytes[1]);
        $display("[tb] GPU register write/read OK: bg_color = %04x", bg_color);

        // 3. the CPU really ran from SDRAM and its data path works
        for (i = 0; i < 4; i++) begin
            if (uart_bytes[2 + i] !== expected_t[8 * i +: 8])
                $fatal(1, "uart byte %0d = %02x, expected %02x",
                       2 + i, uart_bytes[2 + i], expected_t[8 * i +: 8]);
        end
        $display("[tb] CPU executes from SDRAM, data path OK: %02x %02x %02x %02x",
                 uart_bytes[2], uart_bytes[3], uart_bytes[4], uart_bytes[5]);

        // 4. command word assembly + FIFO entry
        if (cmd_pushes != 1)
            $fatal(1, "expected 1 command word pushed, got %0d", cmd_pushes);
        $display("[tb] GPU command FIFO OK: %0d word pushed", cmd_pushes);

        // 5. the GPU acted on it: CLEAR writes the draw buffer (word >= 0x10000)
        if (gpu_wr_bursts == 0 || gpu_wr_last < 21'h1_0000)
            $fatal(1, "GPU CLEAR did not reach the framebuffer (bursts=%0d last=%06x)",
                   gpu_wr_bursts, gpu_wr_last);
        $display("[tb] GPU CLEAR OK: %0d write bursts, last base word %06x",
                 gpu_wr_bursts, gpu_wr_last);

        $display("[tb] RESULT cycles=%0d buf_words=%0d", cycles, BUF_WORDS);
        $display("[tb] PASS");
        $finish;
    end

endmodule
