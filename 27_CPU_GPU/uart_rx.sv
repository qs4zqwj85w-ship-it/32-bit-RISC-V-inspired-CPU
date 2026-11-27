// ============================================================================
//  uart_rx -- 8N1 receiver for the program-download path
// ----------------------------------------------------------------------------
//  WHY THIS FILE EXISTS
//  19_CPU/CPU.sv can already fetch instructions from SDRAM: the control FSM
//  has FETCH / FETCH_WAIT states that wait for sdram_mem_ready / sdram_mem_done
//  (18_control_fsm/control_fsm.sv). What the project did not have is any way
//  to get a program into SDRAM at power-on: the only serial port wired up is
//  20_UART/uart_tx.sv (transmitter only) and run.sh hard-codes a 4 KiB image
//  loaded through program.hex into the BRAM.
//
//  This receiver is shared by two consumers:
//    - program_loader.sv, which pops the bytes of a program image directly and
//      writes it into SDRAM before the CPU is released (the normal boot path,
//      protocol in program_loader.sv and GPU_extension.md section 11);
//    - the CPU, through the UART_RX_DATA register (cpu_gpu_mmio.sv), once the
//      loader is done. The loader stops popping in its finished state, so the
//      two consumers never take the same byte.
//
//  This module is optional: remove it (and its four MMIO registers and the
//  loader) if you boot everything from the 4 KiB BRAM.
// ============================================================================

module uart_rx #(
    parameter integer CLK_HZ = 63_000_000,   // must match the clock this runs on
    parameter integer BAUD   = 115_200
) (
    input  logic       clk,
    input  logic       rst,       // active high
    input  logic       rx,        // raw pin, idle high

    output logic [7:0] data,      // last complete byte
    output logic       valid,     // data is unread
    input  logic       pop,       // one-cycle pulse: consume data
    output logic       overrun    // a byte completed while valid was still set
);

    localparam integer CLKS_PER_BIT = CLK_HZ / BAUD;
    localparam integer CLKS_HALF    = CLKS_PER_BIT / 2;

    localparam logic [15:0] FULL_C = 16'(CLKS_PER_BIT);
    localparam logic [15:0] HALF_C = 16'(CLKS_HALF);

    // ------------------------------------------------------------------
    // Pin synchroniser
    // ------------------------------------------------------------------
    logic rx_meta, rx_sync;
    always_ff @(posedge clk) begin
        if (rst) begin
            rx_meta <= 1'b1;
            rx_sync <= 1'b1;
        end else begin
            rx_meta <= rx;
            rx_sync <= rx_meta;
        end
    end

    // ------------------------------------------------------------------
    // Receiver
    // ------------------------------------------------------------------
    typedef enum logic [1:0] {
        S_IDLE,
        S_START,
        S_DATA,
        S_STOP
    } state_t;

    state_t      state;
    logic [15:0] cnt;
    logic [2:0]  bit_idx;
    logic [7:0]  sh;
    logic [7:0]  data_q;
    logic        valid_q;

    assign data  = data_q;
    assign valid = valid_q;

    always_ff @(posedge clk) begin
        if (rst) begin
            state   <= S_IDLE;
            cnt     <= 16'd0;
            bit_idx <= 3'd0;
            sh      <= 8'd0;
            data_q  <= 8'd0;
            valid_q <= 1'b0;
            overrun <= 1'b0;
        end else begin
            if (valid_q && pop)
                valid_q <= 1'b0;

            unique case (state)

                // Wait for a falling edge (start bit).
                S_IDLE: begin
                    if (!rx_sync) begin
                        cnt   <= HALF_C;      // sample the middle of the start bit
                        state <= S_START;
                    end
                end

                // Confirm the start bit is still low at its middle.
                S_START: begin
                    if (cnt == 16'd0) begin
                        if (!rx_sync) begin
                            bit_idx <= 3'd0;
                            sh      <= 8'd0;
                            cnt     <= FULL_C;
                            state   <= S_DATA;
                        end else begin
                            state <= S_IDLE;  // glitch
                        end
                    end else begin
                        cnt <= cnt - 16'd1;
                    end
                end

                // Eight data bits, LSB first.
                S_DATA: begin
                    if (cnt == 16'd0) begin
                        if (bit_idx == 3'd7) begin
                            data_q <= {rx_sync, sh[7:1]};
                            cnt    <= FULL_C;
                            state  <= S_STOP;
                        end else begin
                            sh      <= {rx_sync, sh[7:1]};
                            bit_idx <= bit_idx + 3'd1;
                            cnt     <= FULL_C;
                        end
                    end else begin
                        cnt <= cnt - 16'd1;
                    end
                end

                // Stop bit.
                S_STOP: begin
                    if (cnt == 16'd0) begin
                        if (rx_sync) begin
                            if (valid_q)
                                overrun <= 1'b1;
                            valid_q <= 1'b1;     // data_q was latched in S_DATA
                        end
                        state <= S_IDLE;
                    end else begin
                        cnt <= cnt - 16'd1;
                    end
                end

                default: state <= S_IDLE;

            endcase
        end
    end

endmodule
