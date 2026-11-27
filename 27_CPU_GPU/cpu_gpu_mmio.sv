// ============================================================================
//  cpu_gpu_mmio -- CPU register window  ->  Tiny GPU command/register bus
// ----------------------------------------------------------------------------
//  The original Tiny GPU is a slave device: an external host (RP2040 / RP2350)
//  writes it over SPI or HSTX and every SPI transaction lands on an 8-bit
//  register bus (rtl/vdp/spi_slave.sv -> rtl/vdp/gpu.sv .addr/.wdata/.we/.re).
//  Here the CPU is the host and drives that same 8-bit bus directly, plus the
//  word-wide command entry that the GPU exposes for the HSTX link:
//
//     rtl/vdp/gpu.sv  .ext_valid / .ext_word / .ext_ready
//
//  Why the word entry instead of the 0x30 CMD register: the GPU's byte
//  assembler at 0x30 drops a command word and sets the overflow flag when the
//  FIFO is full (gpu.sv: `if (!push) overflow <= 1'b1;`). The ext_* entry
//  instead deasserts ext_ready when the FIFO is full (gpu.sv:
//  `ext_ready = !reg_push && !flush && not_full`), so a host that holds
//  ext_valid until ext_ready observes no loss. This module uses ext_* for
//  command words and stalls the CPU on a full FIFO.
//
//  REGISTER MAP (CPU byte address = 0x0080_0000 + offset):
//    +0x000  GPU_CMD       W   one 32-bit command word, pushed into the FIFO
//                              when all four byte lanes have been written.
//                              Write it with a single 32-bit store (sw).
//                              Stalls the CPU while the FIFO is full.
//    +0x004  GPU_STATUS    R   bit0 busy, bit1 error, bit2 FIFO overflow.
//                              Reading clears error and overflow, exactly like
//                              the GPU's own 0x40 register.
//    +0x008  SYS_STATUS    R   bit0 sdram init done, bit1 both PLLs locked,
//                              bit2 command FIFO can accept a word now,
//                              bit3 UART RX byte available,
//                              bit4 UART RX overrun,
//                              bit5 program_loader released the CPU (the
//                                   program was received and verified),
//                              bit6 program_loader rejected a transfer,
//                              [15:8] display line underflow count
//                              (saturating).
//    +0x00C  GPU_REG_SEL   W   select a GPU byte register (0x00..0x7F).
//    +0x010  GPU_REG_DATA  RW  read/write the selected GPU byte register.
//                              Writes to 0x30 are refused on purpose: use
//                              GPU_CMD so a full FIFO stalls instead of
//                              dropping a word.
//    +0x014  GPU_CMD_FLUSH W   write bit0 = 1 to flush the GPU FIFO and this
//                              module's partially assembled command word.
//    +0x100  UART_RX_DATA  R   pop one received byte (use lbu).
//    +0x104  UART_RX_STATUS R  bit0 byte available, bit1 overrun.
//
//  Byte-lane rule: GPU_CMD uses all four lanes of a 32-bit store. Every other
//  register acts on lane 0 only (offset +0), so `sb` and `sw` both work.
// ============================================================================

