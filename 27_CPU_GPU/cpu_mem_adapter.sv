// ============================================================================
//  cpu_mem_adapter -- CPU SDRAM client port  ->  sdram_arb_rr client "c"
//                     plus the split between SDRAM and the register window
// ----------------------------------------------------------------------------
//  WHAT THE CPU ACTUALLY EXPORTS
//  19_CPU/CPU.sv (unmodified) exports one memory port for everything that is
//  not the 4 KiB BRAM and not the legacy 0x1000_00xx MMIO block:
//
//     sdram_mem_req   request, held until sdram_mem_ready
//     sdram_mem_ready acceptance (this module's req_ready)
//     sdram_mem_we    1 = store, 0 = load or instruction fetch
//     sdram_mem_addr  23-bit BYTE OFFSET from 19_CPU/CPU.sv's SDRAM_BASE
//                     (32'h0000_1000), i.e. offset = cpu_address - 0x1000
//     sdram_mem_wdata one BYTE (the CPU's internal sdram_adapter splits an
//                     SH into 2 and an SW into 4 single-byte services)
//     sdram_mem_done  one-cycle completion pulse
//     sdram_mem_rdata 32-bit aligned word of the containing address
//                     (the CPU's internal adapter extracts byte/halfword)
//
//  Because the CPU's internal adapter does the split, this module can never
//  see a whole 32-bit store: every store arrives as one byte per transaction.
//  It therefore writes a single byte lane per SDRAM transaction using the
//  controller's write mask (no read-modify-write). Consequence: SW = 4 SDRAM
//  transactions, SH = 2, SB = 1. Fixing that needs a wider CPU port (see
//  GPU_extension.md, "Known limitations").
//
//  WHAT THIS MODULE DOES
//   1. Address split: offsets inside MMIO_WINDOW go to the GPU/peripheral
//      register block (cpu_gpu_mmio.sv) and never touch SDRAM.
//   2. Loads inside [RAM_LO, RAM_HI] are served from a 1-line read-ahead
//      buffer (BUF_WORDS words) that is filled with one SDRAM burst. This is
//      what makes instruction fetch from SDRAM affordable: a sequential
//      fetch stream hits 3 of every 4 fetches, and a fetch miss costs one
//      burst instead of one single-word read.
//   3. Stores write through and invalidate the line only if they hit it.
//   4. The framebuffer region is deliberately NOT buffered, so the CPU always
//      sees what the GPU has just drawn there (no cache coherence problem).
//
//  HAND SHAKE CONTRACT (both sides measured against the RTL, not assumed)
//   CPU side : accepted while req_ready is high; done is registered and
//              asserted at least one full cycle after acceptance, which is
//              what 18_control_fsm/control_fsm.sv requires (FETCH ->
//              FETCH_WAIT -> done, MEMORY -> MEMORY_WAIT -> done,
//              MEMORY -> SDRAM_WAIT -> done).
//   SDRAM side: req/we/addr/wdata/wmask/len held until ack, exactly the
//              sdram_ctrl contract documented in
//              third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv.
// ============================================================================

