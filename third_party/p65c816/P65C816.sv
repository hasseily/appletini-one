//============================================================================
//  65C816 CPU core
//
//  SystemVerilog conversion of the VHDL 65C816 core written by srg320 for
//  SNES_MiSTer (https://github.com/MiSTer-devel/SNES_MiSTer), with
//  modifications for the Apple IIgs. See README.md in this directory.
//
//  Copyright (c) srg320 -- original VHDL implementation
//  Copyright (c) 2026 Alan Steremberg -- Verilog conversion and IIgs changes
//
//  This program is free software; you can redistribute it and/or modify it
//  under the terms of the GNU General Public License as published by the Free
//  Software Foundation; either version 3 of the License, or (at your option)
//  any later version.
//
//  This program is distributed in the hope that it will be useful, but WITHOUT
//  ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
//  more details.
//
//  You should have received a copy of the GNU General Public License along
//  with this program. If not, see <https://www.gnu.org/licenses/>.
//============================================================================
import P65C816_pkg::*;

// Multitini port, 2026-10-14: reproduced by scripts/port_apple_iigs_core.py.
// Independent SingleStep and directed tests qualify WAI IRQ polarity,
// instruction-final emulation stack page and same-cycle index-width changes.
module P65C816 #(parameter SPLIT_READ=0, STAGE_ADDRESS=0)
  (
   input         CLK/*verilator public_flat*/,
   input         RST_N,
   input         CE,

   input         RDY_IN,
   input         NMI_N,
   input         IRQ_N/*verilator public_flat*/,
   input         ABORT_N,
   input [7:0]   D_IN/*verilator public_flat*/,
   output [7:0]  D_OUT/*verilator public_flat*/,
   output [23:0] A_OUT/*verilator public_flat*/,
   output logic  WE/*verilator public_flat*/,
   output logic  RDY_OUT,
   output logic  VPA/*verilator public_flat*/,
   output logic  VDA/*verilator public_flat*/,
   output logic  MLB/*verilator public_flat*/,
   output logic  VPB/*verilator public_flat*/,
   input [7:0] DIN_L0=0, DIN_OTHER=0,
   input DIN_USE_L0=0,
   // The byte after the opcode, one per lane, with its valid bit. When the
   // selected lane has it, an eligible opcode fetch also takes its low
   // address byte and skips that cycle. Needs SPLIT_READ.
   input [7:0] OPND_L0=0, OPND_OTHER=0,
   input OPND_VALID_L0=0, OPND_VALID_OTHER=0,
   output FOLD_ADDRESS,
   output ADDRESS_READY,
   output logic  I_FLAG, // P[2] (interrupt disable)
   output [15:0] DEBUG_PC,
   output [7:0]  PROGRAM_BANK,
   output        PROGRAM_ADDRESS,
   output        PROGRAM_SEQUENTIAL,
   output        BUS_ACTIVE
   );

  logic [15:0]   a_store/*verilator public_flat*/;
  logic [15:0]   x_store/*verilator public_flat*/;
  logic [15:0]   y_store/*verilator public_flat*/;
  logic [15:0]   D/*verilator public_flat*/;
  logic [15:0]   SP/*verilator public_flat*/;
  logic [15:0]   T/*verilator public_flat*/;
  logic [7:0]    PBR/*verilator public_flat*/;
  logic [7:0]    DBR/*verilator public_flat*/;
  logic [8:0]    p_store/*verilator public_flat*/;
  logic [15:0]   PC/*verilator public_flat*/;

  logic [7:0]    DR;
  logic          EF;
  logic          XF;
  logic          MF;
  logic          oldXF;
  logic [15:0]   SB;
  logic [15:0]   DB;
  logic          EN/*verilator public_flat*/;
  MCode_r          MC;
  logic [7:0]    IR/*verilator public_flat*/;
  logic [7:0]    NextIR;
  logic [3:0]    STATE;
  logic [3:0]    NextState;
  logic          LAST_CYCLE;
  logic          GotInterrupt;
  logic          IsResetInterrupt;
  logic          IsNMIInterrupt;
  logic          IsIRQInterrupt;
  logic          IsABORTInterrupt;
  logic          IsBRKInterrupt;
  logic          IsCOPInterrupt;
  logic          JumpTaken;
  logic          JumpNoOverflow;
  logic          IsBranchCycle1;
  logic          w16;
  logic          DLNoZero;
  logic          WAIExec;
  logic          STPExec;
  logic          NMI_SYNC;
  logic          NMI_ACTIVE;
  logic          IRQ_ACTIVE;
  logic          OLD_NMI_N;
  logic          OLD_NMI2_N;
  logic [23:0]   ADDR_BUS;
  logic          EmuSPWrap; // deprecated heuristic (kept if needed)
  logic          EmuStackSeqActive;
  logic          EmuSPZeroAtStart;
  logic          EmuSPFFAtStart;
  // PLD-specific tracking (emulation mode): latch SP low at first stack read
  // PER/PEI (emulation) 16-bit stack push sequence tracking on 4'b0101 bus
  logic          PERPEI_SeqActive;
  logic          PERPEI_FirstDone;
  // JSR long (22) emulation: track start of two PC-byte pushes and whether it started at SP low FF
  logic          JSRL_SeqActive;
  logic          JSRL_WrapFF;
  // RTL (6B) emulation: track first stack read base to compute subsequent bytes
  logic          RTL_SeqActive;
  logic  [15:0]  RTL_BaseAddr;
  logic  [1:0]   RTL_Offset;
  logic          RTL_WrapFF;
  logic  [3:0]   RTL_PageCarry;
  // Snapshot of SP for write address decisions within a cycle
  logic [15:0]   SPW;

  logic [15:0]   AluR;
  logic [15:0]   AluIntR;
  logic          CO;
  logic          VO;
  logic          SO;
  logic          ZO;

  logic [16:0]   AA;
  logic [7:0]    AB;
  logic          AALCarry;
  logic [15:0]   DX;

  logic          DBG_DAT_WRr;
  logic [23:0]   DBG_BRK_ADDR;
  logic [7:0]    DBG_CTRL;
  logic          DBG_RUN_LAST;
  logic [15:0]   DBG_NEXT_PC;
  logic [23:0]   JSR_RET_ADDR;
  logic          JSR_FOUND;

  assign EN = RDY_IN & CE & (~WAIExec) & (~STPExec);

  assign IsBranchCycle1 = (IR[4:0] == 5'b10000 & STATE == 4'b0001) ? 1'b1 :
                          1'b0;