module cpu_gpu_mmio (
    input  logic        clk,
    input  logic        rst,

    // ---- request from cpu_mem_adapter (same handshake as the SDRAM client) ----
    input  logic        req,
    output logic        done,
    input  logic        we,
    input  logic [11:0] addr,
    input  logic [7:0]  wdata,
    output logic [31:0] rdata,

    // ---- GPU 8-bit register bus (gpu.sv .addr/.wdata/.we/.re/.rdata) ----
    output logic [6:0]  gpu_addr,
    output logic [7:0]  gpu_wdata,
    output logic        gpu_we,
    output logic        gpu_re,
    input  logic [7:0]  gpu_rdata,

    // ---- GPU word command entry (gpu.sv .ext_valid/.ext_word/.ext_ready) ----
    output logic        cmd_valid,
    output logic [31:0] cmd_word,
    input  logic        cmd_ready,

    // ---- status inputs ----
    input  logic        sdram_init_done,
    input  logic        pll_locked,
    input  logic        app_ready,
    input  logic        loader_fault,
    input  logic [7:0]  underflow,
    input  logic        rx_valid,
    output logic        rx_pop,
    input  logic [7:0]  rx_data,
    input  logic        rx_overrun
);

    // ------------------------------------------------------------------
    // Register offsets inside the 4 KiB window
    // ------------------------------------------------------------------
    localparam logic [11:0] A_CMD        = 12'h000;
    localparam logic [11:0] A_GPU_STATUS = 12'h004;
    localparam logic [11:0] A_SYS_STATUS = 12'h008;
    localparam logic [11:0] A_REG_SEL    = 12'h00C;
    localparam logic [11:0] A_REG_DATA   = 12'h010;
    localparam logic [11:0] A_CMD_FLUSH  = 12'h014;
    localparam logic [11:0] A_RX_DATA    = 12'h100;
    localparam logic [11:0] A_RX_STATUS  = 12'h104;

    localparam logic [6:0] GPU_A_STATUS = 7'h40;   // gpu.sv A_STATUS
    localparam logic [6:0] GPU_A_CMD    = 7'h30;   // gpu.sv A_CMD

    // ------------------------------------------------------------------
    // Request latches
    // ------------------------------------------------------------------
    logic [11:0] addr_q;
    logic [7:0]  wdata_q;

    // Register index with the byte-lane bits cleared: GPU_CMD is written one
    // byte lane at a time (the CPU turns one 32-bit store into four byte
    // writes), so the low two address bits must not take part in the decode.
    wire [11:0] reg_idx = {addr_q[11:2], 2'b00};

    logic [6:0]  reg_sel;          // GPU_REG_SEL shadow

    // Command-word assembler: the CPU's internal adapter turns one `sw` into
    // four single-byte services, so a command word arrives one lane at a time.
    logic [31:0] asm_data;
    logic [3:0]  asm_have;
    logic [31:0] push_value;
    logic [31:0] push_word_q;
    logic        push_done_q;

    typedef enum logic [1:0] {
        S_IDLE,
        S_OP,      // register write, or last lane of a command word
        S_RD,      // register read (combinational data + done)
        S_PUSH     // hold the word until the GPU FIFO accepts it
    } state_t;

    state_t state;

    always_comb begin
        push_value = asm_data;
        push_value[8 * addr_q[1:0] +: 8] = wdata_q;
    end

    // ------------------------------------------------------------------
    // Effects and bus outputs (combinational, one cycle per request)
    // ------------------------------------------------------------------
    assign done = (state == S_OP) || (state == S_RD) || push_done_q;

    assign cmd_valid = (state == S_PUSH);
    assign cmd_word  = push_word_q;

    always_comb begin
        gpu_addr  = 7'h00;
        gpu_wdata = 8'h00;
        gpu_we    = 1'b0;
        gpu_re    = 1'b0;
        rx_pop    = 1'b0;

        if (state == S_OP) begin
            unique case (reg_idx)
                A_REG_DATA: begin
                    if (addr_q[1:0] == 2'b00 && reg_sel != GPU_A_CMD) begin
                        gpu_we    = 1'b1;
                        gpu_addr  = reg_sel;
                        gpu_wdata = wdata_q;
                    end
                end
                A_CMD_FLUSH: begin
                    if (addr_q[1:0] == 2'b00) begin
                        gpu_we    = 1'b1;
                        gpu_addr  = GPU_A_STATUS;
                        gpu_wdata = 8'h01;     // gpu.sv: flush the FIFO
                    end
                end
                default: ;
            endcase
        end else if (state == S_RD) begin
            unique case (reg_idx)
                A_GPU_STATUS: begin
                    gpu_re   = 1'b1;
                    gpu_addr  = GPU_A_STATUS;   // also clears error/overflow
                end
                A_REG_DATA: begin
                    gpu_re   = 1'b1;
                    gpu_addr  = reg_sel;
                end
                A_RX_DATA: begin
                    rx_pop   = 1'b1;
                end
                default: ;
            endcase
        end
    end

    always_comb begin
        unique case (reg_idx)
            A_GPU_STATUS: rdata = {29'b0, gpu_rdata[2:0]};
            A_SYS_STATUS: rdata = {16'b0, underflow,
                                   1'b0, loader_fault, app_ready,
                                   rx_overrun, rx_valid, cmd_ready,
                                   pll_locked, sdram_init_done};
            A_REG_DATA:   rdata = {24'b0, gpu_rdata};
            A_RX_DATA:    rdata = {24'b0, rx_data};
            A_RX_STATUS:  rdata = {30'b0, rx_overrun, rx_valid};
            default:      rdata = 32'b0;
        endcase
    end

    // ------------------------------------------------------------------
    // Main FSM
    // ------------------------------------------------------------------
    always_ff @(posedge clk) begin
        if (rst) begin
            state       <= S_IDLE;
            addr_q      <= 12'b0;
            wdata_q     <= 8'b0;
            reg_sel     <= 7'b0;
            asm_data    <= 32'b0;
            asm_have    <= 4'b0;
            push_word_q <= 32'b0;
            push_done_q <= 1'b0;
        end else begin
            push_done_q <= 1'b0;

            case (state)

                // ------------------------------------------------------
                S_IDLE: begin
                    if (req) begin
                        addr_q  <= addr;
                        wdata_q <= wdata;
                        state   <= we ? S_OP : S_RD;
                    end
                end

                // ------------------------------------------------------
                S_OP: begin
                    unique case (reg_idx)
                        A_CMD: begin
                            asm_data[8 * addr_q[1:0] +: 8] <= wdata_q;
                            asm_have[addr_q[1:0]]          <= 1'b1;
                            if ((asm_have | (4'b0001 << addr_q[1:0])) == 4'hF) begin
                                // fourth lane: the word is complete
                                push_word_q <= push_value;
                                asm_have    <= 4'b0;
                                state       <= S_PUSH;
                            end else begin
                                state <= S_IDLE;
                            end
                        end
                        A_REG_SEL: begin
                            if (addr_q[1:0] == 2'b00)
                                reg_sel <= wdata_q[6:0];
                            state <= S_IDLE;
                        end
                        A_CMD_FLUSH: begin
                            asm_have <= 4'b0;
                            asm_data <= 32'b0;
                            state    <= S_IDLE;
                        end
                        default: state <= S_IDLE;
                    endcase
                end

                // ------------------------------------------------------
                S_RD: begin
                    state <= S_IDLE;
                end

                // ------------------------------------------------------
                S_PUSH: begin
                    if (cmd_ready) begin
                        push_done_q <= 1'b1;
                        state       <= S_IDLE;
                    end
                end

                // ------------------------------------------------------
                default: state <= S_IDLE;

            endcase
        end
    end

endmodule
