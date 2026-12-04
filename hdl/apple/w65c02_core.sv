`timescale 1ns / 1ps

// Synthesizable, cycle-stepped WDC W65C02S-compatible processor core.
//
// The bus is presented as separate input/output signals so the core can be
// connected directly to FPGA block RAM or to a request/response bridge.  One
// bus cycle completes on each rising clk edge for which enable && ready is
// true.  Address, rwb, data_out, sync, vpb_n, and mlb_n remain stable while a
// cycle is stalled.
//
// DEBUG_STATE_LOAD adds an architectural-state load path for single-step
// vector simulation.  Set it to zero in hardware; synthesis then removes the
// debug muxes while retaining the read-only state outputs for diagnostics.
module w65c02_core #(
    parameter bit DEBUG_STATE_LOAD = 1'b0
) (
    input  logic        clk,
    input  logic        reset_n,
    input  logic        enable,
    input  logic        ready,
    // Optional relaxed instruction timing. An omitted/unknown input keeps
    // the cycle-exact path. Enable only for instructions in untimed memory.
    input  logic        turbo,
    // Code bytes after the opcode, which a wrapper has read ahead:
    // ahead_data[7:0] is the byte at PC+1 (good with ahead_valid[0]) and
    // ahead_data[15:8] the byte at PC+2 (good with ahead_valid[1]). Offer
    // only bytes of untimed memory. A TURBO opcode fetch then does the
    // operand cycles in the same step. fused_bytes gives the number of
    // operand bytes that this step takes.
    input  logic [1:0]  ahead_valid = 2'b00,
    input  logic [15:0] ahead_data = 16'h0000,
    output wire  [1:0]  fused_bytes,

    input  logic        irq_n,
    input  logic        nmi_n,
    input  logic        so_n,

    input  logic [7:0]  data_in,
    output logic [15:0] addr,
    output logic [7:0]  data_out,
    output logic        rwb,
    output logic        sync,
    output logic        vpb_n,
    output logic        mlb_n,
    output logic        waiting,
    output logic        stopped,
    output logic        instruction_done,
    // Classic guest cycles represented by this step, including skipped RAM
    // reads. Sample only when enable && ready accepts the current bus cycle.
    output logic [3:0]  cycle_ticks,
    // This cycle is a read of the byte at PC (debug_pc). A wrapper can use
    // it to accept a byte that it fetched ahead from that address.
    output logic        addr_is_pc,
    // How PC changed in the last completed cycle: 0 = not at all,
    // 1 = by one byte, 2 = loaded with another value, 3 = by one byte
    // and the operand bytes of a fused fetch (fused_bytes). Registered.
    output logic [1:0]  pc_move,

    input  logic        debug_load,
    input  logic [15:0] debug_pc_in,
    input  logic [7:0]  debug_s_in,
    input  logic [7:0]  debug_a_in,
    input  logic [7:0]  debug_x_in,
    input  logic [7:0]  debug_y_in,
    input  logic [7:0]  debug_p_in,
    output logic [15:0] debug_pc,
    output logic [7:0]  debug_s,
    output logic [7:0]  debug_a,
    output logic [7:0]  debug_x,
    output logic [7:0]  debug_y,
    output logic [7:0]  debug_p,
    // Predicted operand count for a cache lookup. pc_move confirms fusion
    // after interrupts have had their opportunity to take the bus.
    output wire  [1:0]  prefetch_operand_count
);
    localparam int P_C = 0;
    localparam int P_Z = 1;
    localparam int P_I = 2;
    localparam int P_D = 3;
    localparam int P_V = 6;
    localparam int P_N = 7;

    typedef enum logic [6:0] {
        OP_NOP,
        OP_ORA, OP_AND, OP_EOR, OP_ADC, OP_SBC,
        OP_CMP, OP_CPX, OP_CPY, OP_BIT,
        OP_LDA, OP_LDX, OP_LDY,
        OP_STA, OP_STX, OP_STY, OP_STZ,
        OP_ASL, OP_LSR, OP_ROL, OP_ROR,
        OP_INC, OP_DEC, OP_TSB, OP_TRB, OP_RMB, OP_SMB,
        OP_BPL, OP_BMI, OP_BVC, OP_BVS,
        OP_BCC, OP_BCS, OP_BNE, OP_BEQ, OP_BRA,
        OP_BBR, OP_BBS,
        OP_BRK, OP_JMP, OP_JSR, OP_RTS, OP_RTI,
        OP_PHP, OP_PLP, OP_PHA, OP_PLA,
        OP_PHX, OP_PLX, OP_PHY, OP_PLY,
        OP_CLC, OP_SEC, OP_CLI, OP_SEI, OP_CLV, OP_CLD, OP_SED,
        OP_TAX, OP_TXA, OP_TAY, OP_TYA, OP_TSX, OP_TXS,
        OP_DEX, OP_DEY, OP_INX, OP_INY,
        OP_WAI, OP_STP
    } op_t;

    typedef enum logic [4:0] {
        AM_IMP,
        AM_ACC,
        AM_IMM,
        AM_ZP,
        AM_ZPX,
        AM_ZPY,
        AM_ABS,
        AM_ABSX,
        AM_ABSY,
        AM_INDX,
        AM_INDY,
        AM_ZPIND,
        AM_REL,
        AM_ZPREL,
        AM_ABSIND,
        AM_ABSXIND
    } addr_mode_t;

    typedef enum logic [2:0] {
        KIND_READ,
        KIND_WRITE,
        KIND_RMW,
        KIND_IMPLIED,
        KIND_BRANCH,
        KIND_SPECIAL
    } kind_t;

    typedef struct packed {
        op_t        op;
        addr_mode_t mode;
        logic       one_cycle;
    } decode_t;

    typedef enum logic [6:0] {
        ST_RESET_0,
        ST_RESET_1,
        ST_RESET_STACK_0,
        ST_RESET_STACK_1,
        ST_RESET_STACK_2,
        ST_RESET_VECTOR_LO,
        ST_RESET_VECTOR_HI,

        ST_FETCH,
        ST_IMPLIED,
        ST_OPERAND,
        ST_ABS_HI,
        ST_ZP_INDEX,
        ST_INDX_DUMMY,
        ST_INDEX_DUMMY,
        ST_PTR_LO,
        ST_PTR_HI,
        ST_MEM_READ,
        ST_DECIMAL_EXTRA,
        ST_MEM_WRITE,
        ST_RMW_READ,
        ST_RMW_MODIFY,
        ST_RMW_WRITE,
        ST_NOP_ABS_DUMMY,

        ST_BRANCH_DUMMY,
        ST_BRANCH_CROSS,
        ST_BIT_BRANCH_READ,
        ST_BIT_BRANCH_REPEAT,
        ST_BIT_BRANCH_OFFSET,
        ST_BIT_BRANCH_DUMMY,
        ST_BIT_BRANCH_CROSS,

        ST_PUSH_DUMMY,
        ST_PUSH_WRITE,
        ST_PULL_DUMMY_PC,
        ST_PULL_DUMMY_STACK,
        ST_PULL_READ,

        ST_JSR_LOW,
        ST_JSR_STACK_DUMMY,
        ST_JSR_PUSH_HI,
        ST_JSR_PUSH_LO,
        ST_JSR_HIGH,

        ST_RTS_DUMMY_PC,
        ST_RTS_DUMMY_STACK,
        ST_RTS_PULL_LO,
        ST_RTS_PULL_HI,
        ST_RTS_FINAL,

        ST_RTI_DUMMY_PC,
        ST_RTI_DUMMY_STACK,
        ST_RTI_PULL_P,
        ST_RTI_PULL_LO,
        ST_RTI_PULL_HI,

        ST_BRK_SIGNATURE,
        ST_INT_DUMMY,
        ST_INT_PUSH_HI,
        ST_INT_PUSH_LO,
        ST_INT_PUSH_P,
        ST_INT_VECTOR_LO,
        ST_INT_VECTOR_HI,

        ST_JMP_IND_LO,
        ST_JMP_IND_HI,
        ST_JMP_IND_LAST,
        ST_JMP_X_DUMMY,
        ST_JMP_X_LO,
        ST_JMP_X_HI,

        ST_WAI_DUMMY,
        ST_WAIT,
        ST_STP_DUMMY,
        ST_STOP
    } state_t;

    logic [15:0] pc_q;
    logic [7:0]  s_q;
    logic [7:0]  a_q;
    logic [7:0]  x_q;
    logic [7:0]  y_q;
    logic [7:0]  p_q;
    logic [7:0]  ir_q;

    // Keep address selection shallow before the TURBO cache lookup.
    (* fsm_encoding = "one_hot" *) state_t state_q;
    op_t         op_q;
    addr_mode_t  mode_q;
    kind_t       kind_q;
    logic        instruction_turbo_q;
    wire         turbo_requested = (turbo === 1'b1);
    // A slow request can cancel later shortcuts, but a fast request cannot
    // enable them partway through an instruction that began cycle-exact.
    wire         turbo_instruction = instruction_turbo_q && turbo_requested;

    logic [7:0]  operand_q;
    logic [7:0]  lo_q;
    logic [7:0]  hi_q;
    logic [7:0]  data_q;
    logic [7:0]  result_q;
    /* W65C02 decimal ADC/SBC already owns ST_DECIMAL_EXTRA. Save the exact
     * arithmetic result at the operand edge, then commit A/P on that existing
     * extra cycle so the BCD carry chains do not feed the shared flag mux. */
    // A/P and the captured operand stay stable through ST_DECIMAL_EXTRA, so
    // synthesis can otherwise rebuild this result at the commit edge. Keep
    // the register as the timing stage that the extra cycle provides.
    (* DONT_TOUCH = "TRUE" *) logic [15:0] decimal_result_q;
    logic        decimal_so_pending_q;
    logic [7:0]  ptr_q;
    logic [15:0] ea_q;
    logic [15:0] target_q;
    logic        page_cross_q;
    logic [15:0] vector_q;
    /* Addresses with arithmetic, made one step early. The bus address then
     * selects among registers and constants only, with no carry chain in
     * front of the memory lookup. Each one is stable from the step that
     * makes it to the cycle that uses it. */
    logic [15:0] dummy_addr_q;   // discarded read: pc - 1, or pc - 2 (JMP (abs,X))
    logic [15:0] ea_inc_q;       // ea + 1
    logic [15:0] ea_incw_q;      // ea + 1 within the page
    logic [7:0]  ptr_inc_q;      // zero-page pointer + 1

    logic        nmi_last_q;
    logic        nmi_pending_q;
    logic        so_last_q;
    logic        nmi_edge;

    logic [8:0]  index_sum_x;
    logic [8:0]  index_sum_y;
    logic [15:0] relative_base;
    logic [15:0] relative_target;

    assign index_sum_x = {1'b0, lo_q} + {1'b0, x_q};
    assign index_sum_y = {1'b0, lo_q} + {1'b0, y_q};
    assign relative_base = pc_q + 16'd1;
    assign relative_target = relative_base + {{8{data_in[7]}}, data_in};
    assign nmi_edge = nmi_last_q && !nmi_n;

    /* Bus address source of the current state, one-hot and registered with
     * the state. No bit set: the address is PC. A_WRITE marks a write cycle.
     * The bus address is then a select of registers and constants. */
    localparam int A_STACK    = 0;   // {$01, S}
    localparam int A_EA       = 1;
    localparam int A_DUMMY    = 2;   // dummy_addr_q
    localparam int A_ZP       = 3;   // {$00, operand}
    localparam int A_PTR      = 4;   // {$00, pointer}
    localparam int A_PTR_INC  = 5;
    localparam int A_VEC_LO   = 6;
    localparam int A_VEC_HI   = 7;
    localparam int A_RESET_LO = 8;   // $FFFC
    localparam int A_RESET_HI = 9;   // $FFFD
    localparam int A_EA_INC   = 10;
    localparam int A_EA_INCW  = 11;
    localparam int A_BRANCH   = 12;  // {PC high, target low}
    localparam int A_WRITE    = 13;
    localparam int A_BITS     = 14;
    logic [A_BITS-1:0] asel_q;

    function automatic logic [A_BITS-1:0] asel_of(input state_t state);
        begin
            asel_of = '0;
            case (state)
                ST_RESET_STACK_0, ST_RESET_STACK_1, ST_RESET_STACK_2,
                ST_PULL_DUMMY_STACK, ST_RTS_DUMMY_STACK, ST_RTI_DUMMY_STACK,
                ST_PULL_READ, ST_RTS_PULL_LO, ST_RTS_PULL_HI,
                ST_RTI_PULL_P, ST_RTI_PULL_LO, ST_RTI_PULL_HI,
                ST_JSR_STACK_DUMMY:
                    asel_of[A_STACK] = 1'b1;
                ST_PUSH_WRITE, ST_JSR_PUSH_HI, ST_JSR_PUSH_LO,
                ST_INT_PUSH_HI, ST_INT_PUSH_LO, ST_INT_PUSH_P: begin
                    asel_of[A_STACK] = 1'b1;
                    asel_of[A_WRITE] = 1'b1;
                end
                ST_MEM_READ, ST_DECIMAL_EXTRA, ST_RMW_READ, ST_RMW_MODIFY,
                ST_JMP_IND_LO, ST_JMP_X_LO:
                    asel_of[A_EA] = 1'b1;
                ST_MEM_WRITE, ST_RMW_WRITE: begin
                    asel_of[A_EA] = 1'b1;
                    asel_of[A_WRITE] = 1'b1;
                end
                ST_INDEX_DUMMY, ST_NOP_ABS_DUMMY, ST_JMP_X_DUMMY:
                    asel_of[A_DUMMY] = 1'b1;
                ST_ZP_INDEX, ST_INDX_DUMMY,
                ST_BIT_BRANCH_READ, ST_BIT_BRANCH_REPEAT:
                    asel_of[A_ZP] = 1'b1;
                ST_PTR_LO: asel_of[A_PTR] = 1'b1;
                ST_PTR_HI: asel_of[A_PTR_INC] = 1'b1;
                ST_INT_VECTOR_LO: asel_of[A_VEC_LO] = 1'b1;
                ST_INT_VECTOR_HI: asel_of[A_VEC_HI] = 1'b1;
                ST_RESET_VECTOR_LO: asel_of[A_RESET_LO] = 1'b1;
                ST_RESET_VECTOR_HI: asel_of[A_RESET_HI] = 1'b1;
                ST_JMP_IND_HI: asel_of[A_EA_INCW] = 1'b1;
                ST_JMP_IND_LAST, ST_JMP_X_HI: asel_of[A_EA_INC] = 1'b1;
                ST_BRANCH_CROSS: asel_of[A_BRANCH] = 1'b1;
                default: begin end
            endcase
        end
    endfunction

    function automatic kind_t kind_for_op(input op_t op);
        case (op)
            OP_STA, OP_STX, OP_STY, OP_STZ:
                kind_for_op = KIND_WRITE;

            OP_ASL, OP_LSR, OP_ROL, OP_ROR,
            OP_INC, OP_DEC, OP_TSB, OP_TRB, OP_RMB, OP_SMB:
                kind_for_op = KIND_RMW;

            OP_BPL, OP_BMI, OP_BVC, OP_BVS,
            OP_BCC, OP_BCS, OP_BNE, OP_BEQ, OP_BRA,
            OP_BBR, OP_BBS:
                kind_for_op = KIND_BRANCH;

            OP_CLC, OP_SEC, OP_CLI, OP_SEI, OP_CLV, OP_CLD, OP_SED,
            OP_TAX, OP_TXA, OP_TAY, OP_TYA, OP_TSX, OP_TXS,
            OP_DEX, OP_DEY, OP_INX, OP_INY:
                kind_for_op = KIND_IMPLIED;

            OP_BRK, OP_JMP, OP_JSR, OP_RTS, OP_RTI,
            OP_PHP, OP_PLP, OP_PHA, OP_PLA,
            OP_PHX, OP_PLX, OP_PHY, OP_PLY,
            OP_WAI, OP_STP:
                kind_for_op = KIND_SPECIAL;

            default:
                kind_for_op = KIND_READ;
        endcase
    endfunction

    function automatic decode_t decode_opcode(input logic [7:0] opcode);
        decode_t d;
        begin
            d.op = OP_NOP;
            d.mode = AM_IMP;
            d.one_cycle = 1'b0;

            case (opcode)
                8'h00: begin d.op = OP_BRK; d.mode = AM_IMP; end
                8'h01: begin d.op = OP_ORA; d.mode = AM_INDX; end
                8'h02: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'h03: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h04: begin d.op = OP_TSB; d.mode = AM_ZP; end
                8'h05: begin d.op = OP_ORA; d.mode = AM_ZP; end
                8'h06: begin d.op = OP_ASL; d.mode = AM_ZP; end
                8'h07: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h08: begin d.op = OP_PHP; d.mode = AM_IMP; end
                8'h09: begin d.op = OP_ORA; d.mode = AM_IMM; end
                8'h0A: begin d.op = OP_ASL; d.mode = AM_ACC; end
                8'h0B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h0C: begin d.op = OP_TSB; d.mode = AM_ABS; end
                8'h0D: begin d.op = OP_ORA; d.mode = AM_ABS; end
                8'h0E: begin d.op = OP_ASL; d.mode = AM_ABS; end
                8'h0F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h10: begin d.op = OP_BPL; d.mode = AM_REL; end
                8'h11: begin d.op = OP_ORA; d.mode = AM_INDY; end
                8'h12: begin d.op = OP_ORA; d.mode = AM_ZPIND; end
                8'h13: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h14: begin d.op = OP_TRB; d.mode = AM_ZP; end
                8'h15: begin d.op = OP_ORA; d.mode = AM_ZPX; end
                8'h16: begin d.op = OP_ASL; d.mode = AM_ZPX; end
                8'h17: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h18: begin d.op = OP_CLC; d.mode = AM_IMP; end
                8'h19: begin d.op = OP_ORA; d.mode = AM_ABSY; end
                8'h1A: begin d.op = OP_INC; d.mode = AM_ACC; end
                8'h1B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h1C: begin d.op = OP_TRB; d.mode = AM_ABS; end
                8'h1D: begin d.op = OP_ORA; d.mode = AM_ABSX; end
                8'h1E: begin d.op = OP_ASL; d.mode = AM_ABSX; end
                8'h1F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h20: begin d.op = OP_JSR; d.mode = AM_ABS; end
                8'h21: begin d.op = OP_AND; d.mode = AM_INDX; end
                8'h22: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'h23: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h24: begin d.op = OP_BIT; d.mode = AM_ZP; end
                8'h25: begin d.op = OP_AND; d.mode = AM_ZP; end
                8'h26: begin d.op = OP_ROL; d.mode = AM_ZP; end
                8'h27: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h28: begin d.op = OP_PLP; d.mode = AM_IMP; end
                8'h29: begin d.op = OP_AND; d.mode = AM_IMM; end
                8'h2A: begin d.op = OP_ROL; d.mode = AM_ACC; end
                8'h2B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h2C: begin d.op = OP_BIT; d.mode = AM_ABS; end
                8'h2D: begin d.op = OP_AND; d.mode = AM_ABS; end
                8'h2E: begin d.op = OP_ROL; d.mode = AM_ABS; end
                8'h2F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h30: begin d.op = OP_BMI; d.mode = AM_REL; end
                8'h31: begin d.op = OP_AND; d.mode = AM_INDY; end
                8'h32: begin d.op = OP_AND; d.mode = AM_ZPIND; end
                8'h33: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h34: begin d.op = OP_BIT; d.mode = AM_ZPX; end
                8'h35: begin d.op = OP_AND; d.mode = AM_ZPX; end
                8'h36: begin d.op = OP_ROL; d.mode = AM_ZPX; end
                8'h37: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h38: begin d.op = OP_SEC; d.mode = AM_IMP; end
                8'h39: begin d.op = OP_AND; d.mode = AM_ABSY; end
                8'h3A: begin d.op = OP_DEC; d.mode = AM_ACC; end
                8'h3B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h3C: begin d.op = OP_BIT; d.mode = AM_ABSX; end
                8'h3D: begin d.op = OP_AND; d.mode = AM_ABSX; end
                8'h3E: begin d.op = OP_ROL; d.mode = AM_ABSX; end
                8'h3F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h40: begin d.op = OP_RTI; d.mode = AM_IMP; end
                8'h41: begin d.op = OP_EOR; d.mode = AM_INDX; end
                8'h42: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'h43: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h44: begin d.op = OP_NOP; d.mode = AM_ZP; end
                8'h45: begin d.op = OP_EOR; d.mode = AM_ZP; end
                8'h46: begin d.op = OP_LSR; d.mode = AM_ZP; end
                8'h47: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h48: begin d.op = OP_PHA; d.mode = AM_IMP; end
                8'h49: begin d.op = OP_EOR; d.mode = AM_IMM; end
                8'h4A: begin d.op = OP_LSR; d.mode = AM_ACC; end
                8'h4B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h4C: begin d.op = OP_JMP; d.mode = AM_ABS; end
                8'h4D: begin d.op = OP_EOR; d.mode = AM_ABS; end
                8'h4E: begin d.op = OP_LSR; d.mode = AM_ABS; end
                8'h4F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h50: begin d.op = OP_BVC; d.mode = AM_REL; end
                8'h51: begin d.op = OP_EOR; d.mode = AM_INDY; end
                8'h52: begin d.op = OP_EOR; d.mode = AM_ZPIND; end
                8'h53: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h54: begin d.op = OP_NOP; d.mode = AM_ZPX; end
                8'h55: begin d.op = OP_EOR; d.mode = AM_ZPX; end
                8'h56: begin d.op = OP_LSR; d.mode = AM_ZPX; end
                8'h57: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h58: begin d.op = OP_CLI; d.mode = AM_IMP; end
                8'h59: begin d.op = OP_EOR; d.mode = AM_ABSY; end
                8'h5A: begin d.op = OP_PHY; d.mode = AM_IMP; end
                8'h5B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h5C: begin d.op = OP_NOP; d.mode = AM_ABS; end
                8'h5D: begin d.op = OP_EOR; d.mode = AM_ABSX; end
                8'h5E: begin d.op = OP_LSR; d.mode = AM_ABSX; end
                8'h5F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h60: begin d.op = OP_RTS; d.mode = AM_IMP; end
                8'h61: begin d.op = OP_ADC; d.mode = AM_INDX; end
                8'h62: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'h63: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h64: begin d.op = OP_STZ; d.mode = AM_ZP; end
                8'h65: begin d.op = OP_ADC; d.mode = AM_ZP; end
                8'h66: begin d.op = OP_ROR; d.mode = AM_ZP; end
                8'h67: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h68: begin d.op = OP_PLA; d.mode = AM_IMP; end
                8'h69: begin d.op = OP_ADC; d.mode = AM_IMM; end
                8'h6A: begin d.op = OP_ROR; d.mode = AM_ACC; end
                8'h6B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h6C: begin d.op = OP_JMP; d.mode = AM_ABSIND; end
                8'h6D: begin d.op = OP_ADC; d.mode = AM_ABS; end
                8'h6E: begin d.op = OP_ROR; d.mode = AM_ABS; end
                8'h6F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h70: begin d.op = OP_BVS; d.mode = AM_REL; end
                8'h71: begin d.op = OP_ADC; d.mode = AM_INDY; end
                8'h72: begin d.op = OP_ADC; d.mode = AM_ZPIND; end
                8'h73: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h74: begin d.op = OP_STZ; d.mode = AM_ZPX; end
                8'h75: begin d.op = OP_ADC; d.mode = AM_ZPX; end
                8'h76: begin d.op = OP_ROR; d.mode = AM_ZPX; end
                8'h77: begin d.op = OP_RMB; d.mode = AM_ZP; end
                8'h78: begin d.op = OP_SEI; d.mode = AM_IMP; end
                8'h79: begin d.op = OP_ADC; d.mode = AM_ABSY; end
                8'h7A: begin d.op = OP_PLY; d.mode = AM_IMP; end
                8'h7B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h7C: begin d.op = OP_JMP; d.mode = AM_ABSXIND; end
                8'h7D: begin d.op = OP_ADC; d.mode = AM_ABSX; end
                8'h7E: begin d.op = OP_ROR; d.mode = AM_ABSX; end
                8'h7F: begin d.op = OP_BBR; d.mode = AM_ZPREL; end

                8'h80: begin d.op = OP_BRA; d.mode = AM_REL; end
                8'h81: begin d.op = OP_STA; d.mode = AM_INDX; end
                8'h82: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'h83: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h84: begin d.op = OP_STY; d.mode = AM_ZP; end
                8'h85: begin d.op = OP_STA; d.mode = AM_ZP; end
                8'h86: begin d.op = OP_STX; d.mode = AM_ZP; end
                8'h87: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'h88: begin d.op = OP_DEY; d.mode = AM_IMP; end
                8'h89: begin d.op = OP_BIT; d.mode = AM_IMM; end
                8'h8A: begin d.op = OP_TXA; d.mode = AM_IMP; end
                8'h8B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h8C: begin d.op = OP_STY; d.mode = AM_ABS; end
                8'h8D: begin d.op = OP_STA; d.mode = AM_ABS; end
                8'h8E: begin d.op = OP_STX; d.mode = AM_ABS; end
                8'h8F: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'h90: begin d.op = OP_BCC; d.mode = AM_REL; end
                8'h91: begin d.op = OP_STA; d.mode = AM_INDY; end
                8'h92: begin d.op = OP_STA; d.mode = AM_ZPIND; end
                8'h93: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h94: begin d.op = OP_STY; d.mode = AM_ZPX; end
                8'h95: begin d.op = OP_STA; d.mode = AM_ZPX; end
                8'h96: begin d.op = OP_STX; d.mode = AM_ZPY; end
                8'h97: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'h98: begin d.op = OP_TYA; d.mode = AM_IMP; end
                8'h99: begin d.op = OP_STA; d.mode = AM_ABSY; end
                8'h9A: begin d.op = OP_TXS; d.mode = AM_IMP; end
                8'h9B: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'h9C: begin d.op = OP_STZ; d.mode = AM_ABS; end
                8'h9D: begin d.op = OP_STA; d.mode = AM_ABSX; end
                8'h9E: begin d.op = OP_STZ; d.mode = AM_ABSX; end
                8'h9F: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'hA0: begin d.op = OP_LDY; d.mode = AM_IMM; end
                8'hA1: begin d.op = OP_LDA; d.mode = AM_INDX; end
                8'hA2: begin d.op = OP_LDX; d.mode = AM_IMM; end
                8'hA3: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hA4: begin d.op = OP_LDY; d.mode = AM_ZP; end
                8'hA5: begin d.op = OP_LDA; d.mode = AM_ZP; end
                8'hA6: begin d.op = OP_LDX; d.mode = AM_ZP; end
                8'hA7: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'hA8: begin d.op = OP_TAY; d.mode = AM_IMP; end
                8'hA9: begin d.op = OP_LDA; d.mode = AM_IMM; end
                8'hAA: begin d.op = OP_TAX; d.mode = AM_IMP; end
                8'hAB: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hAC: begin d.op = OP_LDY; d.mode = AM_ABS; end
                8'hAD: begin d.op = OP_LDA; d.mode = AM_ABS; end
                8'hAE: begin d.op = OP_LDX; d.mode = AM_ABS; end
                8'hAF: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'hB0: begin d.op = OP_BCS; d.mode = AM_REL; end
                8'hB1: begin d.op = OP_LDA; d.mode = AM_INDY; end
                8'hB2: begin d.op = OP_LDA; d.mode = AM_ZPIND; end
                8'hB3: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hB4: begin d.op = OP_LDY; d.mode = AM_ZPX; end
                8'hB5: begin d.op = OP_LDA; d.mode = AM_ZPX; end
                8'hB6: begin d.op = OP_LDX; d.mode = AM_ZPY; end
                8'hB7: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'hB8: begin d.op = OP_CLV; d.mode = AM_IMP; end
                8'hB9: begin d.op = OP_LDA; d.mode = AM_ABSY; end
                8'hBA: begin d.op = OP_TSX; d.mode = AM_IMP; end
                8'hBB: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hBC: begin d.op = OP_LDY; d.mode = AM_ABSX; end
                8'hBD: begin d.op = OP_LDA; d.mode = AM_ABSX; end
                8'hBE: begin d.op = OP_LDX; d.mode = AM_ABSY; end
                8'hBF: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'hC0: begin d.op = OP_CPY; d.mode = AM_IMM; end
                8'hC1: begin d.op = OP_CMP; d.mode = AM_INDX; end
                8'hC2: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'hC3: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hC4: begin d.op = OP_CPY; d.mode = AM_ZP; end
                8'hC5: begin d.op = OP_CMP; d.mode = AM_ZP; end
                8'hC6: begin d.op = OP_DEC; d.mode = AM_ZP; end
                8'hC7: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'hC8: begin d.op = OP_INY; d.mode = AM_IMP; end
                8'hC9: begin d.op = OP_CMP; d.mode = AM_IMM; end
                8'hCA: begin d.op = OP_DEX; d.mode = AM_IMP; end
                8'hCB: begin d.op = OP_WAI; d.mode = AM_IMP; end
                8'hCC: begin d.op = OP_CPY; d.mode = AM_ABS; end
                8'hCD: begin d.op = OP_CMP; d.mode = AM_ABS; end
                8'hCE: begin d.op = OP_DEC; d.mode = AM_ABS; end
                8'hCF: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'hD0: begin d.op = OP_BNE; d.mode = AM_REL; end
                8'hD1: begin d.op = OP_CMP; d.mode = AM_INDY; end
                8'hD2: begin d.op = OP_CMP; d.mode = AM_ZPIND; end
                8'hD3: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hD4: begin d.op = OP_NOP; d.mode = AM_ZPX; end
                8'hD5: begin d.op = OP_CMP; d.mode = AM_ZPX; end
                8'hD6: begin d.op = OP_DEC; d.mode = AM_ZPX; end
                8'hD7: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'hD8: begin d.op = OP_CLD; d.mode = AM_IMP; end
                8'hD9: begin d.op = OP_CMP; d.mode = AM_ABSY; end
                8'hDA: begin d.op = OP_PHX; d.mode = AM_IMP; end
                8'hDB: begin d.op = OP_STP; d.mode = AM_IMP; end
                8'hDC: begin d.op = OP_NOP; d.mode = AM_ABS; end
                8'hDD: begin d.op = OP_CMP; d.mode = AM_ABSX; end
                8'hDE: begin d.op = OP_DEC; d.mode = AM_ABSX; end
                8'hDF: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'hE0: begin d.op = OP_CPX; d.mode = AM_IMM; end
                8'hE1: begin d.op = OP_SBC; d.mode = AM_INDX; end
                8'hE2: begin d.op = OP_NOP; d.mode = AM_IMM; end
                8'hE3: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hE4: begin d.op = OP_CPX; d.mode = AM_ZP; end
                8'hE5: begin d.op = OP_SBC; d.mode = AM_ZP; end
                8'hE6: begin d.op = OP_INC; d.mode = AM_ZP; end
                8'hE7: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'hE8: begin d.op = OP_INX; d.mode = AM_IMP; end
                8'hE9: begin d.op = OP_SBC; d.mode = AM_IMM; end
                8'hEA: begin d.op = OP_NOP; d.mode = AM_IMP; end
                8'hEB: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hEC: begin d.op = OP_CPX; d.mode = AM_ABS; end
                8'hED: begin d.op = OP_SBC; d.mode = AM_ABS; end
                8'hEE: begin d.op = OP_INC; d.mode = AM_ABS; end
                8'hEF: begin d.op = OP_BBS; d.mode = AM_ZPREL; end

                8'hF0: begin d.op = OP_BEQ; d.mode = AM_REL; end
                8'hF1: begin d.op = OP_SBC; d.mode = AM_INDY; end
                8'hF2: begin d.op = OP_SBC; d.mode = AM_ZPIND; end
                8'hF3: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hF4: begin d.op = OP_NOP; d.mode = AM_ZPX; end
                8'hF5: begin d.op = OP_SBC; d.mode = AM_ZPX; end
                8'hF6: begin d.op = OP_INC; d.mode = AM_ZPX; end
                8'hF7: begin d.op = OP_SMB; d.mode = AM_ZP; end
                8'hF8: begin d.op = OP_SED; d.mode = AM_IMP; end
                8'hF9: begin d.op = OP_SBC; d.mode = AM_ABSY; end
                8'hFA: begin d.op = OP_PLX; d.mode = AM_IMP; end
                8'hFB: begin d.op = OP_NOP; d.mode = AM_IMP; d.one_cycle = 1'b1; end
                8'hFC: begin d.op = OP_NOP; d.mode = AM_ABS; end
                8'hFD: begin d.op = OP_SBC; d.mode = AM_ABSX; end
                8'hFE: begin d.op = OP_INC; d.mode = AM_ABSX; end
                8'hFF: begin d.op = OP_BBS; d.mode = AM_ZPREL; end
                default: begin end
            endcase

            decode_opcode = d;
        end
    endfunction

    function automatic logic [7:0] normalize_p(input logic [7:0] value);
        normalize_p = value | 8'h20;
    endfunction

    function automatic logic [7:0] with_nz(
        input logic [7:0] flags,
        input logic [7:0] value
    );
        logic [7:0] next_flags;
        begin
            next_flags = normalize_p(flags);
            next_flags[P_N] = value[7];
            next_flags[P_Z] = (value == 8'h00);
            with_nz = next_flags;
        end
    endfunction

    // {new P, new A}.  W65C02S decimal mode updates N and Z from the
    // adjusted result and consumes one additional bus cycle.
    function automatic logic [15:0] adc_result(
        input logic [7:0] accum,
        input logic [7:0] value,
        input logic [7:0] flags
    );
        logic [8:0] binary_sum;
        logic [5:0] low_digit;
        logic [5:0] high_digit;
        logic       low_carry;
        logic       decimal_carry;
        logic       overflow;
        logic [7:0] next_a;
        logic [7:0] next_p;
        begin
            binary_sum = {1'b0, accum} + {1'b0, value} + flags[P_C];

            if (flags[P_D]) begin
                // Correct each digit independently.  Comparing the combined
                // byte against $99 is wrong for invalid BCD operands: for
                // example, $8f + $04 + 1 is $9a, not $fa.
                low_digit = {2'b00, accum[3:0]} +
                            {2'b00, value[3:0]} + flags[P_C];
                low_carry = (low_digit > 6'd9);
                if (low_carry)
                    low_digit = low_digit + 6'd6;

                high_digit = {2'b00, accum[7:4]} +
                             {2'b00, value[7:4]} + low_carry;
                // The W65C02 derives V after low-digit correction but before
                // high-digit correction.  This differs from a plain binary
                // overflow test for invalid BCD inputs such as $3a + $42.
                overflow = (~(accum[7] ^ value[7])) &
                           (accum[7] ^ high_digit[3]);
                decimal_carry = (high_digit > 6'd9);
                if (decimal_carry)
                    high_digit = high_digit + 6'd6;
                next_a = {high_digit[3:0], low_digit[3:0]};
            end else begin
                decimal_carry = binary_sum[8];
                overflow = (~(accum[7] ^ value[7])) &
                           (accum[7] ^ binary_sum[7]);
                next_a = binary_sum[7:0];
            end

            next_p = with_nz(flags, next_a);
            next_p[P_C] = decimal_carry;
            next_p[P_V] = overflow;
            adc_result = {next_p, next_a};
        end
    endfunction

    function automatic logic [15:0] sbc_result(
        input logic [7:0] accum,
        input logic [7:0] value,
        input logic [7:0] flags
    );
        logic signed [9:0] binary_diff;
        logic signed [5:0] low_binary;
        logic signed [9:0] decimal_stage;
        logic              low_borrow;
        logic [7:0]        decimal_value;
        logic [7:0] next_a;
        logic [7:0] next_p;
        begin
            binary_diff = $signed({1'b0, accum}) -
                          $signed({1'b0, value}) -
                          (flags[P_C] ? 10'sd0 : 10'sd1);

            if (flags[P_D]) begin
                // Model the two CMOS decimal correction stages explicitly.
                // The final low-digit correction is still required after a
                // high-digit borrow for invalid BCD operands (for example,
                // $00 - $0b produces $8f rather than $9f).
                low_binary = $signed({1'b0, accum[3:0]}) -
                             $signed({1'b0, value[3:0]}) -
                             (flags[P_C] ? 6'sd0 : 6'sd1);
                low_borrow = (low_binary < 0);

                if (low_borrow) begin
                    decimal_stage =
                        $signed({2'b00, accum[7:4], low_binary[3:0]}) -
                        $signed({2'b00, value[7:4], 4'hF}) - 10'sd1;
                end else begin
                    decimal_stage =
                        $signed({2'b00, accum[7:4], low_binary[3:0]}) -
                        $signed({2'b00, value[7:4], 4'h0});
                end

                decimal_value = decimal_stage[7:0];
                if (decimal_stage < 0)
                    decimal_value = decimal_value - 8'h60;
                if (low_borrow)
                    decimal_value = decimal_value - 8'h06;
                next_a = decimal_value;
            end else begin
                next_a = binary_diff[7:0];
            end

            next_p = with_nz(flags, next_a);
            next_p[P_C] = !binary_diff[9];
            next_p[P_V] = (accum[7] ^ value[7]) &
                          (accum[7] ^ binary_diff[7]);
            sbc_result = {next_p, next_a};
        end
    endfunction

    function automatic logic branch_taken(input op_t op, input logic [7:0] flags);
        case (op)
            OP_BPL: branch_taken = !flags[P_N];
            OP_BMI: branch_taken =  flags[P_N];
            OP_BVC: branch_taken = !flags[P_V];
            OP_BVS: branch_taken =  flags[P_V];
            OP_BCC: branch_taken = !flags[P_C];
            OP_BCS: branch_taken =  flags[P_C];
            OP_BNE: branch_taken = !flags[P_Z];
            OP_BEQ: branch_taken =  flags[P_Z];
            OP_BRA: branch_taken = 1'b1;
            default: branch_taken = 1'b0;
        endcase
    endfunction

    function automatic logic [7:0] store_value(input op_t op);
        case (op)
            OP_STA: store_value = a_q;
            OP_STX: store_value = x_q;
            OP_STY: store_value = y_q;
            default: store_value = 8'h00;
        endcase
    endfunction

    function automatic logic [7:0] stack_push_value(input op_t op);
        case (op)
            OP_PHP: stack_push_value = p_q | 8'h30;
            OP_PHA: stack_push_value = a_q;
            OP_PHX: stack_push_value = x_q;
            OP_PHY: stack_push_value = y_q;
            default: stack_push_value = 8'h00;
        endcase
    endfunction

    task automatic apply_read_value(input op_t operation,
                                    input logic immediate,
                                    input logic [7:0] value);
        // Decimal ADC/SBC use the registered extra-cycle path. Keep their
        // correction logic out of these binary-only architectural updates.
        logic [8:0] compare_value;
        logic [15:0] arithmetic;
        logic [7:0] next_value;
        begin
            case (operation)
                OP_ORA: begin
                    next_value = a_q | value;
                    a_q <= next_value;
                    p_q <= with_nz(p_q, next_value);
                end
                OP_AND: begin
                    next_value = a_q & value;
                    a_q <= next_value;
                    p_q <= with_nz(p_q, next_value);
                end
                OP_EOR: begin
                    next_value = a_q ^ value;
                    a_q <= next_value;
                    p_q <= with_nz(p_q, next_value);
                end
                OP_ADC: begin
                    arithmetic = adc_result(a_q, value, p_q & 8'hF7);
                    p_q <= arithmetic[15:8];
                    a_q <= arithmetic[7:0];
                end
                OP_SBC: begin
                    arithmetic = sbc_result(a_q, value, p_q & 8'hF7);
                    p_q <= arithmetic[15:8];
                    a_q <= arithmetic[7:0];
                end
                OP_CMP: begin
                    compare_value = {1'b0, a_q} - {1'b0, value};
                    p_q <= with_nz({p_q[7:1], (a_q >= value)}, compare_value[7:0]);
                end
                OP_CPX: begin
                    compare_value = {1'b0, x_q} - {1'b0, value};
                    p_q <= with_nz({p_q[7:1], (x_q >= value)}, compare_value[7:0]);
                end
                OP_CPY: begin
                    compare_value = {1'b0, y_q} - {1'b0, value};
                    p_q <= with_nz({p_q[7:1], (y_q >= value)}, compare_value[7:0]);
                end
                OP_BIT: begin
                    p_q[P_Z] <= ((a_q & value) == 8'h00);
                    if (!immediate) begin
                        p_q[P_N] <= value[7];
                        p_q[P_V] <= value[6];
                    end
                end
                OP_LDA: begin
                    a_q <= value;
                    p_q <= with_nz(p_q, value);
                end
                OP_LDX: begin
                    x_q <= value;
                    p_q <= with_nz(p_q, value);
                end
                OP_LDY: begin
                    y_q <= value;
                    p_q <= with_nz(p_q, value);
                end
                default: begin end
            endcase
        end
    endtask

    task automatic apply_implied(input op_t operation);
        logic [7:0] next_value;
        begin
            case (operation)
                OP_CLC: p_q[P_C] <= 1'b0;
                OP_SEC: p_q[P_C] <= 1'b1;
                OP_CLI: p_q[P_I] <= 1'b0;
                OP_SEI: p_q[P_I] <= 1'b1;
                OP_CLV: p_q[P_V] <= 1'b0;
                OP_CLD: p_q[P_D] <= 1'b0;
                OP_SED: p_q[P_D] <= 1'b1;

                OP_TAX: begin x_q <= a_q; p_q <= with_nz(p_q, a_q); end
                OP_TXA: begin a_q <= x_q; p_q <= with_nz(p_q, x_q); end
                OP_TAY: begin y_q <= a_q; p_q <= with_nz(p_q, a_q); end
                OP_TYA: begin a_q <= y_q; p_q <= with_nz(p_q, y_q); end
                OP_TSX: begin x_q <= s_q; p_q <= with_nz(p_q, s_q); end
                OP_TXS: s_q <= x_q;

                OP_DEX: begin next_value = x_q - 8'd1; x_q <= next_value; p_q <= with_nz(p_q, next_value); end
                OP_DEY: begin next_value = y_q - 8'd1; y_q <= next_value; p_q <= with_nz(p_q, next_value); end
                OP_INX: begin next_value = x_q + 8'd1; x_q <= next_value; p_q <= with_nz(p_q, next_value); end
                OP_INY: begin next_value = y_q + 8'd1; y_q <= next_value; p_q <= with_nz(p_q, next_value); end

                OP_ASL: begin
                    next_value = {a_q[6:0], 1'b0};
                    a_q <= next_value;
                    p_q <= with_nz({p_q[7:1], a_q[7]}, next_value);
                end
                OP_LSR: begin
                    next_value = {1'b0, a_q[7:1]};
                    a_q <= next_value;
                    p_q <= with_nz({p_q[7:1], a_q[0]}, next_value);
                end
                OP_ROL: begin
                    next_value = {a_q[6:0], p_q[P_C]};
                    a_q <= next_value;
                    p_q <= with_nz({p_q[7:1], a_q[7]}, next_value);
                end
                OP_ROR: begin
                    next_value = {p_q[P_C], a_q[7:1]};
                    a_q <= next_value;
                    p_q <= with_nz({p_q[7:1], a_q[0]}, next_value);
                end
                OP_INC: begin
                    next_value = a_q + 8'd1;
                    a_q <= next_value;
                    p_q <= with_nz(p_q, next_value);
                end
                OP_DEC: begin
                    next_value = a_q - 8'd1;
                    a_q <= next_value;
                    p_q <= with_nz(p_q, next_value);
                end
                default: begin end
            endcase
        end
    endtask

    task automatic prepare_rmw(input logic [7:0] value);
        logic [7:0] next_value;
        begin
            next_value = value;
            case (op_q)
                OP_ASL: begin
                    next_value = {value[6:0], 1'b0};
                    p_q <= with_nz({p_q[7:1], value[7]}, next_value);
                end
                OP_LSR: begin
                    next_value = {1'b0, value[7:1]};
                    p_q <= with_nz({p_q[7:1], value[0]}, next_value);
                end
                OP_ROL: begin
                    next_value = {value[6:0], p_q[P_C]};
                    p_q <= with_nz({p_q[7:1], value[7]}, next_value);
                end
                OP_ROR: begin
                    next_value = {p_q[P_C], value[7:1]};
                    p_q <= with_nz({p_q[7:1], value[0]}, next_value);
                end
                OP_INC: begin
                    next_value = value + 8'd1;
                    p_q <= with_nz(p_q, next_value);
                end
                OP_DEC: begin
                    next_value = value - 8'd1;
                    p_q <= with_nz(p_q, next_value);
                end
                OP_TSB: begin
                    next_value = value | a_q;
                    p_q[P_Z] <= ((value & a_q) == 8'h00);
                end
                OP_TRB: begin
                    next_value = value & ~a_q;
                    p_q[P_Z] <= ((value & a_q) == 8'h00);
                end
                OP_RMB: next_value = value & ~(8'h01 << ir_q[6:4]);
                OP_SMB: next_value = value |  (8'h01 << ir_q[6:4]);
                default: begin end
            endcase
            result_q <= next_value;
        end
    endtask

    decode_t fetch_decode;
    assign fetch_decode = decode_opcode(data_in);

    wire fetch_interrupt = nmi_pending_q || nmi_edge || (!irq_n && !p_q[P_I]);
    wire turbo_fetch_skip_pc = turbo_requested && !fetch_interrupt &&
                               !fetch_decode.one_cycle &&
                               relative_base[15:12] != 4'hC;
    wire abs_index_cross = (mode_q == AM_ABSX) ? index_sum_x[8] : index_sum_y[8];
    wire abs_index_dummy = kind_q == KIND_WRITE ||
                           (kind_q == KIND_RMW && (op_q == OP_INC || op_q == OP_DEC)) ||
                           abs_index_cross;
    // Same-page STA reads the destination; other indexed dummy cycles read
    // the last instruction byte. Preserve either address when it is I/O.
    wire turbo_skip_abs_dummy = turbo_instruction && abs_index_dummy &&
        ((op_q == OP_STA && !abs_index_cross) ? data_in[7:4] != 4'hC
                                             : pc_q[15:12] != 4'hC);
    wire [15:0] previous_pc = pc_q - 16'd1;
    wire turbo_skip_indy_dummy = turbo_instruction && previous_pc[15:12] != 4'hC;
    wire turbo_skip_rmw_dummy = turbo_instruction && ea_q[15:12] != 4'hC;
    wire turbo_skip_rts_final = turbo_instruction && data_in[7:4] != 4'hC;

    localparam logic [1:0] PC_MOVE_SAME = 2'd0;
    localparam logic [1:0] PC_MOVE_INC  = 2'd1;
    localparam logic [1:0] PC_MOVE_JUMP = 2'd2;
    localparam logic [1:0] PC_MOVE_FUSED = 2'd3;
    logic [1:0] pc_move_q;
    assign pc_move = pc_move_q;

    // ---- Fused fetch: the operand cycles in the opcode step ----
    // What the opcode alone tells about a fused fetch. Each field is a
    // function of the eight opcode bits only, so that the choice among the
    // fused cases does not go through the general decode.
    typedef struct packed {
        logic valid;       // the opcode has a fused form
        logic two;         // it takes two operand bytes
        logic imm;         // one-hot class of the fused work
        logic zp;
        logic zpx;
        logic zpy;
        logic indx;
        logic ptr;         // (zp),Y and (zp)
        logic rel;
        logic abs_mem;
        logic jmp;
        logic absx;
        logic absy;
        logic k_write;     // kind of the memory cycle that follows
        logic k_rmw;
        logic decimal;     // ADC or SBC: no fused immediate in decimal mode
        logic index_dummy; // an indexed write, INC or DEC has a dummy cycle
        logic br_always;   // BRA
        logic br_n;        // one-hot flag that a conditional branch tests
        logic br_v;
        logic br_c;
        logic br_z;
        logic br_set;      // the branch is taken when that flag is set
        logic i_ora;       // one-hot operation of a fused immediate
        logic i_and;
        logic i_eor;
        logic i_cmp;
        logic i_cpx;
        logic i_cpy;
        logic i_bit;
        logic i_lda;
        logic i_ldx;
        logic i_ldy;
    } fuse_class_t;

    function automatic fuse_class_t fuse_class_of(input logic [7:0] opcode);
        decode_t d;
        kind_t k;
        logic memory;
        fuse_class_t c;
        begin
            d = decode_opcode(opcode);
            k = kind_for_op(d.op);
            memory = (k == KIND_READ || k == KIND_WRITE || k == KIND_RMW);
            c = '0;
            if (!d.one_cycle) begin
                case (d.mode)
                    // ADC and SBC keep the operand step: a fused form
                    // would share their adder with the operand path and
                    // put a select in front of the decimal logic.
                    AM_IMM:   c.imm  = memory && d.op != OP_ADC && d.op != OP_SBC;
                    AM_ZP:    c.zp   = memory;
                    AM_ZPX:   c.zpx  = memory;
                    AM_ZPY:   c.zpy  = memory;
                    AM_INDX:  c.indx = memory;
                    AM_INDY, AM_ZPIND: c.ptr = memory;
                    AM_REL:   c.rel  = (k == KIND_BRANCH);
                    AM_ABS: begin
                        c.abs_mem = memory && d.op != OP_NOP;
                        c.jmp = (d.op == OP_JMP);
                    end
                    AM_ABSX:  c.absx = memory && d.op != OP_NOP;
                    AM_ABSY:  c.absy = memory && d.op != OP_NOP;
                    default: begin end
                endcase
            end
            c.two = c.abs_mem || c.jmp || c.absx || c.absy;
            c.valid = c.imm || c.zp || c.zpx || c.zpy || c.indx || c.ptr ||
                      c.rel || c.two;
            c.k_write = (k == KIND_WRITE);
            c.k_rmw = (k == KIND_RMW);
            c.decimal = (d.op == OP_ADC || d.op == OP_SBC);
            c.index_dummy = (k == KIND_WRITE) ||
                (k == KIND_RMW && (d.op == OP_INC || d.op == OP_DEC));
            c.br_always = c.rel && d.op == OP_BRA;
            c.br_n = c.rel && (d.op == OP_BPL || d.op == OP_BMI);
            c.br_v = c.rel && (d.op == OP_BVC || d.op == OP_BVS);
            c.br_c = c.rel && (d.op == OP_BCC || d.op == OP_BCS);
            c.br_z = c.rel && (d.op == OP_BNE || d.op == OP_BEQ);
            c.br_set = (d.op == OP_BMI || d.op == OP_BVS || d.op == OP_BCS ||
                        d.op == OP_BEQ);
            c.i_ora = c.imm && d.op == OP_ORA;
            c.i_and = c.imm && d.op == OP_AND;
            c.i_eor = c.imm && d.op == OP_EOR;
            c.i_cmp = c.imm && d.op == OP_CMP;
            c.i_cpx = c.imm && d.op == OP_CPX;
            c.i_cpy = c.imm && d.op == OP_CPY;
            c.i_bit = c.imm && d.op == OP_BIT;
            c.i_lda = c.imm && d.op == OP_LDA;
            c.i_ldx = c.imm && d.op == OP_LDX;
            c.i_ldy = c.imm && d.op == OP_LDY;
            // An immediate with no operation here keeps the operand step.
            if (c.imm && !(c.i_ora || c.i_and || c.i_eor || c.i_cmp || c.i_cpx ||
                           c.i_cpy || c.i_bit || c.i_lda || c.i_ldx || c.i_ldy)) begin
                c.imm = 1'b0;
                c.valid = 1'b0;
            end
            fuse_class_of = c;
        end
    endfunction

    // A table of 256 entries, so that the class is one LUT-ROM read from
    // the opcode and not a chain through the general decode.
    (* rom_style = "distributed" *) logic [$bits(fuse_class_t)-1:0] fuse_rom [0:255];
    initial begin
        for (int i = 0; i < 256; i++)
            fuse_rom[i] = fuse_class_of(8'(i));
    end
    fuse_class_t fuse;
    assign fuse = fuse_class_t'(fuse_rom[data_in]);

    wire [7:0]  ahead0 = ahead_data[7:0];
    wire [7:0]  ahead1 = ahead_data[15:8];
    wire [15:0] fuse_pc2 = pc_q + 16'd2;
    wire [15:0] fuse_pc3 = pc_q + 16'd3;
    wire [15:0] fuse_target = fuse_pc2 + {{8{ahead0[7]}}, ahead0};
    wire [8:0]  fuse_sum_x = {1'b0, ahead0} + {1'b0, x_q};
    wire [8:0]  fuse_sum_y = {1'b0, ahead0} + {1'b0, y_q};
    wire [15:0] fuse_abs = {ahead1, ahead0};
    wire [15:0] fuse_abs_x = fuse_abs + {8'h00, x_q};
    wire [15:0] fuse_abs_y = fuse_abs + {8'h00, y_q};
    // The same result as branch_taken, from the class table.
    wire fuse_flag = (fuse.br_n && p_q[P_N]) || (fuse.br_v && p_q[P_V]) ||
                     (fuse.br_c && p_q[P_C]) || (fuse.br_z && p_q[P_Z]);
    wire fuse_taken = fuse.br_always ||
        ((fuse.br_n || fuse.br_v || fuse.br_c || fuse.br_z) &&
         fuse_flag == fuse.br_set);
    wire fuse_index_cross = fuse.absx ? fuse_sum_x[8] : fuse_sum_y[8];
    // Conditions that do not depend on the opcode: TURBO, no interrupt,
    // a byte ahead, and no I/O page under the operand bytes.
    // PC+1 and PC+2 are outside $Cxxx when PC is not in $BFFE-$CFFF. This
    // form needs no adder; it leaves out $CFFE and $CFFF, where no code of
    // untimed memory is.
    wire fuse_pc_ok = pc_q[15:12] != 4'hC && pc_q[15:1] != 15'h5FFF;
    wire fuse_env = state_q == ST_FETCH && turbo_requested &&
                    fuse_pc_ok && ahead_valid[0];
    // A taken branch reads the page of the next PC twice. The indexed dummy
    // read is at the target or at PC+2: take the short way only when the
    // two are not I/O. No decimal immediate: it has its extra cycle.
    wire fuse_candidate = fuse_env && fuse.valid &&
        (!fuse.two || ahead_valid[1]) &&
        (!(fuse.absx || fuse.absy) || ahead1[7:4] != 4'hC);
    assign prefetch_operand_count = !fuse_candidate ? 2'd0 : fuse.two ? 2'd2 : 2'd1;
    wire fuse_go = fuse_candidate && !fetch_interrupt;
    assign fused_bytes = !fuse_go ? 2'd0 : fuse.two ? 2'd2 : 2'd1;

    // The work of ST_OPERAND (and ST_ABS_HI) with the bytes read ahead.
    task automatic fuse_operand;
        begin
            operand_q <= ahead0;
            pc_q <= fuse.two ? fuse_pc3 : fuse_pc2;
            pc_move_q <= PC_MOVE_FUSED;
            if (fuse.two) begin
                lo_q <= ahead0;
                hi_q <= ahead1;
                dummy_addr_q <= fuse_pc2;
            end
            // The immediate operations, chosen by the one-hot bits of the
            // class table (the same results as apply_read_value).
            if (fuse.i_ora) begin
                a_q <= a_q | ahead0;
                p_q <= with_nz(p_q, a_q | ahead0);
            end
            if (fuse.i_and) begin
                a_q <= a_q & ahead0;
                p_q <= with_nz(p_q, a_q & ahead0);
            end
            if (fuse.i_eor) begin
                a_q <= a_q ^ ahead0;
                p_q <= with_nz(p_q, a_q ^ ahead0);
            end
            if (fuse.i_cmp)
                p_q <= with_nz({p_q[7:1], (a_q >= ahead0)}, a_q - ahead0);
            if (fuse.i_cpx)
                p_q <= with_nz({p_q[7:1], (x_q >= ahead0)}, x_q - ahead0);
            if (fuse.i_cpy)
                p_q <= with_nz({p_q[7:1], (y_q >= ahead0)}, y_q - ahead0);
            if (fuse.i_bit)
                p_q[P_Z] <= ((a_q & ahead0) == 8'h00);
            if (fuse.i_lda) begin
                a_q <= ahead0;
                p_q <= with_nz(p_q, ahead0);
            end
            if (fuse.i_ldx) begin
                x_q <= ahead0;
                p_q <= with_nz(p_q, ahead0);
            end
            if (fuse.i_ldy) begin
                y_q <= ahead0;
                p_q <= with_nz(p_q, ahead0);
            end
            if (fuse.zp)      ea_q <= {8'h00, ahead0};
            if (fuse.zpx)     ea_q <= {8'h00, fuse_sum_x[7:0]};
            if (fuse.zpy)     ea_q <= {8'h00, fuse_sum_y[7:0]};
            if (fuse.abs_mem) ea_q <= fuse_abs;
            if (fuse.absx) begin
                ea_q <= fuse_abs_x;
                page_cross_q <= fuse_sum_x[8];
            end
            if (fuse.absy) begin
                ea_q <= fuse_abs_y;
                page_cross_q <= fuse_sum_y[8];
            end
            if (fuse.indx)    ptr_q <= fuse_sum_x[7:0];
            if (fuse.ptr)     ptr_q <= ahead0;
            if (fuse.rel) begin
                target_q <= fuse_target;
                page_cross_q <= fuse_pc2[15:8] != fuse_target[15:8];
                if (fuse_taken) begin
                    pc_q <= fuse_target;
                    pc_move_q <= PC_MOVE_JUMP;
                end
            end
            if (fuse.jmp) begin
                pc_q <= fuse_abs;
                pc_move_q <= PC_MOVE_JUMP;
            end

            if (fuse.imm || fuse.rel || fuse.jmp) begin
                instruction_done <= 1'b1;
                begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
            end else if (fuse.indx || fuse.ptr) begin
                begin state_q <= ST_PTR_LO; asel_q <= asel_of(ST_PTR_LO); end
            end else if (fuse.k_write) begin
                begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
            end else if (fuse.k_rmw) begin
                begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
            end else begin
                begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
            end
        end
    endtask

    // Account for classic time at the edge that removes subsequent dummy
    // reads. Device logic can drain these ticks before the next CPU access;
    // a stalled step must not consume any ticks. Classic mode always emits 1.
    always_comb begin
        cycle_ticks = 4'd1;
        case (state_q)
            ST_FETCH: begin
                if (fuse_go) begin
                    // Fetch, the operand cycles, and the dummy cycles that
                    // TURBO leaves out of those.
                    cycle_ticks = 4'd2;
                    if (fuse.zpx || fuse.zpy || fuse.indx || fuse.abs_mem || fuse.jmp)
                        cycle_ticks = 4'd3;
                    if (fuse.rel && fuse_taken)
                        cycle_ticks = (fuse_pc2[15:8] != fuse_target[15:8]) ? 4'd4 : 4'd3;
                    if (fuse.absx || fuse.absy)
                        cycle_ticks = (fuse.index_dummy || fuse_index_cross) ? 4'd4 : 4'd3;
                end else if (turbo_fetch_skip_pc) begin
                    case (fetch_decode.op)
                        OP_PHP, OP_PHA, OP_PHX, OP_PHY: cycle_ticks = 4'd2;
                        OP_PLP, OP_PLA, OP_PLX, OP_PLY, OP_RTS, OP_RTI:
                            cycle_ticks = 4'd3;
                        OP_BRK, OP_JSR, OP_WAI, OP_STP: begin end
                        default: begin
                            if (fetch_decode.mode == AM_IMP || fetch_decode.mode == AM_ACC)
                                cycle_ticks = 4'd2;
                        end
                    endcase
                end
            end
            ST_OPERAND: begin
                if (turbo_instruction) begin
                    case (mode_q)
                        AM_ZPX, AM_ZPY, AM_INDX: cycle_ticks = 4'd2;
                        AM_REL: begin
                            if (branch_taken(op_q, p_q) && relative_base[15:12] != 4'hC)
                                cycle_ticks = (relative_base[15:8] != relative_target[15:8])
                                            ? 4'd3 : 4'd2;
                        end
                        default: begin end
                    endcase
                end
            end
            ST_ABS_HI: begin
                if ((mode_q == AM_ABSX || mode_q == AM_ABSY) && turbo_skip_abs_dummy)
                    cycle_ticks = 4'd2;
            end
            ST_PTR_HI: begin
                if (mode_q == AM_INDY && (kind_q == KIND_WRITE || index_sum_y[8]) &&
                    turbo_skip_indy_dummy)
                    cycle_ticks = 4'd2;
            end
            ST_RMW_READ: if (turbo_skip_rmw_dummy) cycle_ticks = 4'd2;
            ST_JSR_LOW,
            ST_PULL_DUMMY_PC,
            ST_RTS_DUMMY_PC,
            ST_RTI_DUMMY_PC: if (turbo_instruction) cycle_ticks = 4'd2;
            ST_RTS_PULL_HI: if (turbo_skip_rts_final) cycle_ticks = 4'd2;
            default: begin end
        endcase
    end

    assign addr_is_pc = (state_q == ST_FETCH) || (state_q == ST_OPERAND) ||
                        (state_q == ST_ABS_HI) || (state_q == ST_JSR_LOW);

    assign debug_pc = pc_q;
    assign debug_s  = s_q;
    assign debug_a  = a_q;
    assign debug_x  = x_q;
    assign debug_y  = y_q;
    assign debug_p  = p_q;

    always_comb begin
        waiting = (state_q == ST_WAIT);
        stopped = (state_q == ST_STOP);
        sync    = (state_q == ST_FETCH);
        vpb_n   = !(state_q == ST_RESET_VECTOR_LO || state_q == ST_RESET_VECTOR_HI ||
                    state_q == ST_INT_VECTOR_LO   || state_q == ST_INT_VECTOR_HI);
        mlb_n   = !(state_q == ST_RMW_MODIFY || state_q == ST_RMW_WRITE);
        rwb     = !asel_q[A_WRITE];

        // The select bits for the address are one-hot (see asel_of).
        unique case (1'b1)
            asel_q[A_STACK]:    addr = {8'h01, s_q};
            asel_q[A_EA]:       addr = ea_q;
            // A discarded read. Same-page STA abs,X/abs,Y reads the
            // effective address, as Apple-compatible 65C02s do; the other
            // cases read the last instruction byte. The step before chose.
            asel_q[A_DUMMY]:    addr = dummy_addr_q;
            asel_q[A_ZP]:       addr = {8'h00, operand_q};
            asel_q[A_PTR]:      addr = {8'h00, ptr_q};
            asel_q[A_PTR_INC]:  addr = {8'h00, ptr_inc_q};
            asel_q[A_VEC_LO]:   addr = vector_q;
            // The vectors are $FFFA and $FFFE: plus one sets bit 0.
            asel_q[A_VEC_HI]:   addr = {vector_q[15:1], 1'b1};
            asel_q[A_RESET_LO]: addr = 16'hFFFC;
            asel_q[A_RESET_HI]: addr = 16'hFFFD;
            asel_q[A_EA_INC]:   addr = ea_inc_q;
            asel_q[A_EA_INCW]:  addr = ea_incw_q;
            asel_q[A_BRANCH]:   addr = {pc_q[15:8], target_q[7:0]};
            default:            addr = pc_q;
        endcase

        data_out = 8'h00;
        case (state_q)
            ST_MEM_WRITE:  data_out = store_value(op_q);
            ST_RMW_WRITE:  data_out = result_q;
            ST_PUSH_WRITE: data_out = stack_push_value(op_q);
            ST_JSR_PUSH_HI, ST_INT_PUSH_HI: data_out = pc_q[15:8];
            ST_JSR_PUSH_LO, ST_INT_PUSH_LO: data_out = pc_q[7:0];
            ST_INT_PUSH_P: begin
                data_out = (op_q == OP_BRK) ? (p_q | 8'h30) : (p_q | 8'h20);
                data_out[4] = (op_q == OP_BRK);
            end
            default: begin end
        endcase
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            pc_q <= 16'h0000;
            pc_move_q <= PC_MOVE_JUMP;
            s_q <= 8'hFF;
            a_q <= 8'h00;
            x_q <= 8'h00;
            y_q <= 8'h00;
            p_q <= 8'h24;
            ir_q <= 8'h00;
            begin state_q <= ST_RESET_0; asel_q <= asel_of(ST_RESET_0); end
            op_q <= OP_NOP;
            mode_q <= AM_IMP;
            kind_q <= KIND_IMPLIED;
            instruction_turbo_q <= 1'b0;
            operand_q <= 8'h00;
            lo_q <= 8'h00;
            hi_q <= 8'h00;
            data_q <= 8'h00;
            result_q <= 8'h00;
            decimal_result_q <= 16'h0000;
            decimal_so_pending_q <= 1'b0;
            ptr_q <= 8'h00;
            ea_q <= 16'h0000;
            target_q <= 16'h0000;
            page_cross_q <= 1'b0;
            vector_q <= 16'hFFFE;
            dummy_addr_q <= 16'h0000;
            ea_inc_q <= 16'h0000;
            ea_incw_q <= 16'h0000;
            ptr_inc_q <= 8'h00;
            nmi_last_q <= 1'b1;
            nmi_pending_q <= 1'b0;
            so_last_q <= 1'b1;
            instruction_done <= 1'b0;
        end else if (DEBUG_STATE_LOAD && debug_load) begin
            pc_q <= debug_pc_in;
            pc_move_q <= PC_MOVE_JUMP;
            s_q <= debug_s_in;
            a_q <= debug_a_in;
            x_q <= debug_x_in;
            y_q <= debug_y_in;
            p_q <= normalize_p(debug_p_in);
            ir_q <= 8'h00;
            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
            op_q <= OP_NOP;
            mode_q <= AM_IMP;
            kind_q <= KIND_IMPLIED;
            instruction_turbo_q <= 1'b0;
            operand_q <= 8'h00;
            lo_q <= 8'h00;
            hi_q <= 8'h00;
            data_q <= 8'h00;
            result_q <= 8'h00;
            decimal_result_q <= 16'h0000;
            decimal_so_pending_q <= 1'b0;
            ptr_q <= 8'h00;
            ea_q <= 16'h0000;
            target_q <= 16'h0000;
            page_cross_q <= 1'b0;
            vector_q <= 16'hFFFE;
            dummy_addr_q <= 16'h0000;
            ea_inc_q <= 16'h0000;
            ea_incw_q <= 16'h0000;
            ptr_inc_q <= 8'h00;
            nmi_last_q <= nmi_n;
            nmi_pending_q <= 1'b0;
            so_last_q <= so_n;
            instruction_done <= 1'b0;
        end else begin
            instruction_done <= 1'b0;
            nmi_last_q <= nmi_n;
            so_last_q <= so_n;

            if (nmi_edge)
                nmi_pending_q <= 1'b1;
            if (so_last_q && !so_n) begin
                p_q[P_V] <= 1'b1;
                /* Arithmetic wins when SO falls on the operand edge, as it
                 * did before the retime. During the extra cycle SO wins,
                 * including while RDY or enable holds that cycle. */
                if (state_q == ST_DECIMAL_EXTRA)
                    decimal_so_pending_q <= 1'b1;
            end

            if (enable && ready) begin
                pc_move_q <= PC_MOVE_SAME;
                case (state_q)
                    ST_RESET_0: begin state_q <= ST_RESET_1; asel_q <= asel_of(ST_RESET_1); end
                    ST_RESET_1: begin state_q <= ST_RESET_STACK_0; asel_q <= asel_of(ST_RESET_STACK_0); end
                    ST_RESET_STACK_0: begin s_q <= s_q - 8'd1; begin state_q <= ST_RESET_STACK_1; asel_q <= asel_of(ST_RESET_STACK_1); end end
                    ST_RESET_STACK_1: begin s_q <= s_q - 8'd1; begin state_q <= ST_RESET_STACK_2; asel_q <= asel_of(ST_RESET_STACK_2); end end
                    ST_RESET_STACK_2: begin s_q <= s_q - 8'd1; begin state_q <= ST_RESET_VECTOR_LO; asel_q <= asel_of(ST_RESET_VECTOR_LO); end end
                    ST_RESET_VECTOR_LO: begin lo_q <= data_in; begin state_q <= ST_RESET_VECTOR_HI; asel_q <= asel_of(ST_RESET_VECTOR_HI); end end
                    ST_RESET_VECTOR_HI: begin
                        pc_q <= {data_in, lo_q};
                        pc_move_q <= PC_MOVE_JUMP;
                        p_q[P_I] <= 1'b1;
                        p_q[P_D] <= 1'b0;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_FETCH: begin
                        instruction_turbo_q <= turbo_requested;
                        ir_q <= data_in;
                        op_q <= fetch_decode.op;
                        mode_q <= fetch_decode.mode;
                        kind_q <= kind_for_op(fetch_decode.op);

                        if (fetch_interrupt) begin
                            op_q <= OP_NOP;
                            vector_q <= (nmi_pending_q || nmi_edge)
                                      ? 16'hFFFA : 16'hFFFE;
                            nmi_pending_q <= 1'b0;
                            begin state_q <= ST_INT_DUMMY; asel_q <= asel_of(ST_INT_DUMMY); end
                        end else begin
                            pc_q <= pc_q + 16'd1;
                            pc_move_q <= PC_MOVE_INC;

                            if (fetch_decode.one_cycle) begin
                                instruction_done <= 1'b1;
                                begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                            end else begin
                                case (fetch_decode.op)
                                    OP_BRK: begin
                                        vector_q <= 16'hFFFE;
                                        begin state_q <= ST_BRK_SIGNATURE; asel_q <= asel_of(ST_BRK_SIGNATURE); end
                                    end
                                    OP_JSR: begin state_q <= ST_JSR_LOW; asel_q <= asel_of(ST_JSR_LOW); end
                                    OP_RTS: begin
                                        if (turbo_fetch_skip_pc) begin
                                            s_q <= s_q + 8'd1;
                                            begin state_q <= ST_RTS_PULL_LO; asel_q <= asel_of(ST_RTS_PULL_LO); end
                                        end else begin state_q <= ST_RTS_DUMMY_PC; asel_q <= asel_of(ST_RTS_DUMMY_PC); end
                                    end
                                    OP_RTI: begin
                                        if (turbo_fetch_skip_pc) begin
                                            s_q <= s_q + 8'd1;
                                            begin state_q <= ST_RTI_PULL_P; asel_q <= asel_of(ST_RTI_PULL_P); end
                                        end else begin state_q <= ST_RTI_DUMMY_PC; asel_q <= asel_of(ST_RTI_DUMMY_PC); end
                                    end
                                    OP_PHP, OP_PHA, OP_PHX, OP_PHY:
                                        begin state_q <= turbo_fetch_skip_pc ? ST_PUSH_WRITE : ST_PUSH_DUMMY; asel_q <= asel_of(turbo_fetch_skip_pc ? ST_PUSH_WRITE : ST_PUSH_DUMMY); end
                                    OP_PLP, OP_PLA, OP_PLX, OP_PLY: begin
                                        if (turbo_fetch_skip_pc) begin
                                            s_q <= s_q + 8'd1;
                                            begin state_q <= ST_PULL_READ; asel_q <= asel_of(ST_PULL_READ); end
                                        end else begin state_q <= ST_PULL_DUMMY_PC; asel_q <= asel_of(ST_PULL_DUMMY_PC); end
                                    end
                                    OP_WAI: begin state_q <= ST_WAI_DUMMY; asel_q <= asel_of(ST_WAI_DUMMY); end
                                    OP_STP: begin state_q <= ST_STP_DUMMY; asel_q <= asel_of(ST_STP_DUMMY); end
                                    default: begin
                                        case (fetch_decode.mode)
                                            AM_IMP, AM_ACC: begin
                                                // The discarded implied read
                                                // uses PC+1. Keep it if that
                                                // address can change Apple I/O.
                                                if (turbo_fetch_skip_pc) begin
                                                    apply_implied(fetch_decode.op);
                                                    instruction_done <= 1'b1;
                                                    begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                                                end else begin
                                                    begin state_q <= ST_IMPLIED; asel_q <= asel_of(ST_IMPLIED); end
                                                end
                                            end
                                            default: begin state_q <= ST_OPERAND; asel_q <= asel_of(ST_OPERAND); end
                                        endcase
                                    end
                                endcase
                            end
                        end
                        // For an opcode with a fused form, the code above
                        // only moved PC and chose ST_OPERAND. The fused work
                        // sets these again; the last assignment is the one
                        // that counts. Other opcodes do not get here, so the
                        // plain fetch does not wait for the fused choice.
                        if (fuse_go)
                            fuse_operand();
                    end

                    ST_IMPLIED: begin
                        apply_implied(op_q);
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_OPERAND: begin
                        operand_q <= data_in;
                        pc_q <= pc_q + 16'd1;
                        pc_move_q <= PC_MOVE_INC;

                        case (mode_q)
                            AM_IMM: begin
                                if ((op_q == OP_ADC || op_q == OP_SBC) && p_q[P_D]) begin
                                    if (op_q == OP_ADC)
                                        decimal_result_q <= adc_result(a_q, data_in, p_q);
                                    else
                                        decimal_result_q <= sbc_result(a_q, data_in, p_q);
                                    decimal_so_pending_q <= 1'b0;
                                    ea_q <= (op_q == OP_ADC) ? 16'h007F : 16'h0000;
                                    begin state_q <= ST_DECIMAL_EXTRA; asel_q <= asel_of(ST_DECIMAL_EXTRA); end
                                end else begin
                                    apply_read_value(op_q, mode_q == AM_IMM, data_in);
                                    instruction_done <= 1'b1;
                                    begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                                end
                            end

                            AM_ZP: begin
                                ea_q <= {8'h00, data_in};
                                if (op_q == OP_BBR || op_q == OP_BBS)
                                    begin state_q <= ST_BIT_BRANCH_READ; asel_q <= asel_of(ST_BIT_BRANCH_READ); end
                                else if (kind_q == KIND_WRITE)
                                    begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                                else if (kind_q == KIND_RMW)
                                    begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
                                else
                                    begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                            end

                            AM_ZPX, AM_ZPY: begin
                                if (turbo_instruction) begin
                                    // The omitted indexing read is always in
                                    // zero page; the actual data access remains.
                                    if (mode_q == AM_ZPY)
                                        ea_q <= {8'h00, 8'(data_in + y_q)};
                                    else
                                        ea_q <= {8'h00, 8'(data_in + x_q)};
                                    if (kind_q == KIND_WRITE)
                                        begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                                    else if (kind_q == KIND_RMW)
                                        begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
                                    else
                                        begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                                end else begin
                                    begin state_q <= ST_ZP_INDEX; asel_q <= asel_of(ST_ZP_INDEX); end
                                end
                            end

                            AM_ABS, AM_ABSX, AM_ABSY,
                            AM_ABSIND, AM_ABSXIND: begin
                                lo_q <= data_in;
                                begin state_q <= ST_ABS_HI; asel_q <= asel_of(ST_ABS_HI); end
                            end

                            AM_INDX: begin
                                if (turbo_instruction) begin
                                    ptr_q <= data_in + x_q;
                                    begin state_q <= ST_PTR_LO; asel_q <= asel_of(ST_PTR_LO); end
                                end else begin
                                    begin state_q <= ST_INDX_DUMMY; asel_q <= asel_of(ST_INDX_DUMMY); end
                                end
                            end

                            AM_INDY, AM_ZPIND: begin
                                ptr_q <= data_in;
                                begin state_q <= ST_PTR_LO; asel_q <= asel_of(ST_PTR_LO); end
                            end

                            AM_REL: begin
                                target_q <= relative_target;
                                page_cross_q <= relative_base[15:8] != relative_target[15:8];
                                if (branch_taken(op_q, p_q)) begin
                                    // Both taken-branch dummy addresses have
                                    // the next PC's page. Never remove an I/O
                                    // read, even when its result is discarded.
                                    if (turbo_instruction &&
                                        relative_base[15:12] != 4'hC) begin
                                        pc_q <= relative_target;
                                        pc_move_q <= PC_MOVE_JUMP;
                                        instruction_done <= 1'b1;
                                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                                    end else begin
                                        begin state_q <= ST_BRANCH_DUMMY; asel_q <= asel_of(ST_BRANCH_DUMMY); end
                                    end
                                end else begin
                                    instruction_done <= 1'b1;
                                    begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                                end
                            end

                            AM_ZPREL: begin state_q <= ST_BIT_BRANCH_READ; asel_q <= asel_of(ST_BIT_BRANCH_READ); end

                            default: begin
                                instruction_done <= 1'b1;
                                begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                            end
                        endcase
                    end

                    ST_ABS_HI: begin
                        // The last instruction byte is at the old PC. A
                        // same-page STA abs,X/abs,Y reads its target.
                        dummy_addr_q <= pc_q;
                        if (op_q == OP_STA && !abs_index_cross) begin
                            if (mode_q == AM_ABSX)
                                dummy_addr_q <= {data_in, lo_q} + {8'h00, x_q};
                            else if (mode_q == AM_ABSY)
                                dummy_addr_q <= {data_in, lo_q} + {8'h00, y_q};
                        end
                        hi_q <= data_in;
                        pc_q <= pc_q + 16'd1;
                        pc_move_q <= PC_MOVE_INC;

                        if (op_q == OP_JMP && mode_q == AM_ABS) begin
                            pc_q <= {data_in, lo_q};
                            pc_move_q <= PC_MOVE_JUMP;
                            instruction_done <= 1'b1;
                            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                        end else if (op_q == OP_JMP && mode_q == AM_ABSIND) begin
                            ea_q <= {data_in, lo_q};
                            begin state_q <= ST_JMP_IND_LO; asel_q <= asel_of(ST_JMP_IND_LO); end
                        end else if (op_q == OP_JMP && mode_q == AM_ABSXIND) begin
                            ea_q <= {data_in, lo_q} + {8'h00, x_q};
                            dummy_addr_q <= pc_q - 16'd1;   // new pc - 2
                            begin state_q <= ST_JMP_X_DUMMY; asel_q <= asel_of(ST_JMP_X_DUMMY); end
                        end else if (op_q == OP_NOP && mode_q == AM_ABS) begin
                            begin state_q <= ST_NOP_ABS_DUMMY; asel_q <= asel_of(ST_NOP_ABS_DUMMY); end
                        end else if (mode_q == AM_ABS) begin
                            ea_q <= {data_in, lo_q};
                            if (kind_q == KIND_WRITE)
                                begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                            else if (kind_q == KIND_RMW)
                                begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
                            else
                                begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                        end else begin
                            if (mode_q == AM_ABSX)
                                ea_q <= {data_in, lo_q} + {8'h00, x_q};
                            else
                                ea_q <= {data_in, lo_q} + {8'h00, y_q};

                            if (mode_q == AM_ABSX)
                                page_cross_q <= index_sum_x[8];
                            else
                                page_cross_q <= index_sum_y[8];

                            if (abs_index_dummy && !turbo_skip_abs_dummy) begin
                                begin state_q <= ST_INDEX_DUMMY; asel_q <= asel_of(ST_INDEX_DUMMY); end
                            end else if (kind_q == KIND_WRITE) begin
                                begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                            end else if (kind_q == KIND_RMW) begin
                                begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
                            end else begin
                                begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                            end
                        end
                    end

                    ST_ZP_INDEX: begin
                        if (mode_q == AM_ZPY)
                            ea_q <= {8'h00, operand_q + y_q};
                        else
                            ea_q <= {8'h00, operand_q + x_q};

                        if (kind_q == KIND_WRITE)
                            begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                        else if (kind_q == KIND_RMW)
                            begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
                        else
                            begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                    end

                    ST_INDX_DUMMY: begin
                        ptr_q <= operand_q + x_q;
                        begin state_q <= ST_PTR_LO; asel_q <= asel_of(ST_PTR_LO); end
                    end

                    ST_PTR_LO: begin
                        ptr_inc_q <= ptr_q + 8'd1;
                        lo_q <= data_in;
                        begin state_q <= ST_PTR_HI; asel_q <= asel_of(ST_PTR_HI); end
                    end

                    ST_PTR_HI: begin
                        dummy_addr_q <= pc_q - 16'd1;
                        hi_q <= data_in;
                        if (mode_q == AM_INDY) begin
                            ea_q <= {data_in, lo_q} + {8'h00, y_q};
                            page_cross_q <= index_sum_y[8];
                            if ((kind_q == KIND_WRITE || index_sum_y[8]) &&
                                !turbo_skip_indy_dummy)
                                begin state_q <= ST_INDEX_DUMMY; asel_q <= asel_of(ST_INDEX_DUMMY); end
                            else if (kind_q == KIND_WRITE)
                                begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                            else
                                begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                        end else begin
                            ea_q <= {data_in, lo_q};
                            if (kind_q == KIND_WRITE)
                                begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                            else
                                begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                        end
                    end

                    ST_INDEX_DUMMY: begin
                        if (kind_q == KIND_WRITE)
                            begin state_q <= ST_MEM_WRITE; asel_q <= asel_of(ST_MEM_WRITE); end
                        else if (kind_q == KIND_RMW)
                            begin state_q <= ST_RMW_READ; asel_q <= asel_of(ST_RMW_READ); end
                        else
                            begin state_q <= ST_MEM_READ; asel_q <= asel_of(ST_MEM_READ); end
                    end

                    ST_MEM_READ: begin
                        if ((op_q == OP_ADC || op_q == OP_SBC) && p_q[P_D]) begin
                            if (op_q == OP_ADC)
                                decimal_result_q <= adc_result(a_q, data_in, p_q);
                            else
                                decimal_result_q <= sbc_result(a_q, data_in, p_q);
                            decimal_so_pending_q <= 1'b0;
                            begin state_q <= ST_DECIMAL_EXTRA; asel_q <= asel_of(ST_DECIMAL_EXTRA); end
                        end else begin
                            apply_read_value(op_q, mode_q == AM_IMM, data_in);
                            instruction_done <= 1'b1;
                            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                        end
                    end

                    ST_DECIMAL_EXTRA: begin
                        a_q <= decimal_result_q[7:0];
                        p_q <= decimal_result_q[15:8];
                        if (decimal_so_pending_q || (so_last_q && !so_n))
                            p_q[P_V] <= 1'b1;
                        decimal_so_pending_q <= 1'b0;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_MEM_WRITE: begin
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_RMW_READ: begin
                        data_q <= data_in;
                        prepare_rmw(data_in);
                        begin state_q <= turbo_skip_rmw_dummy ? ST_RMW_WRITE : ST_RMW_MODIFY; asel_q <= asel_of(turbo_skip_rmw_dummy ? ST_RMW_WRITE : ST_RMW_MODIFY); end
                    end
                    ST_RMW_MODIFY: begin state_q <= ST_RMW_WRITE; asel_q <= asel_of(ST_RMW_WRITE); end
                    ST_RMW_WRITE: begin
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_NOP_ABS_DUMMY: begin
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_BRANCH_DUMMY: begin
                        if (page_cross_q)
                            begin state_q <= ST_BRANCH_CROSS; asel_q <= asel_of(ST_BRANCH_CROSS); end
                        else begin
                            pc_q <= target_q;
                            pc_move_q <= PC_MOVE_JUMP;
                            instruction_done <= 1'b1;
                            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                        end
                    end
                    ST_BRANCH_CROSS: begin
                        pc_q <= target_q;
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_BIT_BRANCH_READ: begin
                        data_q <= data_in;
                        begin state_q <= ST_BIT_BRANCH_REPEAT; asel_q <= asel_of(ST_BIT_BRANCH_REPEAT); end
                    end
                    ST_BIT_BRANCH_REPEAT: begin state_q <= ST_BIT_BRANCH_OFFSET; asel_q <= asel_of(ST_BIT_BRANCH_OFFSET); end
                    ST_BIT_BRANCH_OFFSET: begin
                        pc_q <= pc_q + 16'd1;
                        pc_move_q <= PC_MOVE_INC;
                        target_q <= relative_target;
                        page_cross_q <= relative_base[15:8] != relative_target[15:8];
                        if (((op_q == OP_BBR) && !data_q[ir_q[6:4]]) ||
                            ((op_q == OP_BBS) &&  data_q[ir_q[6:4]])) begin
                            begin state_q <= ST_BIT_BRANCH_DUMMY; asel_q <= asel_of(ST_BIT_BRANCH_DUMMY); end
                        end else begin
                            instruction_done <= 1'b1;
                            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                        end
                    end
                    ST_BIT_BRANCH_DUMMY: begin
                        if (page_cross_q)
                            begin state_q <= ST_BIT_BRANCH_CROSS; asel_q <= asel_of(ST_BIT_BRANCH_CROSS); end
                        else begin
                            pc_q <= target_q;
                            pc_move_q <= PC_MOVE_JUMP;
                            instruction_done <= 1'b1;
                            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                        end
                    end
                    ST_BIT_BRANCH_CROSS: begin
                        pc_q <= target_q;
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_PUSH_DUMMY: begin state_q <= ST_PUSH_WRITE; asel_q <= asel_of(ST_PUSH_WRITE); end
                    ST_PUSH_WRITE: begin
                        s_q <= s_q - 8'd1;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_PULL_DUMMY_PC: begin
                        if (turbo_instruction) begin
                            s_q <= s_q + 8'd1;
                            begin state_q <= ST_PULL_READ; asel_q <= asel_of(ST_PULL_READ); end
                        end else begin state_q <= ST_PULL_DUMMY_STACK; asel_q <= asel_of(ST_PULL_DUMMY_STACK); end
                    end
                    ST_PULL_DUMMY_STACK: begin
                        s_q <= s_q + 8'd1;
                        begin state_q <= ST_PULL_READ; asel_q <= asel_of(ST_PULL_READ); end
                    end
                    ST_PULL_READ: begin
                        case (op_q)
                            OP_PLP: p_q <= normalize_p(data_in) & 8'hEF;
                            OP_PLA: begin a_q <= data_in; p_q <= with_nz(p_q, data_in); end
                            OP_PLX: begin x_q <= data_in; p_q <= with_nz(p_q, data_in); end
                            OP_PLY: begin y_q <= data_in; p_q <= with_nz(p_q, data_in); end
                            default: begin end
                        endcase
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_JSR_LOW: begin
                        lo_q <= data_in;
                        pc_q <= pc_q + 16'd1;
                        pc_move_q <= PC_MOVE_INC;
                        // Keep the operand-high read after both writes: a JSR
                        // executing in stack memory can overwrite that byte.
                        begin state_q <= turbo_instruction ? ST_JSR_PUSH_HI : ST_JSR_STACK_DUMMY; asel_q <= asel_of(turbo_instruction ? ST_JSR_PUSH_HI : ST_JSR_STACK_DUMMY); end
                    end
                    ST_JSR_STACK_DUMMY: begin state_q <= ST_JSR_PUSH_HI; asel_q <= asel_of(ST_JSR_PUSH_HI); end
                    ST_JSR_PUSH_HI: begin s_q <= s_q - 8'd1; begin state_q <= ST_JSR_PUSH_LO; asel_q <= asel_of(ST_JSR_PUSH_LO); end end
                    ST_JSR_PUSH_LO: begin s_q <= s_q - 8'd1; begin state_q <= ST_JSR_HIGH; asel_q <= asel_of(ST_JSR_HIGH); end end
                    ST_JSR_HIGH: begin
                        pc_q <= {data_in, lo_q};
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_RTS_DUMMY_PC: begin
                        if (turbo_instruction) begin
                            s_q <= s_q + 8'd1;
                            begin state_q <= ST_RTS_PULL_LO; asel_q <= asel_of(ST_RTS_PULL_LO); end
                        end else begin state_q <= ST_RTS_DUMMY_STACK; asel_q <= asel_of(ST_RTS_DUMMY_STACK); end
                    end
                    ST_RTS_DUMMY_STACK: begin s_q <= s_q + 8'd1; begin state_q <= ST_RTS_PULL_LO; asel_q <= asel_of(ST_RTS_PULL_LO); end end
                    ST_RTS_PULL_LO: begin lo_q <= data_in; s_q <= s_q + 8'd1; begin state_q <= ST_RTS_PULL_HI; asel_q <= asel_of(ST_RTS_PULL_HI); end end
                    ST_RTS_PULL_HI: begin
                        if (turbo_skip_rts_final) begin
                            pc_q <= {data_in, lo_q} + 16'd1;
                            pc_move_q <= PC_MOVE_JUMP;
                            instruction_done <= 1'b1;
                            begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                        end else begin
                            pc_q <= {data_in, lo_q};
                            pc_move_q <= PC_MOVE_JUMP;
                            begin state_q <= ST_RTS_FINAL; asel_q <= asel_of(ST_RTS_FINAL); end
                        end
                    end
                    ST_RTS_FINAL: begin
                        pc_q <= pc_q + 16'd1;
                        pc_move_q <= PC_MOVE_INC;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_RTI_DUMMY_PC: begin
                        if (turbo_instruction) begin
                            s_q <= s_q + 8'd1;
                            begin state_q <= ST_RTI_PULL_P; asel_q <= asel_of(ST_RTI_PULL_P); end
                        end else begin state_q <= ST_RTI_DUMMY_STACK; asel_q <= asel_of(ST_RTI_DUMMY_STACK); end
                    end
                    ST_RTI_DUMMY_STACK: begin s_q <= s_q + 8'd1; begin state_q <= ST_RTI_PULL_P; asel_q <= asel_of(ST_RTI_PULL_P); end end
                    ST_RTI_PULL_P: begin p_q <= normalize_p(data_in) & 8'hEF; s_q <= s_q + 8'd1; begin state_q <= ST_RTI_PULL_LO; asel_q <= asel_of(ST_RTI_PULL_LO); end end
                    ST_RTI_PULL_LO: begin lo_q <= data_in; s_q <= s_q + 8'd1; begin state_q <= ST_RTI_PULL_HI; asel_q <= asel_of(ST_RTI_PULL_HI); end end
                    ST_RTI_PULL_HI: begin
                        pc_q <= {data_in, lo_q};
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_BRK_SIGNATURE: begin
                        pc_q <= pc_q + 16'd1;
                        pc_move_q <= PC_MOVE_INC;
                        op_q <= OP_BRK;
                        begin state_q <= ST_INT_PUSH_HI; asel_q <= asel_of(ST_INT_PUSH_HI); end
                    end
                    ST_INT_DUMMY: begin state_q <= ST_INT_PUSH_HI; asel_q <= asel_of(ST_INT_PUSH_HI); end
                    ST_INT_PUSH_HI: begin s_q <= s_q - 8'd1; begin state_q <= ST_INT_PUSH_LO; asel_q <= asel_of(ST_INT_PUSH_LO); end end
                    ST_INT_PUSH_LO: begin s_q <= s_q - 8'd1; begin state_q <= ST_INT_PUSH_P; asel_q <= asel_of(ST_INT_PUSH_P); end end
                    ST_INT_PUSH_P: begin
                        s_q <= s_q - 8'd1;
                        p_q[P_I] <= 1'b1;
                        p_q[P_D] <= 1'b0;
                        begin state_q <= ST_INT_VECTOR_LO; asel_q <= asel_of(ST_INT_VECTOR_LO); end
                    end
                    ST_INT_VECTOR_LO: begin lo_q <= data_in; begin state_q <= ST_INT_VECTOR_HI; asel_q <= asel_of(ST_INT_VECTOR_HI); end end
                    ST_INT_VECTOR_HI: begin
                        pc_q <= {data_in, lo_q};
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_JMP_IND_LO: begin
                        lo_q <= data_in;
                        ea_inc_q <= ea_q + 16'd1;
                        ea_incw_q <= {ea_q[15:8], ea_q[7:0] + 8'd1};
                        begin state_q <= ST_JMP_IND_HI; asel_q <= asel_of(ST_JMP_IND_HI); end
                    end
                    ST_JMP_IND_HI: begin hi_q <= data_in; begin state_q <= ST_JMP_IND_LAST; asel_q <= asel_of(ST_JMP_IND_LAST); end end
                    ST_JMP_IND_LAST: begin
                        pc_q <= {data_in, lo_q};
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_JMP_X_DUMMY: begin
                        ea_inc_q <= ea_q + 16'd1;
                        begin state_q <= ST_JMP_X_LO; asel_q <= asel_of(ST_JMP_X_LO); end
                    end
                    ST_JMP_X_LO: begin lo_q <= data_in; begin state_q <= ST_JMP_X_HI; asel_q <= asel_of(ST_JMP_X_HI); end end
                    ST_JMP_X_HI: begin
                        pc_q <= {data_in, lo_q};
                        pc_move_q <= PC_MOVE_JUMP;
                        instruction_done <= 1'b1;
                        begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                    end

                    ST_WAI_DUMMY: begin state_q <= ST_WAIT; asel_q <= asel_of(ST_WAIT); end
                    ST_WAIT: begin
                        if (nmi_pending_q || nmi_edge || !irq_n) begin
                            if (nmi_pending_q || nmi_edge || !p_q[P_I]) begin
                                vector_q <= (nmi_pending_q || nmi_edge)
                                          ? 16'hFFFA : 16'hFFFE;
                                nmi_pending_q <= 1'b0;
                                begin state_q <= ST_INT_DUMMY; asel_q <= asel_of(ST_INT_DUMMY); end
                            end else begin
                                begin state_q <= ST_FETCH; asel_q <= asel_of(ST_FETCH); end
                            end
                        end
                    end

                    ST_STP_DUMMY: begin state_q <= ST_STOP; asel_q <= asel_of(ST_STOP); end
                    ST_STOP: begin state_q <= ST_STOP; asel_q <= asel_of(ST_STOP); end

                    default: begin state_q <= ST_RESET_0; asel_q <= asel_of(ST_RESET_0); end
                endcase
            end
        end
    end
endmodule
