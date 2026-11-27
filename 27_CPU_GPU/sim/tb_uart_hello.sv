// ---------------------------------------------------------------------------
//  tb_uart_hello -- runs software/uart_hello/app.S on the real CPU
//
//  DUT (real RTL):
//    19_CPU/CPU.sv                  boots from the 4 KiB BRAM stub, fetches and
//                                   executes the image from SDRAM, drives its
//                                   UART port
//    27_CPU_GPU/cpu_mem_adapter.sv  CPU memory port -> SDRAM bursts, MMIO split
//    20_UART/uart_tx.sv             115200 8N1 transmitter at 63 MHz
//
//  STANDS IN FOR:
//    program_loader.sv + SDRAM      the image is preloaded at SDRAM word
//                                   0x1FC00, which is CPU 0x0008_0000 -- the
//                                   address the loader writes. The loader
//                                   itself is covered by run_loader_sim.sh.
//
//  One 'K' is transmitted before the CPU is released, reproducing the board's
//  timing: app_ready is set when the image verifies, while the loader's reply
//  byte is still shifting out. A program that wrote UART_DATA without polling
//  UART_STAT would lose its first bytes here, exactly as it would on a board.
//
//  Run it with sim/run_uart_hello_sim.sh.
// ---------------------------------------------------------------------------
`timescale 1ns/1ps

// The documented sdram_ctrl client contract: req/we/addr/wdata/wmask/len are
// held until ack; a read streams one word per rvalid. Masked word writes.
module sdram_model_hello #(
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
    parameter      BOOT_HEX  = "27_CPU_GPU/software/boot_stub.hex",
    parameter      APP_HEX   = "uart_hello.hex",
    parameter int  APP_WORDS = 64,
    parameter int  BUF_WORDS = 4
);
    localparam int          CLK_HZ   = 63_000_000;
    localparam int          BAUD     = 115_200;
    localparam int          BIT_CLKS = CLK_HZ / BAUD;   // 546
    localparam logic [20:0] APP_WORD = 21'h1_FC00;      // CPU 0x0008_0000

    // ------------------------------------------------------------------
    // Clock / reset
    // ------------------------------------------------------------------
    logic clk     = 1'b0;
    logic rst     = 1'b1;        // transmitter / memory model
    logic cpu_rst = 1'b1;        // CPU + adapter, released after the 'K'

    always #7.94 clk = ~clk;     // ~63 MHz

    integer cycles = 0;
    always_ff @(posedge clk) cycles <= cycles + 1;

    // ------------------------------------------------------------------
    // CPU and its memory path
    // ------------------------------------------------------------------
    logic [31:0] cpu_result;
    logic        cpu_uart_wr;
    logic [7:0]  cpu_uart_data;
    logic        cpu_sdram_req, cpu_sdram_ready, cpu_sdram_we, cpu_sdram_done;
    logic [22:0] cpu_sdram_addr;
    logic [7:0]  cpu_sdram_wdata;
    logic [31:0] cpu_sdram_rdata;

    logic        mem_req, mem_we, mem_ack, mem_rvalid, mem_wnext;
    logic [20:0] mem_addr;
    logic [31:0] mem_wdata, mem_rdata;
    logic [3:0]  mem_wmask;
    logic [8:0]  mem_len;

    logic        mmio_req, mmio_we, mmio_done;
    logic [11:0] mmio_addr;
    logic [7:0]  mmio_wdata;
    logic [31:0] mmio_rdata;

    CPU #(
        .INIT_FILE(BOOT_HEX)
    ) u_cpu (
        .clk          (clk),
        .reset        (cpu_rst),
        .result       (cpu_result),
        .uart_wr_en   (cpu_uart_wr),
        .uart_wr_data (cpu_uart_data),
        .uart_busy    (uart_busy),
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

    cpu_mem_adapter #(
        .BUF_WORDS(BUF_WORDS)
    ) u_adapter (
        .clk      (clk),
        .rst      (cpu_rst),
        .req      (cpu_sdram_req),
        .req_ready(cpu_sdram_ready),
        .we       (cpu_sdram_we),
        .addr     (cpu_sdram_addr),
        .wdata    (cpu_sdram_wdata),
        .done     (cpu_sdram_done),
        .rdata    (cpu_sdram_rdata),
        .mem_req  (mem_req),
        .mem_we   (mem_we),
        .mem_addr (mem_addr),
        .mem_wdata(mem_wdata),
        .mem_wmask(mem_wmask),
        .mem_len  (mem_len),
        .mem_ack  (mem_ack),
        .mem_rvalid(mem_rvalid),
        .mem_rdata(mem_rdata),
        .mmio_req (mmio_req),
        .mmio_we  (mmio_we),
        .mmio_addr(mmio_addr),
        .mmio_wdata(mmio_wdata),
        .mmio_done(mmio_done),
        .mmio_rdata(mmio_rdata)
    );

    // The program never touches the GPU / peripheral register window.
    assign mmio_done  = 1'b1;
    assign mmio_rdata = 32'h0000_0000;

    sdram_model_hello u_sdram (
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
        .rdata (mem_rdata)
    );

    // ------------------------------------------------------------------
    // UART transmitter, driven exactly as cpu_gpu_top.sv drives it
    // ------------------------------------------------------------------
    logic       boot_reply_start = 1'b0;   // stand-in for the loader's 'K'
    logic       uart_start;
    logic [7:0] uart_data;
    logic       uart_busy;
    logic       tx_line;

    assign uart_start = boot_reply_start | (cpu_uart_wr && !uart_busy);
    assign uart_data  = boot_reply_start ? 8'h4B : cpu_uart_data;

    uart_transmitter #(
        .CLK_HZ(CLK_HZ),
        .BAUD  (BAUD)
    ) u_uart_tx (
        .clk    (clk),
        .rst    (rst),
        .data_in(uart_data),
        .start  (uart_start),
        .tx     (tx_line),
        .busy   (uart_busy)
    );

    // ------------------------------------------------------------------
    // Serial receiver (samples the real tx line, 8N1)
    // ------------------------------------------------------------------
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

    task automatic expect_byte(input logic [7:0] exp, input string what);
        logic [7:0] b;
        logic       ok;
        begin
            uart_recv(b, ok, 2_000_000);
            if (!ok)
                $fatal(1, "[tb] %s: no byte on the line (expected %02x)",
                       what, exp);
            if (b !== exp)
                $fatal(1, "[tb] %s: got %02x, expected %02x", what, b, exp);
            $display("[tb]   received %02x", b);
        end
    endtask

    // ------------------------------------------------------------------
    // Stimulus
    // ------------------------------------------------------------------
    logic [7:0] idle_byte;
    logic       idle_ok;

    initial begin
        // SDRAM image at the loader's target address.
        for (int m = 0; m < (1 << 21); m++) u_sdram.mem[m] = 32'h0000_0000;
        $readmemh(APP_HEX, u_sdram.mem, APP_WORD, APP_WORD + APP_WORDS - 1);
        $display("[tb] image: %0d words at SDRAM word %05x (CPU 0x0008_0000)",
                 APP_WORDS, APP_WORD);

        repeat (10) @(posedge clk);

        // Release the transmitter, queue the loader's reply byte, then release
        // the CPU while that byte is still on the line.
        rst              <= 1'b0;
        boot_reply_start <= 1'b1;
        @(posedge clk);
        boot_reply_start <= 1'b0;
        repeat (4) @(posedge clk);
        cpu_rst <= 1'b0;
        $display("[tb] CPU released while the reply byte is still sending");

        expect_byte(8'h4B, "loader reply 'K'");
        expect_byte(8'h43, "'C'");
        expect_byte(8'h50, "'P'");
        expect_byte(8'h55, "'U'");
        expect_byte(8'h20, "' '");
        expect_byte(8'h4F, "'O'");
        expect_byte(8'h4B, "'K'");
        expect_byte(8'h0A, "newline");

        // The idle loop must stay silent.
        for (int i = 0; i < 3; i++) begin
            uart_recv(idle_byte, idle_ok, BIT_CLKS * 2);
            if (idle_ok)
                $fatal(1, "[tb] unexpected extra byte %02x after the message",
                       idle_byte);
        end

        $display("[tb] PASS: CPU OK received from the CPU's own UART (%0d cycles)",
                 cycles);
        $finish;
    end

    always_ff @(posedge clk)
        if (cycles == 20_000_000)
            $fatal(1, "[tb] timeout at %0d cycles (pc=%08x result=%08x)",
                   cycles, u_cpu.pc_out, cpu_result);
endmodule
