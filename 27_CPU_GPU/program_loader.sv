// ============================================================================
//  program_loader -- UART program image  ->  SDRAM  ->  CPU release
// ----------------------------------------------------------------------------
//  WHAT THIS IS
//  A minimal boot loader. It is NOT a second memory controller: it is a fourth
//  client ("d") of 27_CPU_GPU/sdram_arb_rr.sv, which feeds the one unmodified
//  sdram_ctrl (third_party/tang-tiny-gpu/rtl/vdp/sdram_ctrl.sv). Display scan-out (a)
//  and the GPU draw engine (b) keep their existing arbitration behaviour; only
//  the non-display rotation gains one more slot.
//
//  It replaces "the CPU has to read bytes out of a register and store them
//  itself" (the old uart_rx + UART_RX_DATA design) with a hardware write path,
//  so the CPU can stay in reset until the image is complete and verified. That
//  is what makes the boot deterministic: the CPU never executes a half-written
//  program, and it always enters at 0x0008_0000 because the 4-byte BRAM stub
//  (software/boot_stub.hex, `jal zero, 0x80000`) is the only instruction in
//  BRAM.
//
//  TRANSFER FORMAT (all multi-byte fields little endian, raw binary)
//    offset  size  field
//    0       4     magic   'R' 'V' 'P' '1'  (0x52 0x56 0x50 0x31)
//    4       4     base    must be 0x0008_0000 (APP_BASE)
//    8       4     length  payload bytes, 1 .. 0x0007_8000 (480 KiB)
//    12      4     check   32-bit sum of the payload's little-endian words,
//                          the final word zero-padded, wrapping mod 2^32
//                          (accumulated once per completed word)
//    16      length payload
//
//  The payload is written to SDRAM starting at the word address that
//  corresponds to CPU address APP_BASE (CPU 0x0008_0000 = SDRAM byte offset
//  0x0007_F000 = word 0x0001_FC00, because 23_SDRAM/sdram_adapter.sv subtracts
//  SDRAM_BASE = 0x1000). One 32-bit word per sdram_ctrl transaction with the
//  controller's byte write mask, so a payload whose length is not a multiple of
//  four writes only the bytes that were actually received.
//
//  REPLIES (UART TX, 115200 8N1)
//    0x4B 'K'                      image written and checksum verified
//    0x45 'E', code                rejected; the CPU stays in reset
//        1 bad magic (first byte was not 'R', or bytes 1..3 were wrong)
//        2 base field is not APP_BASE
//        3 length is 0 or larger than the application region
//        4 checksum mismatch
//        7 no byte for TIMEOUT_CYCLES in the middle of a transfer
//    Codes 5 and 6 are unused and reserved.
//
//  After 'K' the loader is done for this power cycle: it stops consuming RX
//  bytes (the CPU's UART_RX_DATA register takes over) and refuses to start a
//  new transfer, so a running program can never be overwritten by a stray
//  header. Any error returns the loader to magic search, so the host can simply
//  send the image again without pressing reset; only a successful transfer is
//  final. S1 (btn_s1) resets everything.
//
//  HANDSHAKE / BACK-PRESSURE
//    - The byte currently in uart_rx's holding register is the only buffer, so
//      this module pops bytes as fast as they arrive rather than draining a
//      FIFO. A SDRAM write occupies the loader for a few dozen clocks while a
//      byte takes 5460 clocks at 63 MHz / 115200, so the holding register is
//      never overrun in practice; a lost byte instead shows up as a timeout or
//      a checksum error.
//    - mem_req / mem_addr / mem_wdata / mem_wmask / mem_len are held stable
//      until mem_ack, exactly the sdram_ctrl contract. A write is considered
//      complete only when ack arrives (and sdram_ctrl acks a write after it has
//      consumed the last word), never merely because the request was issued.
//    - tx_start is a single-cycle pulse qualified by !tx_busy, so it can be
//      wired straight into 20_UART/uart_tx.sv.
// ============================================================================

