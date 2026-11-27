// ---------------------------------------------------------------------------
//  tb_program_loader -- UART image -> SDRAM -> CPU release, end to end
//
//  DUT (all real RTL):
//    27_CPU_GPU/program_loader.sv      the loader under test
//    27_CPU_GPU/uart_rx.sv             115200 8N1 receiver
//    20_UART/uart_tx.sv                reply transmitter ('K' / 'E' + code)
//    19_CPU/CPU.sv                     held in reset until the image verifies
//    27_CPU_GPU/cpu_mem_adapter.sv     CPU memory path
//    27_CPU_GPU/cpu_gpu_mmio.sv        register window (status bits 5 and 6)
//    27_CPU_GPU/sdram_arb_rr.sv        display / GPU / CPU / loader arbitration
//
//  STANDS IN FOR:
//    sdram_ctrl + the SDRAM chip  -> sdram_model_loader, which implements the
//                                    documented req/ack/rvalid/wnext contract
//                                    with masked word writes (LAT = 6)
//    gpu.sv                       -> a 128x8 register file + a command sink
//                                    (the real GPU is exercised by
//                                    tb_cpu_gpu_path / run_sim.sh)
//    the display scan-out client  -> an 8-word burst read of the framebuffer
//                                    region every 1000 clocks, checked word by
//                                    word, so loader writes must not disturb
//                                    display reads
//
//  The serial line is driven and sampled bit by bit at 115200 8N1 on a 63 MHz
//  clock, so the real baud divisors in uart_rx/uart_tx are used.
//
//  Run it with sim/run_loader_sim.sh.
// ---------------------------------------------------------------------------
`timescale 1ns/1ps

module sdram_model_loader #(
    parameter int LAT = 6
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
    parameter int  BUF_WORDS      = 4,
    parameter      BOOT_HEX       = "27_CPU_GPU/software/boot_stub.hex",
    parameter      TEXT_HEX       = "text.hex",
    parameter int  TEXT_WORDS     = 51,
    // Shortened for simulation (the design default is 12_600_000 = 200 ms).
    parameter int  TIMEOUT_CYCLES = 20_000
);
    localparam int  CLK_HZ     = 63_000_000;
    localparam int  BAUD       = 115_200;
    localparam int  BIT_CLKS   = CLK_HZ / BAUD;        // 546
    localparam int  TEXT_BYTES = TEXT_WORDS * 4;
    localparam logic [20:0] APP_WORD  = 21'h1_FC00;    // CPU address 0x0008_0000
    localparam int          PAD_WORDS = 80;            // phase-5 probe word index
    localparam logic [31:0] SENTINEL  = 32'h5A5A_5A5A;

    // ------------------------------------------------------------------
    // Clock / reset
    // ------------------------------------------------------------------
    logic clk = 1'b0;
    logic rst = 1'b1;
    always #7.94 clk = ~clk;                 // ~63 MHz

    integer cycles = 0;
    always_ff @(posedge clk) cycles <= cycles + 1;

    always_ff @(posedge clk)
        if (cycles == 30_000_000) $fatal(1, "[tb] global timeout at %0d cycles", cycles);

    // ------------------------------------------------------------------
    // Serial lines
    // ------------------------------------------------------------------
    logic rx_line = 1'b1;        // host -> FPGA
    logic tx_line;               // FPGA -> host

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

    // loader interface
    logic        app_ready, loader_fault;
    logic        loader_tx_pending, loader_tx_start;
    logic [7:0]  loader_tx_data;
    logic        loader_rx_pop;

    logic        uart_busy, uart_start;
    logic [7:0]  uart_data;
    logic [7:0]  uart_rx_data;
    logic        uart_rx_valid, uart_rx_pop, uart_rx_overrun;
    logic        mmio_rx_pop;

    // The CPU is held in reset exactly as in cpu_gpu_top.sv
    // (HOLD_CPU_UNTIL_LOADED = 1 there).
    logic cpu_reset;
    assign cpu_reset = rst | !app_ready;

    CPU #(.INIT_FILE(BOOT_HEX)) u_cpu (
        .clk             (clk),
        .reset           (cpu_reset),
        .result          (cpu_result),
        .uart_wr_en      (cpu_uart_wr),
        .uart_wr_data    (cpu_uart_data),
        .uart_busy       (uart_busy | loader_tx_pending),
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
    // UART
    // ------------------------------------------------------------------
    uart_rx #(.CLK_HZ(CLK_HZ), .BAUD(BAUD)) u_uart_rx (
        .clk    (clk),
        .rst    (rst),
        .rx     (rx_line),
        .data   (uart_rx_data),
        .valid  (uart_rx_valid),
        .pop    (uart_rx_pop),
        .overrun(uart_rx_overrun)
    );

    assign uart_start = loader_tx_pending ? loader_tx_start
                                          : (cpu_uart_wr && !uart_busy);
    assign uart_data  = loader_tx_pending ? loader_tx_data : cpu_uart_data;

    uart_transmitter #(.CLK_HZ(CLK_HZ), .BAUD(BAUD)) u_uart_tx (
        .clk    (clk),
        .rst    (rst),
        .data_in(uart_data),
        .start  (uart_start),
        .tx     (tx_line),
        .busy   (uart_busy)
    );

    // ------------------------------------------------------------------
    // Program loader + CPU memory path
    // ------------------------------------------------------------------
    logic        ldr_req, ldr_we, ldr_ack;
    logic [20:0] ldr_addr;
    logic [31:0] ldr_wdata;
    logic [3:0]  ldr_wmask;
    logic [8:0]  ldr_len;

    program_loader #(
        .TIMEOUT_CYCLES(TIMEOUT_CYCLES)
    ) u_loader (
        .clk        (clk),
        .rst        (rst),
        .rx_data    (uart_rx_data),
        .rx_valid   (uart_rx_valid),
        .rx_pop     (loader_rx_pop),
        .tx_start   (loader_tx_start),
        .tx_data    (loader_tx_data),
        .tx_busy    (uart_busy),
        .tx_pending (loader_tx_pending),
        .mem_req    (ldr_req),
        .mem_we     (ldr_we),
        .mem_addr   (ldr_addr),
        .mem_wdata  (ldr_wdata),
        .mem_wmask  (ldr_wmask),
        .mem_len    (ldr_len),
        .mem_ack    (ldr_ack),
        .app_ready  (app_ready),
        .fault      (loader_fault)
    );

    assign uart_rx_pop = loader_rx_pop | mmio_rx_pop;

    logic        c_req, c_we, c_ack, c_rvalid;
    logic [20:0] c_addr;
    logic [31:0] c_wdata;
    logic [3:0]  c_wmask;
    logic [8:0]  c_len;

    logic        mmio_req, mmio_we, mmio_done;
    logic [11:0] mmio_addr;
    logic [7:0]  mmio_wdata;
    logic [31:0] mmio_rdata;

    logic        mem_req, mem_we, mem_ack, mem_rvalid, mem_wnext;
    logic [20:0] mem_addr;
    logic [31:0] mem_wdata, mem_rdata32;
    logic [3:0]  mem_wmask;
    logic [8:0]  mem_len;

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
    // GPU stand-in: one byte-register file and a command-word sink, so the
    // loaded program's GPU accesses still complete. The real gpu.sv is
    // covered by tb_cpu_gpu_path.
    // ------------------------------------------------------------------
    logic [6:0]  gpu_addr;
    logic [7:0]  gpu_wdata, gpu_rdata;
    logic        gpu_we, gpu_re;
    logic        cmd_valid, cmd_ready;
    logic [31:0] cmd_word;
    logic [7:0]  greg [0:127];
    integer      cmd_pushes = 0;

    initial for (int i = 0; i < 128; i++) greg[i] = 8'h00;

    always_ff @(posedge clk) begin
        if (gpu_we) greg[gpu_addr] <= gpu_wdata;
        if (!rst && cmd_valid && cmd_ready) cmd_pushes <= cmd_pushes + 1;
    end

    assign gpu_rdata = greg[gpu_addr];
    assign cmd_ready = 1'b1;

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
        .app_ready      (app_ready),
        .loader_fault   (loader_fault),
        .underflow      (8'h00),
        .rx_valid       (uart_rx_valid),
        .rx_pop         (mmio_rx_pop),
        .rx_data        (uart_rx_data),
        .rx_overrun     (uart_rx_overrun)
    );

    // ------------------------------------------------------------------
    // Arbiter + SDRAM model
    // ------------------------------------------------------------------
    logic        a_ack, a_rvalid, a_wnext;
    logic        b_ack, b_rvalid, b_wnext;

    // Display client: an 8-word burst from framebuffer word 0x1_0000 every
    // 1000 clocks, every received word compared against the preloaded pattern.
    logic        a_req;
    logic [20:0] a_addr;
    logic [8:0]  a_len;
    integer      scan_cnt = 0;
    integer      scan_words = 0;
    integer      scan_bursts = 0;

    always_ff @(posedge clk) begin
        if (rst) begin
            a_req      <= 1'b0;
            a_addr     <= 21'h1_0000;
            a_len      <= 9'd8;
            scan_cnt   <= 0;
            scan_words <= 0;
        end else if (!a_req) begin
            a_req <= 1'b0;
            if (scan_cnt == 1000) begin
                scan_cnt   <= 0;
                scan_words <= 0;
                a_addr     <= 21'h1_0000;
                a_len      <= 9'd8;
                a_req      <= 1'b1;
            end else begin
                scan_cnt <= scan_cnt + 1;
            end
        end else if (a_ack) begin
            if (scan_words != 8)
                $fatal(1, "[tb] display burst got %0d of 8 words", scan_words);
            a_req      <= 1'b0;
            scan_bursts <= scan_bursts + 1;
        end else if (a_rvalid) begin
            if (mem_rdata32 !== (32'h1000_0000 + scan_words))
                $fatal(1, "[tb] display read %0d returned %08x",
                       scan_words, mem_rdata32);
            scan_words <= scan_words + 1;
        end
    end

    sdram_arb_rr u_arb (
        .clk     (clk),
        .rst     (rst),
        .a_req   (a_req),
        .a_we    (1'b0),
        .a_addr  (a_addr),
        .a_wdata (32'h0),
        .a_wmask (4'h0),
        .a_len   (a_len),
        .a_ack   (a_ack),
        .a_rvalid(a_rvalid),
        .a_wnext (a_wnext),
        .b_req   (1'b0),
        .b_we    (1'b0),
        .b_addr  (21'h0),
        .b_wdata (32'h0),
        .b_wmask (4'h0),
        .b_len   (9'd1),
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

    sdram_model_loader u_sdram (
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
    // Monitors
    // ------------------------------------------------------------------
    // The CPU must not execute anything before the loader releases it.
    always_ff @(posedge clk) begin
        if (!rst && !app_ready) begin
            if (u_cpu.pc_out !== 32'd0 || cpu_sdram_req)
                $fatal(1, "[tb] CPU was active while the loader owned the boot");
        end
    end

    // Every byte the CPU asks to transmit (it is not required to poll the
    // transmitter's busy flag, so the line itself is not used for this check).
    logic [7:0] cpu_tx_bytes [0:31];
    integer     cpu_tx_n = 0;
    always_ff @(posedge clk) begin
        if (!rst && cpu_uart_wr) begin
            cpu_tx_bytes[cpu_tx_n % 32] <= cpu_uart_data;
            cpu_tx_n <= cpu_tx_n + 1;
        end
    end

    // ------------------------------------------------------------------
    // Host reply queue. A real host listens while it sends, so the replies are
    // captured by a background receiver instead of only after a transfer.
    // ------------------------------------------------------------------
    logic [7:0] rsp_q [0:63];
    integer     rsp_wr = 0;
    integer     rsp_rd = 0;
    logic       listen_en = 1'b0;    // tx is undriven until the first reset

    initial begin : listener
        logic [7:0] b;
        logic       ok;
        while (!listen_en) @(posedge clk);
        forever begin
            uart_recv(b, ok, 20_000_000);
            if (ok) begin
                rsp_q[rsp_wr % 64] = b;
                rsp_wr = rsp_wr + 1;
            end
        end
    end

    // ------------------------------------------------------------------
    // Image
    // ------------------------------------------------------------------
    logic [31:0] img [0:1023];
    logic [7:0]  pbytes [0:4095];

    // ------------------------------------------------------------------
    // Serial helpers
    // ------------------------------------------------------------------
    task automatic uart_send(input logic [7:0] b);
        int k;
        begin
            rx_line = 1'b0;
            repeat (BIT_CLKS) @(posedge clk);
            for (k = 0; k < 8; k++) begin
                rx_line = b[k];
                repeat (BIT_CLKS) @(posedge clk);
            end
            rx_line = 1'b1;
            repeat (BIT_CLKS) @(posedge clk);
        end
    endtask

    task automatic uart_recv(output logic [7:0] b, output logic ok,
                             input int max_clks);
        int k;
        int guard;
        begin
            ok    = 1'b0;
            b     = 8'h00;
            guard = 0;
            while (tx_line !== 1'b0 && guard < max_clks) begin
                @(posedge clk);
                guard = guard + 1;
            end
            if (tx_line === 1'b0) begin
                repeat (BIT_CLKS + BIT_CLKS / 2) @(posedge clk);
                for (k = 0; k < 8; k++) begin
                    b[k] = tx_line;
                    repeat (BIT_CLKS) @(posedge clk);
                end
                ok = 1'b1;
            end
        end
    endtask

    task automatic expect_byte(input logic [7:0] exp, input int max_clks,
                               input string what);
        int guard;
        begin
            guard = 0;
            while ((rsp_wr == rsp_rd) && (guard < max_clks)) begin
                @(posedge clk);
                guard = guard + 1;
            end
            if (rsp_wr == rsp_rd)
                $fatal(1, "[tb] no reply while expecting %s (%02x)", what, exp);
            if (rsp_q[rsp_rd % 64] !== exp)
                $fatal(1, "[tb] %s: got %02x, expected %02x", what,
                       rsp_q[rsp_rd % 64], exp);
            rsp_rd = rsp_rd + 1;
        end
    endtask

    task automatic expect_silence(input int max_clks);
        int guard;
        begin
            guard = 0;
            while (guard < max_clks) begin
                if (rsp_wr != rsp_rd)
                    $fatal(1, "[tb] unexpected reply byte %02x",
                           rsp_q[rsp_rd % 64]);
                @(posedge clk);
                guard = guard + 1;
            end
        end
    endtask

    // Drop replies that belong to a previous phase (the CPU's own UART output
    // shares the transmitter, so it can be queued here as well).
    task automatic drain_replies;
        begin
            rsp_rd = rsp_wr;
        end
    endtask

    // The payload checksum: sum of little-endian 32-bit words, last word zero
    // padded, mod 2^32. Must match tools/send_program.py and program_loader.sv.
    function automatic logic [31:0] image_sum(input int len_bytes);
        logic [31:0] s, w;
        int          i, k;
        begin
            s = 32'd0;
            for (i = 0; i < len_bytes; i += 4) begin
                w = 32'd0;
                for (k = 0; k < 4; k++)
                    if (i + k < len_bytes) w[8 * k +: 8] = pbytes[i + k];
                s = s + w;
            end
            return s;
        end
    endfunction

    // Header + optional payload for `len_bytes` bytes of pbytes[].
    task automatic send_image(input int len_bytes, input logic [31:0] base,
                              input bit bad_csum, input bit payload_too);
        int          i;
        logic [31:0] sum, len32;
        begin
            sum = image_sum(len_bytes);
            if (bad_csum) sum = sum + 32'd1;

            uart_send(8'h52); uart_send(8'h56);       // 'R' 'V'
            uart_send(8'h50); uart_send(8'h31);       // 'P' '1'
            for (i = 0; i < 4; i++) uart_send(base[8 * i +: 8]);
            len32 = len_bytes;
            for (i = 0; i < 4; i++) uart_send(len32[8 * i +: 8]);
            for (i = 0; i < 4; i++) uart_send(sum[8 * i +: 8]);
            if (payload_too)
                for (i = 0; i < len_bytes; i++) uart_send(pbytes[i]);
        end
    endtask

    task automatic check_cpu_bytes(input string what);
        int base;
        begin
            if (cpu_tx_n < 6)
                $fatal(1, "[tb] %s: the CPU never reported (%0d bytes)",
                       what, cpu_tx_n);
            base = cpu_tx_n - 6;
            if (cpu_tx_bytes[(base + 0) % 32] !== 8'h27)
                $fatal(1, "[tb] %s: SYS_STATUS = %02x, expected 27 (app_ready set)",
                       what, cpu_tx_bytes[(base + 0) % 32]);
            if (cpu_tx_bytes[(base + 1) % 32] !== 8'h1F)
                $fatal(1, "[tb] %s: GPU 0x48 read-back = %02x, expected 1f",
                       what, cpu_tx_bytes[(base + 1) % 32]);
            if (cpu_tx_bytes[(base + 2) % 32] !== 8'h87 ||
                cpu_tx_bytes[(base + 3) % 32] !== 8'h77 ||
                cpu_tx_bytes[(base + 4) % 32] !== 8'h66 ||
                cpu_tx_bytes[(base + 5) % 32] !== 8'h55)
                $fatal(1, "[tb] %s: data path bytes %02x %02x %02x %02x",
                       what, cpu_tx_bytes[(base + 2) % 32],
                       cpu_tx_bytes[(base + 3) % 32],
                       cpu_tx_bytes[(base + 4) % 32],
                       cpu_tx_bytes[(base + 5) % 32]);
        end
    endtask

    // ------------------------------------------------------------------
    // Stimulus
    // ------------------------------------------------------------------
    integer guard;

    task automatic wait_cpu_run(input int max_clks);
        begin
            guard = 0;
            while (cpu_result !== SENTINEL && guard < max_clks) begin
                @(posedge clk);
                guard = guard + 1;
            end
            if (cpu_result !== SENTINEL)
                $fatal(1, "[tb] CPU never executed the loaded image (result=%08x pc=%08x cycles=%0d)",
                       cpu_result, u_cpu.pc_out, cycles);
        end
    endtask

    task automatic apply_reset;
        begin
            rst <= 1'b1;
            repeat (10) @(posedge clk);
            rst <= 1'b0;
            repeat (10) @(posedge clk);
        end
    endtask

    // Reset, let any frame that was in flight at the reset finish, then drop
    // stale replies (the CPU's own output shares the transmitter).
    task automatic quiesce;
        begin
            apply_reset();
            repeat (BIT_CLKS * 12) @(posedge clk);
            drain_replies();
        end
    endtask

    initial begin
        // SDRAM contents, framebuffer pattern, and the test image
        for (int m = 0; m < (1 << 21); m++) u_sdram.mem[m] = 32'h0000_0000;
        for (int m = 0; m < 16; m++)
            u_sdram.mem[21'h1_0000 + m] = 32'h1000_0000 + m;

        $readmemh(TEXT_HEX, img);
        for (int m = 0; m < TEXT_WORDS; m++) begin
            pbytes[4 * m + 0] = img[m][7:0];
            pbytes[4 * m + 1] = img[m][15:8];
            pbytes[4 * m + 2] = img[m][23:16];
            pbytes[4 * m + 3] = img[m][31:24];
        end
        for (int m = TEXT_BYTES; m < 4096; m++) pbytes[m] = 8'h00;

        repeat (20) @(posedge clk);
        rst <= 1'b0;
        repeat (10) @(posedge clk);
        listen_en = 1'b1;

        $display("[tb] image: %0d bytes, checksum %08x",
                 TEXT_BYTES, image_sum(TEXT_BYTES));

        if (app_ready) $fatal(1, "[tb] CPU released before any transfer");

        // ---- 1. bad magic ------------------------------------------------
        $display("[tb] phase 1: bad magic");
        uart_send(8'h00); uart_send(8'h00);
        uart_send(8'h00); uart_send(8'h00);
        expect_byte(8'h45, 300_000, "bad-magic reply");
        expect_byte(8'h01, 300_000, "bad-magic code");
        if (app_ready) $fatal(1, "[tb] CPU released after a bad magic");
        expect_silence(200_000);          // one report per garbage run, not four
        $display("[tb]   rejected, CPU still in reset");

        // ---- 2. checksum failure -----------------------------------------
        $display("[tb] phase 2: checksum failure");
        send_image(TEXT_BYTES, 32'h0008_0000, 1'b1, 1'b1);
        expect_byte(8'h45, 300_000, "bad-checksum reply");
        expect_byte(8'h04, 300_000, "bad-checksum code");
        if (app_ready) $fatal(1, "[tb] CPU released despite a checksum failure");
        $display("[tb]   rejected, CPU still in reset");

        // ---- 3. valid image (no reset: recovery must work) ---------------
        $display("[tb] phase 3: valid image");
        send_image(TEXT_BYTES, 32'h0008_0000, 1'b0, 1'b1);
        expect_byte(8'h4B, 300_000, "valid-image reply");
        if (!app_ready) $fatal(1, "[tb] CPU not released after a verified image");
        $display("[tb]   'K' received, CPU released");

        for (int m = 0; m < TEXT_WORDS; m++) begin
            if (u_sdram.mem[APP_WORD + m] !== img[m])
                $fatal(1, "[tb] SDRAM word %0d = %08x, expected %08x",
                       m, u_sdram.mem[APP_WORD + m], img[m]);
        end
        $display("[tb]   %0d words written to SDRAM word %05x (CPU 0x00080000)",
                 TEXT_WORDS, APP_WORD);

        wait_cpu_run(300_000);
        check_cpu_bytes("loaded image");
        $display("[tb]   CPU fetched and executed from SDRAM (result=%08x)",
                 cpu_result);

        for (int m = 0; m < 16; m++)
            if (u_sdram.mem[21'h1_0000 + m] !== (32'h1000_0000 + m))
                $fatal(1, "[tb] framebuffer word %0d was disturbed", m);

        // ---- 4. header validation ----------------------------------------
        $display("[tb] phase 4: header validation");
        quiesce();
        if (app_ready) $fatal(1, "[tb] app_ready survived a reset");

        send_image(4, 32'h0009_0000, 1'b0, 1'b0);
        expect_byte(8'h45, 200_000, "bad-base reply");
        expect_byte(8'h02, 200_000, "bad-base code");

        send_image(0, 32'h0008_0000, 1'b0, 1'b0);
        expect_byte(8'h45, 200_000, "zero-length reply");
        expect_byte(8'h03, 200_000, "zero-length code");

        send_image(32'h0080_0000, 32'h0008_0000, 1'b0, 1'b0);
        expect_byte(8'h45, 200_000, "oversize reply");
        expect_byte(8'h03, 200_000, "oversize code");
        if (app_ready) $fatal(1, "[tb] CPU released after a rejected header");
        $display("[tb]   base, zero length and oversize length rejected");

        // ---- 5. partial final word ---------------------------------------
        // The probe word is padded past the program image and past its .bss
        // (the running program starts writing src[]/dst[] right after boot),
        // so only the loader can touch it.
        $display("[tb] phase 5: partial final word (length %% 4 == 2)");
        quiesce();
        u_sdram.mem[APP_WORD + PAD_WORDS] = 32'hAABB_0000;
        for (int m = TEXT_BYTES; m < 4 * PAD_WORDS; m++) pbytes[m] = 8'h00;
        pbytes[4 * PAD_WORDS + 0] = 8'h13;    // addi x0, x0, 1
        pbytes[4 * PAD_WORDS + 1] = 8'h00;

        send_image(4 * PAD_WORDS + 2, 32'h0008_0000, 1'b0, 1'b1);
        expect_byte(8'h4B, 300_000, "partial-word reply");
        if (u_sdram.mem[APP_WORD + PAD_WORDS] !== 32'hAABB_0013)
            $fatal(1, "[tb] partial word = %08x, expected AABB0013 (only lanes 0 and 1 may be written)",
                   u_sdram.mem[APP_WORD + PAD_WORDS]);
        $display("[tb]   last word %08x: 2 bytes written, 2 preserved",
                 u_sdram.mem[APP_WORD + PAD_WORDS]);

        guard = 0;
        while (cpu_tx_n == 0 && guard < 300_000) begin
            @(posedge clk);
            guard = guard + 1;
        end
        while (cpu_tx_n < 6 && guard < 600_000) begin
            @(posedge clk);
            guard = guard + 1;
        end
        check_cpu_bytes("partial-word image");
        $display("[tb]   CPU ran the partially loaded image");

        // ---- 6. interrupted transfer --------------------------------------
        $display("[tb] phase 6: interrupted transfer (timeout)");
        quiesce();
        send_image(TEXT_BYTES, 32'h0008_0000, 1'b0, 1'b0);
        uart_send(pbytes[0]);
        uart_send(pbytes[1]);
        uart_send(pbytes[2]);
        expect_byte(8'h45, 200_000, "timeout reply");
        expect_byte(8'h07, 200_000, "timeout code");
        if (app_ready) $fatal(1, "[tb] CPU released after an interrupted transfer");
        $display("[tb]   timed out, CPU still in reset");

        if (scan_bursts < 2)
            $fatal(1, "[tb] display client only completed %0d bursts", scan_bursts);
        $display("[tb] display reads during loading: %0d bursts, all words correct",
                 scan_bursts);

        $display("[tb] RESULT cycles=%0d text_words=%0d", cycles, TEXT_WORDS);
        $display("[tb] PASS");
        $finish;
    end

endmodule