module cpu_mem_adapter #(
    // --- address map, in CPU byte offsets (offset = cpu_address - 0x1000) ---
    parameter logic [22:0] MMIO_OFFSET = 23'h7F_F000,  // CPU 0x0080_0000
    parameter logic [22:0] RAM_LO      = 23'h07_F000,  // CPU 0x0008_0000
    parameter logic [22:0] RAM_HI      = 23'h7F_EFFF,  // CPU 0x007F_FFFF
    // --- read-ahead line size in 32-bit words. 1 disables read-ahead. ---
    parameter int          BUF_WORDS   = 4
) (
    input  logic        clk,
    input  logic        rst,

    // ---- CPU memory port (19_CPU/CPU.sv sdram_mem_* port, unchanged) ----
    input  logic        req,
    output logic        req_ready,
    input  logic        we,
    input  logic [22:0] addr,
    input  logic [7:0]  wdata,
    output logic        done,
    output logic [31:0] rdata,

    // ---- shared SDRAM, client "c" of sdram_arb_rr ----
    output logic        mem_req,
    output logic        mem_we,
    output logic [20:0] mem_addr,
    output logic [31:0] mem_wdata,
    output logic [3:0]  mem_wmask,
    output logic [8:0]  mem_len,
    input  logic        mem_ack,
    input  logic        mem_rvalid,
    input  logic [31:0] mem_rdata,

    // ---- GPU / peripheral register window (cpu_gpu_mmio.sv) ----
    output logic        mmio_req,
    output logic        mmio_we,
    output logic [11:0] mmio_addr,
    output logic [7:0]  mmio_wdata,
    input  logic        mmio_done,
    input  logic [31:0] mmio_rdata
);

    // ------------------------------------------------------------------
    // Address decode
    // ------------------------------------------------------------------
    // The register window is 4 KiB aligned, so comparing the 11 page bits is
    // exactly equivalent to comparing the whole address range.
    wire is_mmio = (addr[22:12] == MMIO_OFFSET[22:12]);
    wire is_ram  = (addr >= RAM_LO) && (addr <= RAM_HI);

    // Line geometry. RAM_LO is 4 KiB aligned and BUF_WORDS is a power of two,
    // so an aligned line never straddles an SDRAM row boundary
    // (sdram_ctrl requires addr[7:0] + len <= 256).
    localparam logic [20:0] LINE_MASK = ~(21'(BUF_WORDS) - 21'd1);

    wire [20:0] word_addr = addr[22:2];                       // 21-bit word address
    wire [20:0] line_base = word_addr & LINE_MASK;

    // ------------------------------------------------------------------
    // Read-ahead line
    // ------------------------------------------------------------------
    logic [31:0] line_data [0:BUF_WORDS-1];
    logic [20:0] line_tag;
    logic        line_valid;
    logic        use_buf_q;      // the active SDRAM read is a line fill

    integer      fill_idx;
    integer      sel_word;      // word index inside the line for this address
    integer      rd_sel;        // word index actually returned by S_RD

    wire tag_hit = line_valid && (line_tag == line_base);

    // ------------------------------------------------------------------
    // Request latches
    // ------------------------------------------------------------------
    logic        we_q;
    logic [22:0] addr_q;
    logic [7:0]  wdata_q;
    logic [20:0] base_q;

    typedef enum logic [2:0] {
        S_IDLE,
        S_MMIO,
        S_HIT,
        S_RD,
        S_WR
    } state_t;

    state_t state;

    assign req_ready = (state == S_IDLE) && !done;

    // ------------------------------------------------------------------
    // SDRAM / MMIO request outputs (combinational, stable while in state)
    // ------------------------------------------------------------------
    assign mem_req   = (state == S_RD) || (state == S_WR);
    assign mem_we    = (state == S_WR);
    assign mem_addr  = (state == S_RD) && use_buf_q ? base_q : addr_q[22:2];
    assign mem_len   = ((state == S_RD) && use_buf_q) ? 9'(BUF_WORDS) : 9'd1;
    assign mem_wmask = 4'b0001 << addr_q[1:0];       // one byte lane per store
    assign mem_wdata = {4{wdata_q}};                 // the byte, replicated

    assign mmio_req   = (state == S_MMIO);
    assign mmio_we    = we_q;
    assign mmio_addr  = addr_q[11:0];
    assign mmio_wdata = wdata_q;

    // Word index inside the line. This must come from the LATCHED address:
    // the CPU changes the port address as soon as the request is accepted, so
    // reading `addr` here would select the wrong word out of the line.
    // When read-ahead is disabled the burst is a single word, so the only
    // meaningful index is 0.
    always_comb begin
        sel_word = int'(addr_q[22:2] & 21'(~LINE_MASK));
        rd_sel   = use_buf_q ? sel_word : 0;
    end

    // ------------------------------------------------------------------
    // Main FSM
    // ------------------------------------------------------------------
    always_ff @(posedge clk) begin
        if (rst) begin
            state      <= S_IDLE;
            we_q       <= 1'b0;
            addr_q     <= 23'b0;
            wdata_q    <= 8'b0;
            base_q     <= 21'b0;
            use_buf_q  <= 1'b0;
            fill_idx   <= 0;
            line_tag   <= 21'b0;
            line_valid <= 1'b0;
            rdata      <= 32'b0;
            done       <= 1'b0;
        end else begin
            done <= 1'b0;

            case (state)

                // ------------------------------------------------------
                S_IDLE: begin
                    if (req) begin
                        we_q      <= we;
                        addr_q    <= addr;
                        wdata_q   <= wdata;
                        base_q    <= line_base;

                        if (is_mmio) begin
                            state <= S_MMIO;
                        end else if (!we && (BUF_WORDS > 1) && is_ram && tag_hit) begin
                            // Read-ahead hit: 2 cycles total (accept + done).
                            state <= S_HIT;
                        end else if (!we) begin
                            use_buf_q <= is_ram && (BUF_WORDS > 1);
                            fill_idx  <= 0;
                            state     <= S_RD;
                        end else begin
                            // A store to the cached line makes it stale.
                            if ((BUF_WORDS > 1) && is_ram && tag_hit)
                                line_valid <= 1'b0;
                            state <= S_WR;
                        end
                    end
                end

                // ------------------------------------------------------
                S_HIT: begin
                    rdata <= line_data[sel_word];
                    done  <= 1'b1;
                    state <= S_IDLE;
                end

                // ------------------------------------------------------
                S_MMIO: begin
                    if (mmio_done) begin
                        rdata <= mmio_rdata;
                        done  <= 1'b1;
                        state <= S_IDLE;
                    end
                end

                // ------------------------------------------------------
                S_RD: begin
                    if (mem_rvalid) begin
                        line_data[fill_idx] <= mem_rdata;
                        if (fill_idx != (BUF_WORDS - 1))
                            fill_idx <= fill_idx + 1;
                    end
                    if (mem_ack) begin
                        // Every word of the burst has arrived before ack;
                        // publish the line and return the requested word.
                        if (use_buf_q) begin
                            line_tag   <= base_q;
                            line_valid <= 1'b1;
                        end
                        rdata <= line_data[rd_sel];
                        done  <= 1'b1;
                        state <= S_IDLE;
                    end
                end

                // ------------------------------------------------------
                S_WR: begin
                    // sdram_ctrl acks a write after the last word was consumed,
                    // so the store is in SDRAM when ack arrives.
                    if (mem_ack) begin
                        done  <= 1'b1;
                        state <= S_IDLE;
                    end
                end

                // ------------------------------------------------------
                default: state <= S_IDLE;

            endcase
        end
    end

endmodule