module program_loader #(
    // CPU address the image is written to and where the CPU starts.
    parameter logic [31:0] APP_BASE         = 32'h0008_0000,
    // Bytes available from APP_BASE to the end of the CPU RAM window
    // (CPU 0x0008_0000 .. 0x007F_FFFF is 0x0007_8000 bytes).
    parameter logic [31:0] APP_REGION_BYTES = 32'h0007_8000,
    // Inter-byte timeout. 12_600_000 cycles = 200 ms at 63 MHz.
    parameter integer      TIMEOUT_CYCLES   = 12_600_000
) (
    input  logic        clk,
    input  logic        rst,           // active high, same domain as the SDRAM

    // ---- uart_rx.sv byte stream -------------------------------------
    input  logic [7:0]  rx_data,
    input  logic        rx_valid,
    output logic        rx_pop,        // one-cycle pulse: consume rx_data

    // ---- uart_tx.sv --------------------------------------------------
    output logic        tx_start,      // one-cycle pulse while tx_busy is low
    output logic [7:0]  tx_data,
    input  logic        tx_busy,
    output logic        tx_pending,    // a reply byte has not been sent yet

    // ---- SDRAM client "d" of sdram_arb_rr ----------------------------
    output logic        mem_req,
    output logic        mem_we,        // always 1: this client only writes
    output logic [20:0] mem_addr,      // 32-bit word address
    output logic [31:0] mem_wdata,
    output logic [3:0]  mem_wmask,     // 1 = write that byte
    output logic [8:0]  mem_len,       // always 1
    input  logic        mem_ack,

    // ---- status ------------------------------------------------------
    output logic        app_ready,     // 1 = image verified, CPU may run
    output logic        fault          // 1 = last transfer was rejected
);

    // ------------------------------------------------------------------
    // Constants
    // ------------------------------------------------------------------
    localparam logic [31:0] MAGIC = 32'h31_50_56_52;   // 'R','V','P','1'

    // CPU address -> sdram_ctrl word address. sdram_adapter.sv subtracts
    // SDRAM_BASE = 0x1000 for the CPU's own port, so the loader must use the
    // same offset or the CPU would fetch from a different place than the one
    // the loader wrote.
    localparam logic [20:0] WORD_BASE = 21'((APP_BASE - 32'h1000) >> 2);

    localparam logic [3:0] E_MAGIC   = 4'd1;
    localparam logic [3:0] E_BASE    = 4'd2;
    localparam logic [3:0] E_LEN     = 4'd3;
    localparam logic [3:0] E_CSUM    = 4'd4;
    localparam logic [3:0] E_TIMEOUT = 4'd7;

    localparam logic [7:0] RSP_OK  = 8'h4B;   // 'K'
    localparam logic [7:0] RSP_ERR = 8'h45;   // 'E'

    // ------------------------------------------------------------------
    // State
    // ------------------------------------------------------------------
    typedef enum logic [2:0] {
        S_MAGIC,    // waiting for / matching 'R','V','P','1'
        S_BASE,     // 4-byte base field
        S_LEN,      // 4-byte length field
        S_CSUM,     // 4-byte checksum field
        S_DATA,     // payload bytes -> words
        S_WRITE,    // one SDRAM word write, held until mem_ack
        S_REPORT,   // shifting the reply bytes into uart_tx
        S_BOOTED    // verified; loader is finished for this power cycle
    } state_t;

    state_t      state;
    logic [1:0]  mi;            // magic byte index
    logic [1:0]  byte_i;        // byte lane inside the current word/field
    logic [31:0] hdr_q;         // header field being assembled
    logic [31:0] csum_q;        // expected checksum
    logic [31:0] sum_q;         // running checksum of received payload
    logic [31:0] word_q;        // payload word being assembled
    logic [3:0]  mask_q;        // byte lanes present in word_q
    logic [31:0] wr_word;       // word presented to SDRAM in S_WRITE
    logic [3:0]  wr_mask;
    logic [20:0] addr_q;        // next SDRAM word address
    logic [31:0] bytes_left;
    logic        last_wr_q;     // the write in flight is the final one
    logic [15:0] tx_msg;        // reply bytes, low byte first
    logic [1:0]  tx_cnt;
    logic        tx_issued;     // tx_start already pulsed for this byte
    logic [31:0] tmo;
    logic        timeout;       // one-cycle pulse from the timeout counter
    logic        err_reported;  // magic mismatch already reported
    logic        fault_q;
    // Sticky: set the moment the checksum verifies, so the CPU is released
    // without waiting for the reply to finish shifting out.
    logic        app_ready_q;

    assign app_ready = app_ready_q;
    assign fault     = fault_q;

    // ------------------------------------------------------------------
    // Combinational helpers
    // ------------------------------------------------------------------
    // Byte acceptance: everything except the SDRAM write, the reply and the
    // finished state. S_MAGIC accepts bytes but is not under the timeout: an
    // idle loader waiting for a host is normal.
    logic accept_byte;
    always_comb begin
        unique case (state)
            S_MAGIC, S_BASE, S_LEN, S_CSUM, S_DATA: accept_byte = 1'b1;
            default:                                accept_byte = 1'b0;
        endcase
    end

    logic in_rx_state;
    always_comb begin
        unique case (state)
            S_BASE, S_LEN, S_CSUM, S_DATA: in_rx_state = 1'b1;
            default:                       in_rx_state = 1'b0;
        endcase
    end

    logic [7:0] magic_byte;
    always_comb begin
        unique case (mi)
            2'd0:    magic_byte = MAGIC[7:0];
            2'd1:    magic_byte = MAGIC[15:8];
            2'd2:    magic_byte = MAGIC[23:16];
            default: magic_byte = MAGIC[31:24];
        endcase
    end

    // The current byte added to the word being assembled. For the last partial
    // word mask_next has only the received lanes set, so the untouched bytes
    // of that SDRAM word keep their old contents.
    logic [31:0] word_next;
    logic [3:0]  mask_next;
    always_comb begin
        word_next = word_q | ({{24{1'b0}}, rx_data} << (8 * byte_i));
        mask_next = mask_q | (4'b0001 << byte_i);
    end

    // Header field bytes arrive little endian: byte 0 is bits [7:0].
    logic [31:0] hdr_next;
    always_comb hdr_next = hdr_q | ({{24{1'b0}}, rx_data} << (8 * byte_i));

    // ------------------------------------------------------------------
    // SDRAM / UART outputs
    // ------------------------------------------------------------------
    assign rx_pop    = rx_valid && accept_byte;

    assign mem_req   = (state == S_WRITE);
    assign mem_we    = 1'b1;
    assign mem_addr  = addr_q;
    assign mem_wdata = wr_word;
    assign mem_wmask = wr_mask;
    assign mem_len   = 9'd1;

    assign tx_start   = (state == S_REPORT) && (tx_cnt != 2'd0) && !tx_busy
                        && !tx_issued;
    assign tx_data    = tx_msg[7:0];
    assign tx_pending = (state == S_REPORT) && (tx_cnt != 2'd0);

    // ------------------------------------------------------------------
    // Inter-byte timeout (only while a transfer is in progress)
    // ------------------------------------------------------------------
    always_ff @(posedge clk) begin
        if (rst) begin
            tmo     <= 32'd0;
            timeout <= 1'b0;
        end else begin
            timeout <= 1'b0;
            if (in_rx_state) begin
                if (rx_valid)
                    tmo <= 32'd0;
                else if (tmo >= 32'(TIMEOUT_CYCLES)) begin
                    tmo     <= 32'd0;
                    timeout <= 1'b1;
                end else begin
                    tmo <= tmo + 32'd1;
                end
            end else begin
                tmo <= 32'd0;
            end
        end
    end

    // ------------------------------------------------------------------
    // Main FSM
    // ------------------------------------------------------------------
    always_ff @(posedge clk) begin
        if (rst) begin
            state        <= S_MAGIC;
            mi           <= 2'd0;
            byte_i       <= 2'd0;
            hdr_q        <= 32'd0;
            csum_q       <= 32'd0;
            sum_q        <= 32'd0;
            word_q       <= 32'd0;
            mask_q       <= 4'd0;
            wr_word      <= 32'd0;
            wr_mask      <= 4'd0;
            addr_q       <= WORD_BASE;
            bytes_left   <= 32'd0;
            last_wr_q    <= 1'b0;
            tx_msg       <= 16'd0;
            tx_cnt       <= 2'd0;
            tx_issued    <= 1'b0;
            err_reported <= 1'b0;
            fault_q      <= 1'b0;
            app_ready_q  <= 1'b0;
        end else begin

            unique case (state)

                // ------------------------------------------------------
                // 'R','V','P','1'. A mismatch reports once and restarts, so a
                // burst of garbage does not produce a reply per byte, and the
                // payload of an aborted transfer is simply discarded.
                // ------------------------------------------------------
                S_MAGIC: begin
                    if (rx_valid) begin
                        if (rx_data == magic_byte) begin
                            err_reported <= 1'b0;
                            if (mi == 2'd3) begin
                                mi     <= 2'd0;
                                byte_i <= 2'd0;
                                hdr_q  <= 32'd0;
                                fault_q <= 1'b0;   // a new transfer starts here
                                state  <= S_BASE;
                            end else begin
                                mi <= mi + 2'd1;
                            end
                        end else begin
                            mi <= (rx_data == MAGIC[7:0]) ? 2'd1 : 2'd0;
                            if (!err_reported) begin
                                err_reported <= 1'b1;
                                fault_q      <= 1'b1;
                                tx_msg       <= {4'h0, E_MAGIC, RSP_ERR};
                                tx_cnt       <= 2'd2;
                                state        <= S_REPORT;
                            end
                        end
                    end
                end

                // ------------------------------------------------------
                // base field
                // ------------------------------------------------------
                S_BASE: begin
                    if (rx_valid) begin
                        if (byte_i == 2'd3) begin
                            if (hdr_next != APP_BASE) begin
                                // The rest of this header is still on its way;
                                // it is discarded silently (err_reported) until
                                // the next magic byte arrives.
                                err_reported <= 1'b1;
                                fault_q <= 1'b1;
                                tx_msg  <= {4'h0, E_BASE, RSP_ERR};
                                tx_cnt  <= 2'd2;
                                state   <= S_REPORT;
                            end else begin
                                byte_i <= 2'd0;
                                hdr_q  <= 32'd0;
                                state  <= S_LEN;
                            end
                        end else begin
                            hdr_q  <= hdr_next;
                            byte_i <= byte_i + 2'd1;
                        end
                    end else if (timeout) begin
                        err_reported <= 1'b1;
                        fault_q <= 1'b1;
                        tx_msg  <= {4'h0, E_TIMEOUT, RSP_ERR};
                        tx_cnt  <= 2'd2;
                        state   <= S_REPORT;
                    end
                end

                // ------------------------------------------------------
                // length field: 1 .. region size, so the write range can never
                // leave the CPU RAM window
                // ------------------------------------------------------
                S_LEN: begin
                    if (rx_valid) begin
                        if (byte_i == 2'd3) begin
                            if ((hdr_next == 32'd0) ||
                                (hdr_next > APP_REGION_BYTES)) begin
                                err_reported <= 1'b1;
                                fault_q <= 1'b1;
                                tx_msg  <= {4'h0, E_LEN, RSP_ERR};
                                tx_cnt  <= 2'd2;
                                state   <= S_REPORT;
                            end else begin
                                bytes_left <= hdr_next;
                                addr_q     <= WORD_BASE;
                                word_q     <= 32'd0;
                                mask_q     <= 4'd0;
                                byte_i     <= 2'd0;
                                hdr_q      <= 32'd0;
                                state      <= S_CSUM;
                            end
                        end else begin
                            hdr_q  <= hdr_next;
                            byte_i <= byte_i + 2'd1;
                        end
                    end else if (timeout) begin
                        err_reported <= 1'b1;
                        fault_q <= 1'b1;
                        tx_msg  <= {4'h0, E_TIMEOUT, RSP_ERR};
                        tx_cnt  <= 2'd2;
                        state   <= S_REPORT;
                    end
                end

                // ------------------------------------------------------
                // checksum field
                // ------------------------------------------------------
                S_CSUM: begin
                    if (rx_valid) begin
                        if (byte_i == 2'd3) begin
                            csum_q <= hdr_next;
                            sum_q  <= 32'd0;
                            byte_i <= 2'd0;
                            hdr_q  <= 32'd0;
                            state  <= S_DATA;
                        end else begin
                            hdr_q  <= hdr_next;
                            byte_i <= byte_i + 2'd1;
                        end
                    end else if (timeout) begin
                        err_reported <= 1'b1;
                        fault_q <= 1'b1;
                        tx_msg  <= {4'h0, E_TIMEOUT, RSP_ERR};
                        tx_cnt  <= 2'd2;
                        state   <= S_REPORT;
                    end
                end

                // ------------------------------------------------------
                // payload: gather up to four bytes, then one word write
                // ------------------------------------------------------
                S_DATA: begin
                    if (rx_valid) begin
                        // A word is complete either because four bytes have
                        // arrived, or because this is the last byte of the
                        // image (a partial final word). The checksum is over
                        // whole words, so it is accumulated exactly once per
                        // word, when the last of its bytes arrives.
                        if ((byte_i == 2'd3) || (bytes_left == 32'd1)) begin
                            sum_q      <= sum_q + word_next;
                            wr_word    <= word_next;
                            wr_mask    <= mask_next;
                            last_wr_q  <= (bytes_left == 32'd1);
                            bytes_left <= bytes_left - 32'd1;
                            byte_i     <= 2'd0;
                            word_q     <= 32'd0;
                            mask_q     <= 4'd0;
                            state      <= S_WRITE;
                        end else begin
                            word_q     <= word_next;
                            mask_q     <= mask_next;
                            byte_i     <= byte_i + 2'd1;
                            bytes_left <= bytes_left - 32'd1;
                        end
                    end else if (timeout) begin
                        err_reported <= 1'b1;
                        fault_q <= 1'b1;
                        tx_msg  <= {4'h0, E_TIMEOUT, RSP_ERR};
                        tx_cnt  <= 2'd2;
                        state   <= S_REPORT;
                    end
                end

                // ------------------------------------------------------
                // one SDRAM word, held until the controller acks it
                // ------------------------------------------------------
                S_WRITE: begin
                    if (mem_ack) begin
                        addr_q  <= addr_q + 21'd1;
                        byte_i  <= 2'd0;
                        word_q  <= 32'd0;
                        mask_q  <= 4'd0;

                        if (last_wr_q) begin
                            if (sum_q == csum_q) begin
                                app_ready_q <= 1'b1;
                                tx_msg      <= {8'h00, RSP_OK};
                                tx_cnt      <= 2'd1;
                            end else begin
                                err_reported <= 1'b1;
                                fault_q <= 1'b1;
                                tx_msg  <= {4'h0, E_CSUM, RSP_ERR};
                                tx_cnt  <= 2'd2;
                            end
                            state <= S_REPORT;
                        end else begin
                            state <= S_DATA;
                        end
                    end
                end

                // ------------------------------------------------------
                // reply: one or two bytes, back to back, then either resume
                // magic search (error) or finish (success)
                // ------------------------------------------------------
                S_REPORT: begin
                    if (tx_cnt != 2'd0) begin
                        if (!tx_busy && !tx_issued) begin
                            tx_msg    <= {8'h00, tx_msg[15:8]};
                            tx_cnt    <= tx_cnt - 2'd1;
                            tx_issued <= 1'b1;
                        end else if (tx_busy) begin
                            tx_issued <= 1'b0;
                        end
                    end else begin
                        tx_issued <= 1'b0;
                        mi        <= 2'd0;
                        byte_i    <= 2'd0;
                        hdr_q     <= 32'd0;
                        // only a verified image ever sets app_ready_q
                        state     <= app_ready_q ? S_BOOTED : S_MAGIC;
                    end
                end

                // ------------------------------------------------------
                // done: the CPU owns the UART RX register from now on
                // ------------------------------------------------------
                S_BOOTED: begin
                    state <= S_BOOTED;
                end

                default: state <= S_MAGIC;

            endcase
        end
    end

endmodule
