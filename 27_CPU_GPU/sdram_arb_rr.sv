// ============================================================================
//  sdram_arb_rr -- four-client SDRAM arbiter: display, GPU draw, CPU, loader
// ----------------------------------------------------------------------------
//  WHY THIS FILE EXISTS
//  The upstream rtl/vdp/sdram_arb.sv arbitrates four fixed-priority
//  clients (a display > d > b GPU draw > c memory test). Fixed priority only
//  works because in the original design every client is a short, bounded
//  burst issued by hardware that then waits. The CPU is different: its
//  instruction fetch issues a new request the moment the previous one
//  completes, so with a fixed priority above the GPU it would keep the GPU
//  draw engine off SDRAM indefinitely (drawing would stall while the display
//  kept scanning out an old frame). Placing the CPU below the GPU instead
//  makes the CPU freeze for the duration of a long BLIT / FILL_RECT.
//
//  This module keeps the display as an absolute highest priority (its
//  deadline is what matters) and round-robins the other three clients:
//
//     a : display scan-out (fb_line)      - highest, hard deadline, never held
//     b : GPU draw engine (gpu.sv mem_*)  \
//     c : CPU fetch / load / store        > rotating priority, one burst each
//     d : program_loader word write       /
//
//  The rotation is a single 2-bit pointer: the client that was granted last is
//  the one that waits next, so a CPU that keeps requesting cannot starve a
//  BLIT, and the loader's single-word writes interleave with both. A client
//  that does not request is skipped, and the order only changes when a grant
//  happens, which is what keeps the behaviour identical to the original
//  b-vs-c alternation when the loader is idle.
//
//  The sdram_ctrl contract is unchanged:
//    - a client holds req / we / addr / wdata / wmask / len stable until ack,
//    - the arbiter holds its grant until ack,
//    - rvalid / wnext / ack are returned only to the granted client,
//    - rdata is broadcast to every client (as in the original).
//
//  sdram_arb.sv (third_party/tang-tiny-gpu/) is NOT instantiated in the
//  integrated design; this module is a new file so the vendored tree stays
//  untouched.
// ============================================================================

module sdram_arb_rr (
    input  logic        clk,
    input  logic        rst,

    // a: display scan-out (highest priority, hard deadline)
    input  logic        a_req,
    input  logic        a_we,
    input  logic [20:0] a_addr,
    input  logic [31:0] a_wdata,
    input  logic [3:0]  a_wmask,
    input  logic [8:0]  a_len,
    output logic        a_ack,
    output logic        a_rvalid,
    output logic        a_wnext,

    // b: GPU command engine (drawing)
    input  logic        b_req,
    input  logic        b_we,
    input  logic [20:0] b_addr,
    input  logic [31:0] b_wdata,
    input  logic [3:0]  b_wmask,
    input  logic [8:0]  b_len,
    output logic        b_ack,
    output logic        b_rvalid,
    output logic        b_wnext,

    // c: CPU (instruction fetch + load/store, through cpu_mem_adapter)
    input  logic        c_req,
    input  logic        c_we,
    input  logic [20:0] c_addr,
    input  logic [31:0] c_wdata,
    input  logic [3:0]  c_wmask,
    input  logic [8:0]  c_len,
    output logic        c_ack,
    output logic        c_rvalid,
    output logic        c_wnext,

    // d: program loader (UART image writes, see program_loader.sv)
    input  logic        d_req,
    input  logic        d_we,
    input  logic [20:0] d_addr,
    input  logic [31:0] d_wdata,
    input  logic [3:0]  d_wmask,
    input  logic [8:0]  d_len,
    output logic        d_ack,
    output logic        d_rvalid,
    output logic        d_wnext,

    // sdram_ctrl
    output logic        m_req,
    output logic        m_we,
    output logic [20:0] m_addr,
    output logic [31:0] m_wdata,
    output logic [3:0]  m_wmask,
    output logic [8:0]  m_len,
    input  logic        m_ack,
    input  logic        m_rvalid,
    input  logic        m_wnext
);

    typedef enum logic [2:0] {
        OWN_NONE,
        OWN_A,
        OWN_B,
        OWN_C,
        OWN_D
    } owner_t;

    owner_t     owner;
    // Rotation index: the client that gets the first look at the next
    // non-display slot. 0 = b, 1 = c, 2 = d.
    logic [1:0] rr;

    always_ff @(posedge clk) begin
        if (rst) begin
            owner <= OWN_NONE;
            rr    <= 2'd0;
        end else if (owner == OWN_NONE) begin
            // The display always wins immediately: its buffer has a two-line
            // (63.5 us at 60 Hz) deadline and its burst is only 160 words.
            if (a_req) begin
                owner <= OWN_A;
            end else begin
                unique case (rr)
                    2'd0: begin
                        if (b_req) begin
                            owner <= OWN_B;  rr <= 2'd1;
                        end else if (c_req) begin
                            owner <= OWN_C;  rr <= 2'd2;
                        end else if (d_req) begin
                            owner <= OWN_D;  rr <= 2'd0;
                        end
                    end
                    2'd1: begin
                        if (c_req) begin
                            owner <= OWN_C;  rr <= 2'd2;
                        end else if (d_req) begin
                            owner <= OWN_D;  rr <= 2'd0;
                        end else if (b_req) begin
                            owner <= OWN_B;  rr <= 2'd1;
                        end
                    end
                    default: begin
                        if (d_req) begin
                            owner <= OWN_D;  rr <= 2'd0;
                        end else if (b_req) begin
                            owner <= OWN_B;  rr <= 2'd1;
                        end else if (c_req) begin
                            owner <= OWN_C;  rr <= 2'd2;
                        end
                    end
                endcase
            end
        end else if (m_ack) begin
            owner <= OWN_NONE;
        end
    end

    // The grant is a latch, so every client's request must stay stable until
    // its ack (sdram_ctrl's contract). The mux is combinational on the grant
    // and on the granted client's own held signals.
    always_comb begin
        unique case (owner)
            OWN_A:   {m_req, m_we, m_addr, m_wdata, m_wmask, m_len} =
                     {a_req, a_we, a_addr, a_wdata, a_wmask, a_len};
            OWN_B:   {m_req, m_we, m_addr, m_wdata, m_wmask, m_len} =
                     {b_req, b_we, b_addr, b_wdata, b_wmask, b_len};
            OWN_C:   {m_req, m_we, m_addr, m_wdata, m_wmask, m_len} =
                     {c_req, c_we, c_addr, c_wdata, c_wmask, c_len};
            OWN_D:   {m_req, m_we, m_addr, m_wdata, m_wmask, m_len} =
                     {d_req, d_we, d_addr, d_wdata, d_wmask, d_len};
            default: {m_req, m_we, m_addr, m_wdata, m_wmask, m_len} = '0;
        endcase
    end

    assign a_ack    = (owner == OWN_A) && m_ack;
    assign a_rvalid = (owner == OWN_A) && m_rvalid;
    assign a_wnext  = (owner == OWN_A) && m_wnext;

    assign b_ack    = (owner == OWN_B) && m_ack;
    assign b_rvalid = (owner == OWN_B) && m_rvalid;
    assign b_wnext  = (owner == OWN_B) && m_wnext;

    assign c_ack    = (owner == OWN_C) && m_ack;
    assign c_rvalid = (owner == OWN_C) && m_rvalid;
    assign c_wnext  = (owner == OWN_C) && m_wnext;

    assign d_ack    = (owner == OWN_D) && m_ack;
    assign d_rvalid = (owner == OWN_D) && m_rvalid;
    assign d_wnext  = (owner == OWN_D) && m_wnext;

endmodule