// Debug prints removed


   always_comb begin
      case (IR[7:5])
         3'b000 :
            JumpTaken = (~p_store[7]);
         3'b001 :
            JumpTaken = p_store[7];
         3'b010 :
            JumpTaken = (~p_store[6]);
         3'b011 :
            JumpTaken = p_store[6];
         3'b100 :
            JumpTaken = (~p_store[0]);
         3'b101 :
            JumpTaken = p_store[0];
         3'b110 :
            JumpTaken = (~p_store[1]);
         3'b111 :
            JumpTaken = p_store[1];
         default :
            JumpTaken = 1'b0;
      endcase
   end
   assign DLNoZero = (D[7:0] == 8'h00) ? 1'b0 :
                     1'b1;

   // Each lane decides from its own opcode. The lane select comes last.
   wire d_low_zero = D[7:0] == 8'h00;
   wire fold_l0 = SPLIT_READ && OPND_VALID_L0 &&
       (folds_address_byte(DIN_L0) || (folds_direct_page(DIN_L0) && d_low_zero));
   wire fold_other = SPLIT_READ && OPND_VALID_OTHER &&
       (folds_address_byte(DIN_OTHER) || (folds_direct_page(DIN_OTHER) && d_low_zero));
   wire fold_fetch = STATE == 4'b0000 && !GotInterrupt;
   wire fold_address = fold_fetch && (DIN_USE_L0 ? fold_l0 : fold_other);
   wire fold_direct = DIN_USE_L0 ? folds_direct_page(DIN_L0) : folds_direct_page(DIN_OTHER);
   wire fold_dbr = DIN_USE_L0 ? starts_in_dbr(DIN_L0) : starts_in_dbr(DIN_OTHER);
   wire [7:0] fold_operand = DIN_USE_L0 ? OPND_L0 : OPND_OTHER;
   assign FOLD_ADDRESS = fold_address;

   assign NextIR = ((STATE != 4'b0000)) ? IR :
                   (GotInterrupt == 1'b1) ? 8'h00 :
                   D_IN;


   always_comb begin
      case (MC.STATE_CTRL)
         3'b000 :
            NextState = STATE + 4'd1;
         3'b001 :
            if (AALCarry == 1'b0 & (XF == 1'b1 | EF == 1'b1))
               NextState = STATE + 4'd2;
            else
               NextState = STATE + 4'd1;
         3'b010 :
            if (IsBranchCycle1 == 1'b1 & JumpTaken == 1'b1)
               NextState = 4'b0010;
            else
               NextState = 4'b0000;
         3'b011 :
            if (JumpNoOverflow == 1'b1 | EF == 1'b0)
               NextState = 4'b0000;
            else
               NextState = STATE + 4'd1;
         3'b100 :
            if ((MC.LOAD_AXY[1] == 1'b0 & MF == 1'b0 & EF == 1'b0) | (MC.LOAD_AXY[1] == 1'b1 & XF == 1'b0 & EF == 1'b0))
               NextState = STATE + 4'd1;
            else
               NextState = 4'b0000;
         3'b101 :
            if (DLNoZero == 1'b1)
               NextState = STATE + 4'd1;
            else
               NextState = STATE + 4'd2;
         3'b110 :
            if ((MC.LOAD_AXY[1] == 1'b0 & MF == 1'b0 & EF == 1'b0) | (MC.LOAD_AXY[1] == 1'b1 & XF == 1'b0 & EF == 1'b0))
               NextState = STATE + 4'd1;
            else
               NextState = STATE + 4'd2;
         3'b111 :
            if (EF == 1'b0)
               NextState = STATE + 4'd1;
            else
               NextState = STATE + 4'd2;
         default :
            ;
      endcase
      // A folded absolute fetch skips state one. A folded direct fetch also
      // skips state two, as its own microcode does when D has a zero low byte.
      if (fold_address)
         NextState = fold_direct ? 4'd3 : 4'd2;
   end

   assign LAST_CYCLE = (NextState == 4'b0000) ? 1'b1 :
                       1'b0;


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         STATE <= {4{1'b0}};
         IR <= {8{1'b0}};
`ifdef DEBUG_VERBOSE
         $display("CPU_RESET: RST_N asserted (low), STATE<=0, IR<=0");
`endif
      end
      else
      begin
`ifdef DEBUG_RESET
         // Debug reset vector fetch
         if (IsResetInterrupt && MC.ADDR_BUS == 4'b1111) begin
            $display("CPU_RESET_VECTOR: IsResetInterrupt=%d ADDR_BUS=%06x D_IN=%02x STATE=%d EN=%d",
                     IsResetInterrupt, ADDR_BUS, D_IN, STATE, EN);
         end
         // Debug when reset interrupt clears
         if (GotInterrupt && LAST_CYCLE && EN) begin
            $display("CPU_RESET_COMPLETE: GotInterrupt clearing, PC will be %04x (DR=%02x D_IN=%02x)",
                     {D_IN, DR}, DR, D_IN);
         end
`endif
         if (IR == 8'h28 && STATE == 3) begin
            //$display("CYCLE_START: EN=%d STATE=%d NextState=%d PC=%02x:%04x ADDR_BUS=%06x D_IN=%02x", EN, STATE, NextState, PBR, {PC[15:8], PC[7:0]}, ADDR_BUS, D_IN);
         end

         if (EN == 1'b1)
         begin
            if (IR == 8'h28 && STATE == 3) begin
              // $display("STATE_UPDATE: EN=1, assigning STATE<=%d (currently %d)", NextState, STATE);
            end
            IR <= NextIR;
            STATE <= NextState;

            // Debug: Track every instruction completion with P[2] value (after this cycle completes)
            if (LAST_CYCLE && EN) begin
               //if (MC.LOAD_P == 3'b011)
                  //$display("INSTR_COMPLETE: %02x:%04x IR=%02x P[2]=%d (PLP will load %d from stack=%02x)", PBR, PC, IR, P[2], D_IN[2], D_IN);
               //else
                  //$display("INSTR_COMPLETE: %02x:%04x IR=%02x P[2]=%d", PBR, PC, IR, P[2]);
            end

            // Debug: Track MVN instruction state transitions
            if (IR == 8'h54 && STATE != NextState) begin
               //$display("MVN_STATE: %02x:%04x STATE %d -> %d (A=%04x P[2]=%d)", PBR, PC, STATE, NextState, A, P[2]);
            end

`ifdef DEBUG_VERBOSE
            // Debug: Track P[2] for every MVN instruction cycle
            if (IR == 8'h54) begin
               $display("MVN_P2_TRACK: %02x:%04x STATE=%d p_store[2]=%d IRQ_ACTIVE=%d LAST_CYCLE=%d",
                        PBR, PC, STATE, p_store[2], IRQ_ACTIVE, LAST_CYCLE);
            end
`endif
         end
      end


   wire [9:0] low_mode;
   wire [3:0] bank_mode;
   assign PROGRAM_BANK = PBR;
   assign PROGRAM_ADDRESS = low_mode[0] && bank_mode[0];
   // Keep the current word for a taken branch. The PC briefly holds
   // the fall-through address while the branch adds its displacement.
   assign PROGRAM_SEQUENTIAL = MC.LOAD_PC == 3'b001 && !GotInterrupt &&
                               !(IsBranchCycle1 && JumpTaken);
   wire ok_next, ok_same, ok_stack, ok_native, ahead, again;
   // Non-fetch microcode advances by one, skips one or returns to
   // fetch. Keep the page carry off the microcode address lines.
   wire step_two = (MC.STATE_CTRL == 3'b001 && !AALCarry && (XF || EF)) ||
                   (MC.STATE_CTRL == 3'b101 && !DLNoZero) ||
                   (MC.STATE_CTRL == 3'b110 && (EF || (MC.LOAD_AXY[1] ? XF : MF))) ||
                   (MC.STATE_CTRL == 3'b111 && EF);
`ifndef SYNTHESIS
   always @(negedge CLK)
      if (RST_N && EN && STATE != 0 && NextState != 0 &&
          NextState !== STATE + (step_two ? 4'd2 : 4'd1))
         $fatal(1, "Wrong microcode step at IR=%h STATE=%d", IR, STATE);
`endif
   mcode #(.FETCH_LANES(SPLIT_READ), .PARALLEL_STEP(STAGE_ADDRESS && SPLIT_READ)) MCode(
       .CURRENT_INDEX(STATE[2:0]), .STEP_TWO(step_two), .FETCH(STATE==0),.FORCE_BRK(GotInterrupt),.FOLD_L0(fold_l0),.FOLD_OTHER(fold_other),.USE_L0(DIN_USE_L0),.OP_L0(DIN_L0),.OP_OTHER(DIN_OTHER),.BANK_MODE(bank_mode),.LOW_MODE(low_mode),.OK_NEXT(ok_next),.OK_SAME(ok_same),.OK_STACK(ok_stack),.OK_NATIVE(ok_native),.AHEAD(ahead),.AGAIN(again),.CLK(CLK), .RST_N(RST_N), .EN(EN), .IR(SPLIT_READ ? IR : NextIR), .STATE(NextState), .M(MC));


   AddrGen AddrGen(.CLK(CLK), .RST_N(RST_N), .EN(EN), .LOAD_PC(MC.LOAD_PC), .PCDec(CO), .GotInterrupt(GotInterrupt), .ADDR_CTRL(MC.ADDR_CTRL), .IND_CTRL(MC.IND_CTRL), .D_IN(D_IN), .X(x_store), .Y(y_store), .D(D), .S(SP), .T(T), .DR(DR), .DBR(DBR), .e6502(EF), .fold_address(fold_address), .fold_dbr(fold_dbr), .fold_direct(fold_direct), .operand_low(fold_operand), .PC(PC), .AA(AA), .AB(AB), .DX(DX), .AALCarry(AALCarry), .JumpNoOfl(JumpNoOverflow));

   assign w16 = (MC.ALU_CTRL.w16 == 1'b1) ? 1'b1 :
                (IR == 8'hEB | IR == 8'hAB) ? 1'b0 :
                ((IR == 8'h44 | IR == 8'h54) & STATE == 4'b0101) ? 1'b1 :
                ((MC.LOAD_AXY[1] == 1'b0) & MF == 1'b0 & EF == 1'b0) ? 1'b1 :
                ((MC.LOAD_AXY[1] == 1'b1) & XF == 1'b0 & EF == 1'b0) ? 1'b1 :
                1'b0;

   assign SB = (MC.BUS_CTRL[5:3] == 3'b000) ? a_store :
               (MC.BUS_CTRL[5:3] == 3'b001) ? x_store :
               (MC.BUS_CTRL[5:3] == 3'b010) ? y_store :
               (MC.BUS_CTRL[5:3] == 3'b011) ? D :
               (MC.BUS_CTRL[5:3] == 3'b100) ? T :
               (MC.BUS_CTRL[5:3] == 3'b101) ? (EF ? {8'h01, SP[7:0]} : SP) :
               (MC.BUS_CTRL[5:3] == 3'b110) ? {8'h00, PBR} :
               (MC.BUS_CTRL[5:3] == 3'b111) ? {8'h00, DBR} :
               16'h0000;

   assign DB = (MC.BUS_CTRL[2:0] == 3'b000) ? {8'h00, D_IN} :
               (MC.BUS_CTRL[2:0] == 3'b001) ? {D_IN, DR} :
               (MC.BUS_CTRL[2:0] == 3'b010) ? SB :
               (MC.BUS_CTRL[2:0] == 3'b011) ? D :
               (MC.BUS_CTRL[2:0] == 3'b100) ? T :
               (MC.BUS_CTRL[2:0] == 3'b101) ? 16'h0001 :
               16'h0000;


   // Immediate ALU destinations use only internal registers or constant one.
   wire [15:0] internal_r = MC.BUS_CTRL[2:0]==2 ? SB :
       MC.BUS_CTRL[2:0]==3 ? D : MC.BUS_CTRL[2:0]==4 ? T :
       MC.BUS_CTRL[2:0]==5 ? 16'd1 : 16'd0;
   ALU #(.CPU_CONTROL_TABLE(1), .FETCH_WRITEBACK(SPLIT_READ)) ALU(.CTRL(MC.ALU_CTRL),.L(SB),
       .R(SPLIT_READ ? internal_r : DB),.w16(w16),.BCD(p_store[3]),.CI(p_store[0]),
       .VI(p_store[6]),.SI(p_store[7]),.CO(CO),.VO(VO),.SO(SO),.ZO(ZO),.RES(AluR),.IntR(AluIntR));
   wire memory_arith = SPLIT_READ && MC.LOAD_P==1 &&
       (MC.BUS_CTRL[2:1]==0) && MC.LOAD_AXY!=0;
   logic writeback;
   logic [2:0] wb_dest, wb_op;
   logic wb_bit;
   logic wb_wide, wb_add, wb_decimal, wb_carry, wb_hi, wb_hit;
   logic [15:0] wb_l;
   logic [7:0] wb_dr, wb_l0, wb_other;
   always @(posedge CLK or negedge RST_N)
      if (!RST_N) writeback<=0;
      else if (EN) writeback<=memory_arith && LAST_CYCLE;
   // Every arithmetic memory instruction that updates A/P retires directly
   // into the opcode-fetch microinstruction. Capture operands on that edge.
   always @(posedge CLK)
      if (EN && memory_arith && LAST_CYCLE) begin
         wb_dest<=MC.LOAD_AXY;
         wb_op<=MC.ALU_CTRL.secOp;
         wb_bit<=MC.ALU_CTRL.secOp==1 && MC.ALU_CTRL.fc;
         wb_wide<=w16;
         wb_add<=!MC.ALU_CTRL.secOp[2];
         wb_decimal<=p_store[3] && MC.ALU_CTRL.secOp[0];
         wb_carry<=p_store[0] || !MC.ALU_CTRL.secOp[0];
         wb_hi<=MC.BUS_CTRL[0];
         wb_l<=SB;
         wb_dr<=DR;
         wb_l0<=DIN_L0;
         wb_other<=DIN_OTHER;
         wb_hit<=DIN_USE_L0;
      end
   wire [7:0] wb_byte=wb_hit ? wb_l0 : wb_other;
   wire [15:0] wb_r=wb_hi ? {wb_byte,wb_dr} : {8'd0,wb_byte};
   logic [15:0] wb_sum;
   wire [15:0] wb_arith;
   wire wb_c,wb_v,wb_z;
   AddSubBCD writeback_alu(.A(wb_l),.B(wb_r),.CI(wb_carry),.ADD(wb_add),
       .BCD(wb_decimal),.w16(wb_wide),.S(wb_arith),.CO(wb_c),.VO(wb_v),.ZO(wb_z));
   always_comb case(wb_op)
      3'b000: wb_sum=wb_l | wb_r;
      3'b001: wb_sum=wb_l & wb_r;
      3'b010: wb_sum=wb_l ^ wb_r;
      3'b100: wb_sum=wb_r;
      default: wb_sum=wb_arith;
   endcase
   wire wb_arithmetic=wb_op==3 || wb_op==6 || wb_op==7;
   wire wb_negative=wb_bit ? (wb_wide ? wb_r[15] : wb_r[7]) : (wb_wide ? wb_sum[15] : wb_sum[7]);
   wire wb_overflow=wb_bit ? (wb_wide ? wb_r[14] : wb_r[6]) :
       ((wb_op==3 || wb_op==7) ? wb_v : p_store[6]);
   wire wb_zero=wb_arithmetic ? wb_z : ((wb_sum[7:0]==0) && (!wb_wide || wb_sum[15:8]==0));
   wire [15:0] A /*verilator public_flat*/ = writeback && wb_dest==5 ?
       (wb_wide ? wb_sum : {a_store[15:8],wb_sum[7:0]}) : a_store;
   wire [15:0] X /*verilator public_flat*/ = writeback && wb_dest==6 ?
       (wb_wide ? wb_sum : {8'd0,wb_sum[7:0]}) : x_store;
   wire [15:0] Y /*verilator public_flat*/ = writeback && wb_dest==7 ?
       (wb_wide ? wb_sum : {8'd0,wb_sum[7:0]}) : y_store;
   wire [8:0] P /*verilator public_flat*/ = writeback ?
       {p_store[8],wb_negative,wb_overflow,p_store[5:2],wb_zero,
       wb_arithmetic ? wb_c : p_store[0]} : p_store;
`ifdef VERILATOR
   always @(negedge CLK)
       if (RST_N && writeback && STATE!=0) $fatal(1,"arithmetic writeback outside opcode fetch");
`endif
   assign MF = p_store[5];
   assign XF = p_store[4];
   assign EF = p_store[8];


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         a_store <= {16{1'b0}};
         x_store <= {16{1'b0}};
         y_store <= {16{1'b0}};
         SP <= 16'h0100;
         oldXF <= 1'b1;
      end
      else
      begin
         // XCE: Force SP high=$01, X/Y high=0 when involving emulation mode.
         // P[0]=carry, P[8]=emulation BEFORE the swap. After XCE: new_E=old_C, new_C=old_E.
         // Force when: entering emulation (P[0]=1), OR leaving emulation (P[8]=1, SP was
         // constrained to 0x01xx). Only skip when both=0 (native with C=0, stays native).
         if (IR == 8'hFB & (p_store[0] == 1'b1 | p_store[8] == 1'b1) & MC.LOAD_P == 3'b101)
         begin
            x_store[15:8] <= 8'h00;
            y_store[15:8] <= 8'h00;
            SP[15:8] <= 8'h01;
            oldXF <= 1'b1;
         end
         else if (EN == 1'b1)
         begin
            if (writeback && wb_dest==5) a_store <= A;
            if (writeback && wb_dest==6) x_store <= X;
            if (writeback && wb_dest==7) y_store <= Y;
            if (MC.LOAD_AXY == 3'b110 && !memory_arith)
            begin
               if (MC.BYTE_SEL[1] == 1'b1 & XF == 1'b0 & EF == 1'b0)
               begin
                  x_store[15:8] <= AluR[15:8];
                  x_store[7:0] <= AluR[7:0];
               end
               else if (MC.BYTE_SEL[0] == 1'b1 & (XF == 1'b1 | EF == 1'b1))
               begin
                  x_store[7:0] <= AluR[7:0];
                  x_store[15:8] <= 8'h00;
               end
            end
            if (MC.LOAD_AXY == 3'b101 && !memory_arith)
            begin
               if (IR == 8'hEB)
               begin
                  a_store[15:8] <= a_store[7:0];
                  a_store[7:0] <= a_store[15:8];
               end
               else if ((MC.BYTE_SEL[1] == 1'b1 & MF == 1'b0 & EF == 1'b0) | (MC.BYTE_SEL[1] == 1'b1 & w16 == 1'b1))
               begin
                  a_store[15:8] <= AluR[15:8];
                  a_store[7:0] <= AluR[7:0];
               end
               else if (MC.BYTE_SEL[0] == 1'b1 & (MF == 1'b1 | EF == 1'b1))
                  a_store[7:0] <= AluR[7:0];
            end
            if (MC.LOAD_AXY == 3'b111 && !memory_arith)
            begin
               if (MC.BYTE_SEL[1] == 1'b1 & XF == 1'b0 & EF == 1'b0)
               begin
                  y_store[15:8] <= AluR[15:8];
                  y_store[7:0] <= AluR[7:0];
               end
               else if (MC.BYTE_SEL[0] == 1'b1 & (XF == 1'b1 | EF == 1'b1))
               begin
                  y_store[7:0] <= AluR[7:0];
                  y_store[15:8] <= 8'h00;
               end
            end

            oldXF <= XF;
            if (EF == 1'b0 && ((XF && !oldXF) ||
                (MC.LOAD_P == 3'b011 && D_IN[4]) ||
                (MC.LOAD_P == 3'b110 && IR[5] && DR[4])))
            begin
               x_store[15:8] <= 8'h00;
               y_store[15:8] <= 8'h00;
            end

            case (MC.LOAD_SP)
               3'b000 :
                  ;
               3'b001 :
                  if (EF == 1'b0)
                     SP <= (SP + 16'd1);
                  else
                     // Emulation: maintain full 16-bit SP for arithmetic
                     SP <= (SP + 16'd1);
               3'b010 :
                  if (MC.BYTE_SEL[1] == 1'b0 & w16 == 1'b1)
                  begin
                     if (EF == 1'b0)
                        SP <= (SP + 16'd1);
                     else
                        SP <= ({8'h01, SP[7:0]} + 16'd1);
                  end
               3'b011 :
                  if (EF == 1'b0)
                     SP <= (SP - 16'd1);
                  else
                     SP <= (SP - 16'd1);
               3'b100 :
                  if (EF == 1'b0)
                     SP <= a_store;
                  else begin
                     SP[15:8] <= 8'h01;
                     SP <= {8'h01, a_store[7:0]};
                  end
               3'b101 :
                  if (EF == 1'b0)
                     SP <= x_store;
                  else begin
                     SP[15:8] <= 8'h01;
                     SP <= {8'h01, x_store[7:0]};
                  end
               3'b110 :
                  if (EF == 1'b0)
                     SP <= (SP + 16'd1);
                  else
                     SP <= (SP + 16'd1);
               3'b111 :
                  if (EF == 1'b0)
                     SP <= (SP - 16'd1);
                  else
                     SP <= (SP - 16'd1);
               default :
                  ;
            endcase
            // Preserve full intermediate stack arithmetic for long pushes/pulls,
            // but architectural S is always page $01 when E=1.
            if (EF && LAST_CYCLE) SP[15:8] <= 8'h01;
         end
      end


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
         p_store <= 9'b100110100;
      else
      begin
         if (EN == 1'b1)
            case (MC.LOAD_P)
               3'b000 :
                  p_store <= P;
               3'b001 :
                  begin
                     if (IR == 8'hAB)  // PLB - Set N and Z based on D_IN
                     begin
                        p_store[7] <= D_IN[7];  // N flag
                        p_store[1] <= (D_IN == 8'h00);  // Z flag
                     end
                     else if (IR == 8'h2B)  // PLD - Set N and Z based on 16-bit value from stack
                     begin
                        p_store[7] <= D_IN[7];  // N flag from high byte
                        p_store[1] <= ({D_IN, DR} == 16'h0000);  // Z flag
                     end
                     else if (IR == 8'hBA)  // TSX - Set N and Z based on SP value transferred to X
                     begin
                        if (XF == 1'b1 | EF == 1'b1)  // 8-bit X
                        begin
                           p_store[7] <= SP[7];  // N flag from low byte
                           p_store[1] <= (SP[7:0] == 8'h00);  // Z flag
                        end
                        else  // 16-bit X
                        begin
                           p_store[7] <= SP[15];  // N flag from high byte
                           p_store[1] <= (SP == 16'h0000);  // Z flag
                        end
                     end
                     else if ((MC.LOAD_AXY[1] == 1'b0 & MC.BYTE_SEL[0] == 1'b1 & (MF == 1'b1 | EF == 1'b1)) | (MC.LOAD_AXY[1] == 1'b1 & MC.BYTE_SEL[0] == 1'b1 & (XF == 1'b1 | EF == 1'b1)) | (MC.LOAD_AXY[1] == 1'b0 & MC.BYTE_SEL[1] == 1'b1 & (MF == 1'b0 & EF == 1'b0)) | (MC.LOAD_AXY[1] == 1'b1 & MC.BYTE_SEL[1] == 1'b1 & (XF == 1'b0 & EF == 1'b0)) | (MC.LOAD_AXY[1] == 1'b0 & MC.BYTE_SEL[1] == 1'b1 & w16 == 1'b1) | IR == 8'hEB | IR == 8'h5B)
                     begin
                        if (!memory_arith) begin
                           p_store[1:0] <= {ZO, CO};
                           p_store[7:6] <= {SO, VO};
                        end
                     end
                  end
               3'b010 :
                  begin
                     p_store[2] <= 1'b1;
                     p_store[3] <= 1'b0;
                  end
               3'b011 :
                  begin
                     p_store[7:6] <= D_IN[7:6];
                     p_store[5] <= D_IN[5] | EF;
                     p_store[4] <= D_IN[4] | EF;
                     p_store[3:0] <= D_IN[3:0];
                  end
               3'b100 :
                  case (IR[7:6])
                     2'b00 :
                        p_store[0] <= IR[5];
                     2'b01 :
                        p_store[2] <= IR[5];
                     2'b10 :
                        p_store[6] <= 1'b0;
                     2'b11 :
                        p_store[3] <= IR[5];
                     default :
                        ;
                  endcase
               3'b101 :
                  begin
                     p_store[8] <= p_store[0];
                     p_store[0] <= p_store[8];
                     if (p_store[0] == 1'b1)
                     begin
                        p_store[4] <= 1'b1;
                        p_store[5] <= 1'b1;
                     end
                  end
               3'b110 :
                  case (IR[5])
                     1'b1 :
                        p_store[7:0] <= p_store[7:0] | ({DR[7:6], (DR[5] & (~EF)), (DR[4] & (~EF)), DR[3:0]});
                     1'b0 :
                        p_store[7:0] <= p_store[7:0] & ((~({DR[7:6], (DR[5] & (~EF)), (DR[4] & (~EF)), DR[3:0]})));
                     default :
                        ;
                  endcase
               3'b111 :
                  p_store[1] <= SPLIT_READ ? ((DB[7:0] & a_store[7:0])==0 && (!w16 || (DB[15:8] & a_store[15:8])==0)) : ZO;
               default :
                  ;
            endcase

            // Debug: Track I flag (P[2]) changes (only on the cycle where P actually changes)
            if (MC.LOAD_P == 3'b010) begin
               // SEI or CLD (sets I=1, D=0)
               //$display("I_FLAG_DEBUG: %02x:%04x SEI/CLD executed, P[2]: 0 -> 1 (IR=%02x STATE=%d)", PBR, PC, IR, STATE);
            end
            else if (MC.LOAD_P == 3'b011) begin
               // PLP - restore P from stack
               //$display("I_FLAG_DEBUG: %02x:%04x IR=%02x STATE=%d NextState=%d STATE_CTRL=%03b LAST_CYCLE=%d EN=%d PLP loads P, P[2]: %d -> %d (from stack=%02x)", PBR, PC, IR, STATE, NextState, MC.STATE_CTRL, LAST_CYCLE, EN, P[2], D_IN[2], D_IN);
            end
            else if (MC.LOAD_P == 3'b100 && IR[7:6] == 2'b01) begin
               // CLI or SEI (IR[5] = new value)
               //if (P[2] != IR[5])
               //   $display("I_FLAG_DEBUG: %02x:%04x CLI/SEI executed, P[2]: %d -> %d (IR=%02x STATE=%d)", PBR, PC, P[2], IR[5], IR, STATE);
            end
      end


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         T <= {16{1'b0}};
         DR <= {8{1'b0}};
         D <= {16{1'b0}};
         PBR <= {8{1'b0}};
         DBR <= {8{1'b0}};
      end
      else
      begin
         if (EN == 1'b1)
         begin
            DR <= fold_address ? fold_operand : D_IN;

            case (MC.LOAD_T)
               2'b01 :
                  if (MC.BYTE_SEL[1] == 1'b1)
                     T[15:8] <= D_IN;
                  else
                     T[7:0] <= D_IN;
               2'b10 :
                  T <= AluR;
               default :
                  ;
            endcase

            case (MC.LOAD_DKB)
               2'b01 :
                  if (IR == 8'h2B)  // PLD - Load D from stack
                     D <= {D_IN, DR};  // High byte from D_IN, low byte from DR
                  else
                     D <= AluIntR;
               2'b10 :
                  if (IR == 8'h00 | IR == 8'h02)
                     PBR <= {8{1'b0}};
                  else if (IR == 8'h40 & EF == 1'b1)
                     PBR <= PBR;  // RTI in emulation mode: don't change PBR
                  else
                     PBR <= D_IN;
               2'b11 :
                  if (IR == 8'h44 | IR == 8'h54 | IR == 8'hAB)  // MVN, MVP, PLB
                     DBR <= D_IN;
                  else
                     DBR <= AluIntR[7:0];
               default :
                  ;
            endcase
         end
      end

   assign D_OUT = (MC.OUT_BUS == 3'b001) ? {p_store[7], p_store[6], (p_store[5] | EF), ( EF ? ~GotInterrupt : p_store[4] ), p_store[3:0]} :
                  (MC.OUT_BUS == 3'b010 & MC.BYTE_SEL[1] == 1'b1) ? PC[15:8] :
                  (MC.OUT_BUS == 3'b010 & MC.BYTE_SEL[1] == 1'b0) ? PC[7:0] :
                  (MC.OUT_BUS == 3'b011 & MC.BYTE_SEL[1] == 1'b1) ? AA[15:8] :
                  (MC.OUT_BUS == 3'b011 & MC.BYTE_SEL[1] == 1'b0) ? AA[7:0] :
                  (MC.OUT_BUS == 3'b100) ? PBR :
                  (MC.OUT_BUS == 3'b101 & MC.BYTE_SEL[1] == 1'b1) ? SB[15:8] :
                  (MC.OUT_BUS == 3'b101 & MC.BYTE_SEL[1] == 1'b0) ? SB[7:0] :
                  (MC.OUT_BUS == 3'b110) ? DR :
                  8'h00;


   // Write enable is active-low when OUT_BUS drives data onto the bus.
   // Do not gate writes on reset/interrupt state here; microcode controls sequencing.
   always @* begin
      WE = 1'b1;
      if (MC.OUT_BUS != 3'b000)
         WE = 1'b0;
   end

   // Track emulation-mode stack behavior for 4'b1000 addressing
   always @(posedge CLK or negedge RST_N) begin
      if (!RST_N) begin
         EmuSPWrap <= 1'b0;
         EmuStackSeqActive <= 1'b0;
         EmuSPZeroAtStart <= 1'b0;
         EmuSPFFAtStart <= 1'b0;
         PERPEI_SeqActive <= 1'b0;
         PERPEI_FirstDone <= 1'b0;
         JSRL_SeqActive <= 1'b0;
         JSRL_WrapFF <= 1'b0;
         RTL_SeqActive <= 1'b0;
         RTL_BaseAddr <= 16'h0000;
         RTL_Offset <= 2'b00;
         RTL_WrapFF <= 1'b0;
         RTL_PageCarry <= 4'b0000;
      end else if (EN == 1'b1) begin
         if (LAST_CYCLE == 1'b1)
            EmuSPWrap <= 1'b0; // clear at instruction end
         else if (EF == 1'b1 && MC.ADDR_BUS == 4'b1000 && SP[7:0] == 8'hFF)
            EmuSPWrap <= 1'b1;

         // Start-of-sequence sampling (first 4'b1000 access in instruction)
         if (LAST_CYCLE == 1'b1) begin
            EmuStackSeqActive <= 1'b0;
            EmuSPZeroAtStart <= 1'b0;
            EmuSPFFAtStart <= 1'b0;
         PERPEI_SeqActive <= 1'b0;
         PERPEI_FirstDone <= 1'b0;
         RTL_SeqActive <= 1'b0;
         RTL_BaseAddr <= 16'h0000;
         RTL_Offset <= 2'b00;
            JSRL_SeqActive <= 1'b0;
            JSRL_WrapFF <= 1'b0;
         end else if (EF == 1'b1 && MC.ADDR_BUS == 4'b1000 && EmuStackSeqActive == 1'b0) begin
            EmuStackSeqActive <= 1'b1;
            EmuSPZeroAtStart <= (SPW[7:0] == 8'h00);
            EmuSPFFAtStart <= (SPW[7:0] == 8'hFF);
            // For RTL (6B), capture original SP low for carry computation
            if (IR == 8'h6B)
              RTL_PageCarry <= {SPW[7:0] == 8'hff, SPW[7:0] >= 8'hfc,
                                SPW[7:0] >= 8'hfd, SPW[7:0] >= 8'hfe};
         end

         // Track PER/PEI writes (two-byte push via 4'b0101) in emulation
         if (EF == 1'b1 && (IR == 8'h62 || IR == 8'hD4) && MC.ADDR_BUS == 4'b0101 && MC.OUT_BUS != 3'b000) begin
            if (PERPEI_SeqActive == 1'b0) begin
               PERPEI_SeqActive <= 1'b1;
               PERPEI_FirstDone <= 1'b0;
            end else begin
               PERPEI_FirstDone <= 1'b1;
            end
         end

         // Track RTL (6B) stack reads (three-byte pull) in emulation
         if (EF == 1'b1 && IR == 8'h6B && MC.ADDR_BUS == 4'b1000 && MC.OUT_BUS == 3'b000) begin
            if (!RTL_SeqActive) begin
               RTL_SeqActive <= 1'b1;
               RTL_BaseAddr <= ((SP + {14'b0, MC.ADDR_INC}) & 16'h01FF);
               RTL_Offset <= 2'b00;
               RTL_WrapFF <= (SP[7:0] == 8'h00);
               RTL_PageCarry <= {SPW[7:0] == 8'hff, SPW[7:0] >= 8'hfc,
                                SPW[7:0] >= 8'hfd, SPW[7:0] >= 8'hfe};
            end else begin
               if (RTL_Offset != 2'b10)
                  RTL_Offset <= RTL_Offset + 2'b01;
            end
         end

         // Track JSR long PC-byte pushes (IR=22) in emulation
         if (EF == 1'b1 && IR == 8'h22 && MC.ADDR_BUS == 4'b1000 && MC.OUT_BUS == 3'b010 && MC.OUT_BUS != 3'b000) begin
            if (!JSRL_SeqActive) begin
               JSRL_SeqActive <= 1'b1;
               JSRL_WrapFF <= (SP[7:0] == 8'hFF);
            end
         end
      end
   end


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         OLD_NMI_N <= 1'b1;
         NMI_SYNC <= 1'b0;
      end
      else
      begin
         // Appletini can stall a CPU cycle over a physical slot access.
         // Sample NMI on every clock so a pulse during that wait survives.
         OLD_NMI_N <= NMI_N;
         if (!IsResetInterrupt && !NMI_N && OLD_NMI_N)
            NMI_SYNC <= 1'b1;
         // The last bus cycle can stall before NMI_ACTIVE samples the edge.
         // Clear the pending edge only when the interrupt sequencer takes it.
         else if (LAST_CYCLE && EN && !GotInterrupt && NMI_ACTIVE)
            NMI_SYNC <= 1'b0;

         if (RDY_IN && CE && !IsResetInterrupt)
            // Snapshot SP at cycle boundary for stable write addressing decisions
            SPW <= SP;
      end


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         IsResetInterrupt <= 1'b1;
         IsNMIInterrupt <= 1'b0;
         IsIRQInterrupt <= 1'b0;
         GotInterrupt <= 1'b1;
         NMI_ACTIVE <= 1'b0;
         IRQ_ACTIVE <= 1'b0;
`ifdef DEBUG_VERBOSE
         $display("CPU_RESET_INT: RST_N low -> IsResetInterrupt=1, GotInterrupt=1");
`endif
      end
      else
      begin
         if (RDY_IN == 1'b1 & CE == 1'b1)
         begin
            NMI_ACTIVE <= NMI_SYNC;
            IRQ_ACTIVE <= (~IRQ_N);

            if (LAST_CYCLE == 1'b1 & EN == 1'b1)
            begin
               if (GotInterrupt == 1'b0)
               begin
                  GotInterrupt <= (IRQ_ACTIVE & (~p_store[2])) | NMI_ACTIVE;

                  // Debug: Track interrupt decisions
                  if ((IRQ_ACTIVE & (~p_store[2])) | NMI_ACTIVE) begin
                     //$display("INTERRUPT_CHECK: %02x:%04x LAST_CYCLE, setting GotInterrupt=1 (IRQ_ACTIVE=%d P[2]=%d NMI_ACTIVE=%d) IR=%02x STATE=%d", PBR, PC, IRQ_ACTIVE, P[2], NMI_ACTIVE, IR, STATE);
                  end
                  else if (IRQ_ACTIVE & p_store[2]) begin
                     //$display("INTERRUPT_BLOCKED: %02x:%04x LAST_CYCLE, I flag blocks IRQ (IRQ_ACTIVE=%d P[2]=%d) IR=%02x STATE=%d", PBR, PC, IRQ_ACTIVE, P[2], IR, STATE);
                  end

                  if (NMI_ACTIVE == 1'b1)
                     NMI_ACTIVE <= 1'b0;
               end
               else begin
                  GotInterrupt <= 1'b0;
`ifdef DEBUG_VERBOSE
                  if (IsResetInterrupt)
                     $display("CPU_RESET_INT: LAST_CYCLE clearing GotInterrupt and IsResetInterrupt, PC=%04x", PC);
`endif
               end

               IsResetInterrupt <= 1'b0;
               IsNMIInterrupt <= NMI_ACTIVE;
               IsIRQInterrupt <= IRQ_ACTIVE & (~p_store[2]);
            end
         end
      end

   assign IsBRKInterrupt = (IR == 8'h00) ? 1'b1 :
                           1'b0;
   assign IsCOPInterrupt = (IR == 8'h02) ? 1'b1 :
                           1'b0;
   assign IsABORTInterrupt = 1'b0;


   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         WAIExec <= 1'b0;
         STPExec <= 1'b0;
      end
      else
      begin
         if (EN == 1'b1 & GotInterrupt == 1'b0)
         begin
            if (STATE == 4'b0001)
            begin
               if (IR == 8'hCB)
                  WAIExec <= 1'b1;
               else if (IR == 8'hDB)
                  STPExec <= 1'b1;
            end
         end

         if (RDY_IN == 1'b1 & CE == 1'b1)
         begin
            if ((NMI_SYNC == 1'b1 | IRQ_N == 1'b0 | ABORT_N == 1'b0) & WAIExec == 1'b1)
               WAIExec <= 1'b0;
         end
      end


   // The temporaries below are assigned only on the control paths that use
   // them (ported-VHDL structure); Verilator flags latches. Scoped waiver --
   // the block is combinationally consumed the same cycle, and the core is
   // validated against 504/512 SingleStepTests.
   /* verilator lint_off LATCH */
   always @*
   begin: xhdl0
      logic [15:0]     ADDR_INC;
      logic [8:0]      sp_inc9;
      logic [8:0]      pld_inc9;
      logic [8:0]      rtl_inc9;
      // For RTL (6B) emulation stack read sequencing
      logic [8:0]      rtl_base9;
      logic [8:0]      rtl_addr9;
      ADDR_INC = { 14'b0, MC.ADDR_INC[1:0] };
      sp_inc9 = 9'((SP + ADDR_INC) & 16'h01FF);
      case (MC.ADDR_BUS)
         4'b0000 :
            ADDR_BUS = {PBR, PC};
         4'b0001 :
            ADDR_BUS = (({DBR, 16'h0000}) + ({8'h00, (AA[15:0])}) + ({8'h00, ADDR_INC}));
         4'b0101 :
            // Normal AB:AA addressing, except stack-push opcodes (PER/PEI) in emulation
            if (EF == 1'b1 && (IR == 8'h62 || IR == 8'hD4)) begin // PER, PEI
               if (PERPEI_SeqActive == 1'b0 || (PERPEI_SeqActive == 1'b1 && PERPEI_FirstDone == 1'b0))
                  // High byte: force to page 0x01xx
                  ADDR_BUS = {8'h00, {8'h01, SP[7:0]} + ADDR_INC};
               else begin
                  // Low byte: use raw SP page (can be 0x00 or 0x01)
                  if (SP[15:8] == 8'h00 || SP[15:8] == 8'h01)
                     ADDR_BUS = {8'h00, SP + ADDR_INC};
                  else
                     ADDR_BUS = {8'h00, {8'h01, SP[7:0]} + ADDR_INC};
               end
            end else begin
               ADDR_BUS = (({AB, 16'h0000}) + ({7'b0000000, AA}) + ({8'h00, ADDR_INC}));
            end
         4'b0010 :
            ADDR_BUS = {PBR, ((AA[15:0]) + ADDR_INC)};
         4'b0110 :
            ADDR_BUS = {8'h00, ((AA[15:0]) + ADDR_INC)};
         4'b0011, 4'b0111 :
            if (EF == 1'b0 || MC.ADDR_BUS[2] == 1'b0 || D[7:0] != 8'h00)
               ADDR_BUS = {8'h00, (DX + ADDR_INC)};
            else
               // Emulation mode with DL=0: force page wrapping
               ADDR_BUS = {8'h00, DX[15:8], DX[7:0] + ADDR_INC[7:0]};
         4'b1000 :
            // Stack addressing variant A:
            // - Emulation mode: allow raw SP page 0x00 or 0x01 (wrap behavior for some ops)
            //   but normalize any other page to 0x01.
            // - Native mode: use full 16-bit SP
            if (EF == 1'b1) begin
               // Force page 0x01xx for BRK/COP pushes
               if (IR == 8'h00 || IR == 8'h02) begin
                  ADDR_BUS = {8'h00, {8'h01, SP[7:0]} + ADDR_INC};
               end else begin
               // Heuristic per 65C816 emulation stack behavior:
               // - Writes: special-case behavior
               // - Reads: use full 16-bit SP (allows 0x0200 etc.)
               if (MC.OUT_BUS == 3'b000) begin
                  // Reads: for PLD, special handling; otherwise force stack page to 0x01xx in emulation
                  if (IR == 8'h2B) begin
                     ADDR_BUS = {8'h00, SP};
                  end else if (IR == 8'h6B) begin
                     // Precompute the page carries when the pull sequence starts.
                     // Offsets 0,1,2,3 add 2,3,4,1 to the saved stack low byte.
                     logic carry_page;
                     carry_page = RTL_SeqActive ? RTL_PageCarry[RTL_Offset] : SPW[7:0] == 8'hff;
                     ADDR_BUS = {8'h00, (carry_page ? 8'h02 : 8'h01), SP[7:0]};
                  end else if (IR == 8'hAB) begin
                     // PLB read: use page 0x01 plus carry if SP crossed FF->00 prior to this read
                     ADDR_BUS = {8'h00, (8'h01 + {7'b0, (SP[7:0] == 8'h00)}), SP[7:0]};
                  end else begin
                     // Default emulation stack read: 9-bit offset from base page 0x01
                     ADDR_BUS = {8'h00, (8'h01 + {7'b0, sp_inc9[8]}), sp_inc9[7:0]};
                  end
               end else begin
               // Emulation stack writes (push): use current SP; high byte to 0x01xx,
               // low byte to 0x00FF only when SP low is 0xFF at that write cycle; else 0x01xx.
               begin
                  // Special-case JSR long (22) PC-byte pushes: if the pair started at SP low FF, both bytes go to page 0; else page 1
                  if (IR == 8'h22 && MC.OUT_BUS == 3'b010) begin
                     // First PC-byte push decides wrap (SP low==FF) and latches JSRL_WrapFF; second uses latched value
                     logic useWrap;
                     useWrap = (JSRL_WrapFF | (SP[7:0] == 8'hFF));
                     ADDR_BUS = {8'h00, (useWrap ? 8'h00 : 8'h01), SP[7:0]};
                  end else if (MC.OUT_BUS == 3'b100) begin
                     ADDR_BUS = {8'h00, 8'h01, SP[7:0]};
                  end else if (MC.BYTE_SEL[1] == 1'b1) begin
                     // High byte
                     ADDR_BUS = {8'h00, 8'h01, SP[7:0]};
                  end else begin
                     // Low byte with wrap to 0x00FF when SP low is 0xFF
                     ADDR_BUS = {8'h00, (SP[7:0] == 8'hFF ? 8'h00 : 8'h01), SP[7:0]};
                  end
               end
               end
               end
            end else
               ADDR_BUS = {8'h00, SP + ADDR_INC};
         4'b1100 :
            // Stack addressing variant B:
            // - Emulation mode: force stack page 0x01xx always
            // - Native mode: use full 16-bit SP
            if (EF == 1'b1)
               ADDR_BUS = {8'h00, {8'h01, SP[7:0]} + ADDR_INC};
            else
               ADDR_BUS = {8'h00, SP + ADDR_INC};
         4'b1111 :
            begin
               ADDR_BUS[23:4] = {8'h00, 11'b11111111111, EF};
               if (IsResetInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b110, MC.ADDR_INC[0]};
               else if (IsABORTInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b100, MC.ADDR_INC[0]};
               else if (IsNMIInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b101, MC.ADDR_INC[0]};
               else if (IsIRQInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b111, MC.ADDR_INC[0]};
               else if (IsCOPInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b010, MC.ADDR_INC[0]};
               else
                  ADDR_BUS[3:0] = {EF, 2'b11, MC.ADDR_INC[0]};
            end
         default :
            ADDR_BUS = 24'h000000;
      endcase

      // Final emulation-mode overrides for known stack-push opcodes
      if (EF == 1'b1) begin
         // BRK/COP: all push cycles go to page 0x01xx
         if ((IR == 8'h00 || IR == 8'h02) && MC.OUT_BUS != 3'b000 && MC.ADDR_BUS != 4'b1111)
            ADDR_BUS = {8'h00, {8'h01, SP[7:0]} + ADDR_INC};
         // PHD handled above in 4'b1000 branch with wrap-aware low byte behavior
         // PER and PEI handled above in 4'b0101 branch with proper byte-order handling
      end
   end
   /* verilator lint_on LATCH */

   wire [2:0] vector_select = IsResetInterrupt ? 3'b110 :
       IsABORTInterrupt ? 3'b100 : IsNMIInterrupt ? 3'b101 :
       IsIRQInterrupt ? 3'b111 : IsCOPInterrupt ? 3'b010 : {EF,2'b11};
   wire [5:0] quick_low =
       ({6{low_mode[0]}} & PC[5:0]) |
       ({6{low_mode[1]}} & AA[5:0]) | ({6{low_mode[2]}} & (AA[5:0]+6'd1)) |
       ({6{low_mode[3]}} & (AA[5:0]+6'd2)) | ({6{low_mode[4]}} & DX[5:0]) |
       ({6{low_mode[5]}} & (DX[5:0]+6'd1)) | ({6{low_mode[6]}} & (DX[5:0]+6'd2)) |
       ({6{low_mode[7]}} & SP[5:0]) |
       ({6{low_mode[9]}} & {1'b1,EF,vector_select,MC.ADDR_INC[0]});
   // The microstore selects +0/+1/+2 only. Compute the addends beside
   // its decoded selects; direct-page emulation can wrap the low byte.
   wire [15:0] aa1=AA[15:0]+16'd1, aa2=AA[15:0]+16'd2;
   wire [15:0] dx1=DX+16'd1, dx2=DX+16'd2;
   wire dp_wrap=EF && bank_mode[3] && D[7:0]==0;
   wire [9:0] dx1_upper={dp_wrap ? DX[15:8] : dx1[15:8],dx1[7:6]};
   wire [9:0] dx2_upper={dp_wrap ? DX[15:8] : dx2[15:8],dx2[7:6]};
   wire aa_carry=(( &AA[15:0]) && low_mode[2]) || (( &AA[15:1]) && low_mode[3]);
   wire [7:0] cur_dbr=aa_carry ? DBR+8'd1 : DBR;
   wire [7:0] cur_ab=AA[16] ? (aa_carry ? AB+8'd2 : AB+8'd1) : (aa_carry ? AB+8'd1 : AB);
   wire [7:0] bank = ({8{bank_mode[0]}} & PBR) |
      ({8{bank_mode[1]}} & cur_dbr) | ({8{bank_mode[2]}} & cur_ab);
   logic [7:0] stack_page;
   always_comb begin
      if (!EF) stack_page=SP[15:8];
      else if (MC.ADDR_BUS[2] || IR==0 || IR==2) stack_page=1;
      else if (MC.OUT_BUS==0) begin
         case (IR)
            8'h2b: stack_page=SP[15:8];
            8'h6b: stack_page=(RTL_SeqActive ? RTL_PageCarry[RTL_Offset] : SPW[7:0]==8'hff) ? 2 : 1;
            8'hab: stack_page=SP[7:0]==0 ? 2 : 1;
            default: stack_page=SP[8] ? 2 : 1;
         endcase
      end else if (IR==8'h22 && MC.OUT_BUS==2) stack_page=(JSRL_WrapFF || SP[7:0]==8'hff) ? 0 : 1;
      else if (MC.OUT_BUS==4 || MC.BYTE_SEL[1]) stack_page=1;
      else stack_page=SP[7:0]==8'hff ? 0 : 1;
   end
   wire [9:0] word_addr=({10{low_mode[0]}} & PC[15:6]) |
       ({10{low_mode[1]}} & AA[15:6]) | ({10{low_mode[2]}} & aa1[15:6]) |
       ({10{low_mode[3]}} & aa2[15:6]) | ({10{low_mode[4]}} & DX[15:6]) |
       ({10{low_mode[5]}} & dx1_upper) | ({10{low_mode[6]}} & dx2_upper) |
       ({10{low_mode[7]}} & {stack_page,SP[7:6]}) | {10{low_mode[9]}};
   wire [23:0] full_addr={bank,word_addr,quick_low};
   if (STAGE_ADDRESS) begin : g_staged_address
      // Program fetches and unadjusted data addresses feed the bus directly.
      // For an increment, stack or vector cycle, the memory system waits for
      // the complete address register before it begins a transaction.
      wire direct=low_mode[0] || low_mode[4] || (low_mode[1] && (!bank_mode[2] || !AA[16]));
      // A carried AB:AA is deliberately unready on its first edge. The
      // stalled edge samples its bank. A ready first edge always uses AB;
      // every held edge uses the bank of that same, stable transaction.
      // The carry never selects the 24-bit address before the L0 lookup.
      reg captured;
      reg [7:0] held_long_bank;
      always @(posedge CLK) held_long_bank<=AA[16] ? AB+8'd1 : AB;
      wire [7:0] selected_ab=captured ? held_long_bank : AB;
      wire [7:0] direct_bank=({8{bank_mode[0]}} & PBR) |
          ({8{bank_mode[1]}} & DBR) | ({8{bank_mode[2]}} & selected_ab);
      wire direct_offset_mode=low_mode[0] || low_mode[1] || low_mode[4];
      wire [15:0] direct_offset=({16{low_mode[0]}} & PC) |
          ({16{low_mode[1]}} & AA[15:0]) | ({16{low_mode[4]}} & DX);
      reg [23:0] computed_addr;
      always @(posedge CLK) computed_addr<=full_addr;
      always @(posedge CLK or negedge RST_N)
         if (!RST_N) captured<=0;
         else captured<=!CE;

      /* Addresses known one cycle early. Two kinds of cycle need not wait
       * for computed_addr:
       *  - the byte after an AB:AA or DX access (a pointer's second and
       *    third bytes, the high byte of 16-bit data), when this cycle
       *    leaves the address registers alone;
       *  - a plain stack access (mode $C: page 1 in emulation, the whole
       *    S in native mode), from the value S takes at this edge. Mode $8
       *    is the same address in native mode; its emulation page rules
       *    depend on the cycle, so there it waits as before;
       *  - the same incremented address again (the idle and write-back
       *    cycles of a 16-bit read-modify-write). computed_addr still
       *    holds it on the first clock of the new cycle.
       * The microcode says which kind the next cycle is. ahead_addr loads
       * only when the CPU advances, so it describes the current cycle for
       * as long as that cycle lasts. */
      wire by_two = low_mode[2] || low_mode[5];
      wire from_aa = low_mode[1] || low_mode[2];
      wire from_dx = low_mode[4] || low_mode[5];
      wire [15:0] aa_next = by_two ? aa2 : aa1;
      wire aa_next_carry = by_two ? &AA[15:1] : &AA[15:0];
      wire [7:0] dbr_next = aa_next_carry ? DBR+8'd1 : DBR;
      wire [7:0] ab_next = AA[16] ? (aa_next_carry ? AB+8'd2 : AB+8'd1) :
                                    (aa_next_carry ? AB+8'd1 : AB);
      wire [7:0] bank_next = ({8{bank_mode[0]}} & PBR) |
          ({8{bank_mode[1]}} & dbr_next) | ({8{bank_mode[2]}} & ab_next);
      wire [15:0] dx_next = by_two ? dx2 : dx1;
      wire [23:0] dx_next_addr = {8'h00, dp_wrap ? DX[15:8] : dx_next[15:8], dx_next[7:0]};
      logic [15:0] sp_next;
      logic sp_next_known;
      always_comb begin
         sp_next = SP;
         sp_next_known = 1'b1;
         case (MC.LOAD_SP)
            3'b001, 3'b110: sp_next = SP + 16'd1;
            3'b010: if (!MC.BYTE_SEL[1] && w16) sp_next = SP + 16'd1;
            3'b011, 3'b111: sp_next = SP - 16'd1;
            3'b100, 3'b101: sp_next_known = 1'b0;
            default: ;
         endcase
      end
      // No bank, direct or mode register changes at this edge.
      wire registers_rest = MC.LOAD_DKB==2'b00 && MC.LOAD_P!=3'b101 && !fold_address;
      wire aa_rests = MC.ADDR_CTRL==8'd0 && !MC.IND_CTRL[1];
      wire dx_rests = !MC.ADDR_CTRL[7] && !MC.ADDR_CTRL[4];
      reg [23:0] ahead_addr;
      always @(posedge CLK) if (EN)
         ahead_addr <= from_aa ? {bank_next, aa_next} :
                       from_dx ? dx_next_addr :
                       {8'h00, EF ? 8'h01 : sp_next[15:8], sp_next[7:0]};
      // The microcode joins these with the kind of the next cycle, so one
      // register each says whether the new cycle's address is ready.
      assign ok_next = registers_rest && (from_aa ? aa_rests : from_dx && dx_rests);
      assign ok_same = registers_rest &&
          ((low_mode[2] || low_mode[3]) ? aa_rests :
           (low_mode[5] || low_mode[6]) && dx_rests);
      assign ok_stack = registers_rest && sp_next_known && !from_aa && !from_dx;
      assign ok_native = ok_stack && !EF;
      assign ADDRESS_READY=direct || captured || ahead || again;
      assign A_OUT=direct_offset_mode ? {direct_bank,direct_offset} :
                   (captured || again) ? computed_addr : ahead_addr;
`ifndef SYNTHESIS
      always @(posedge CLK)
         if (RST_N && !direct && !captured) begin
            if (ahead && !again && ahead_addr !== full_addr)
               $fatal(1, "Early address %06x is not %06x (IR %02x)", ahead_addr, full_addr, IR);
            if (again && computed_addr !== full_addr)
               $fatal(1, "Repeated address %06x is not %06x (IR %02x)", computed_addr, full_addr, IR);
            if ((ahead || again) && direct_offset_mode)
               $fatal(1, "Early address on the direct path (IR %02x)", IR);
         end
`endif
   end else begin
      assign {ok_next, ok_same, ok_stack, ok_native} = 4'd0;
      assign ADDRESS_READY=1;
      assign A_OUT=full_addr;
   end
`ifdef VERILATOR
   always @(negedge CLK)
      if (RST_N && ADDRESS_READY && A_OUT != ADDR_BUS)
         $fatal(1,"low address differs: IR=%h state=%d, %h vs %h",IR,STATE,A_OUT,ADDR_BUS);
`endif


   always @*
   begin: xhdl1
      logic           rmw;
      logic           twoCls;
      logic           softInt;
      if (IR == 8'h06 | IR == 8'h0E | IR == 8'h16 | IR == 8'h1E | IR == 8'hC6 | IR == 8'hCE | IR == 8'hD6 | IR == 8'hDE | IR == 8'hE6 | IR == 8'hEE | IR == 8'hF6 | IR == 8'hFE | IR == 8'h46 | IR == 8'h4E | IR == 8'h56 | IR == 8'h5E | IR == 8'h26 | IR == 8'h2E | IR == 8'h36 | IR == 8'h3E | IR == 8'h66 | IR == 8'h6E | IR == 8'h76 | IR == 8'h7E | IR == 8'h14 | IR == 8'h1C | IR == 8'h04 | IR == 8'h0C)
         rmw = 1'b1;
      else
         rmw = 1'b0;

      if (MC.ADDR_BUS == 4'b1111)
         VPB = 1'b0;
      else
         VPB = 1'b1;

      I_FLAG = p_store[2];

      if ((MC.ADDR_BUS == 4'b0001 | MC.ADDR_BUS == 4'b0011 | MC.ADDR_BUS == 4'b0111) & rmw == 1'b1)
         MLB = 1'b0;
      else
         MLB = 1'b1;

      if (MC.STATE_CTRL == 3'b010 && STATE == 1 && MC.VA == 2'b00)
         twoCls = 1'b1;
      else
         twoCls = 1'b0;

      if ((IsBRKInterrupt == 1'b1 | IsCOPInterrupt == 1'b1) & STATE == 1 & GotInterrupt == 1'b0)
         softInt = 1'b1;
      else
         softInt = 1'b0;

      VDA = MC.VA[1];
      VPA = MC.VA[0] | (twoCls & ((IRQ_ACTIVE & (~p_store[2])) | NMI_ACTIVE)) | softInt;
   end

`ifdef VERILATOR
   always @(negedge CLK)
      if (RST_N && STATE == 1 && MC.VA == 0 &&
          LAST_CYCLE != (MC.STATE_CTRL == 3'b010))
         $fatal(1,"interrupt bus classification differs at opcode %h",IR);
`endif
   assign RDY_OUT = EN;

   assign DEBUG_PC = PC;
   assign BUS_ACTIVE = ~(WAIExec | STPExec);

endmodule
