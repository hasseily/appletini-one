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
module P65C816 #(parameter bit PIPELINED = 0)
  (
   input         CLK/*verilator public_flat*/,
   input         RST_N,
   input logic   W65C02 = 1'b0,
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
   output logic  I_FLAG, // P[2] (interrupt disable)
   output [15:0] DEBUG_PC,
   output        BUS_ACTIVE,
   input logic   AHEAD_VALID = 1'b0,
   input logic [7:0] AHEAD_DATA = 8'd0,
   output        FOLD_ADDRESS,
   output        BANK0_PC_READ,
   output        BANK0_OPCODE,
   output [8:0]  LOW_LOOKUP_ADDR,
   input logic   PREPARE = 1'b0,
   output logic  DATA_ONLY
   );

  logic [15:0]   A/*verilator public_flat*/;
  logic [15:0]   X/*verilator public_flat*/;
  logic [15:0]   Y/*verilator public_flat*/;
  logic [15:0]   D/*verilator public_flat*/;
  logic [15:0]   SP/*verilator public_flat*/;
  logic [15:0]   T/*verilator public_flat*/;
  logic [7:0]    PBR/*verilator public_flat*/;
  logic [7:0]    DBR/*verilator public_flat*/;
  logic [8:0]    P/*verilator public_flat*/;
  logic [15:0]   PC/*verilator public_flat*/;

  logic [7:0]    DR;
  logic          EF;
  logic          XF;
  logic          MF;
  logic          oldXF;
  logic [15:0]   SB;
  logic [15:0]   DB;
  logic          EN/*verilator public_flat*/;
  MCode_r        MC, bus_mc;
  logic [15:0]   bus_sb, reg_operand, db_base;
  logic          bus_w16, memory_lo, memory_hi;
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
  logic          PLD_SeqActive;
  logic  [7:0]   PLD_SP0;
  logic  [7:0]   PLD_SPW0;
  logic          PLD_Addr0_Valid;
  logic [15:0]   PLD_Addr0;
  logic          PLD_WrapFF_Latched;
  logic  [7:0]   PLD_Low0;
  logic          PLD_FirstCarry;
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
  logic  [7:0]   RTL_SPW0;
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
  wire           index_carried;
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
            JumpTaken = (~P[7]);
         3'b001 :
            JumpTaken = P[7];
         3'b010 :
            JumpTaken = (~P[6]);
         3'b011 :
            JumpTaken = P[6];
         3'b100 :
            JumpTaken = (~P[0]);
         3'b101 :
            JumpTaken = P[0];
         3'b110 :
            JumpTaken = (~P[1]);
         3'b111 :
            JumpTaken = P[1];
         default :
            JumpTaken = 1'b0;
      endcase
   end
   assign DLNoZero = (D[7:0] == 8'h00) ? 1'b0 :
                     1'b1;

   wire w65_nmi = NMI_SYNC || (!NMI_N && OLD_NMI_N);
   wire w65_irq_request = w65_nmi || (!IRQ_N && !P[2]);
   wire w65_irq_fetch = W65C02 && STATE == 0 && !IsResetInterrupt && w65_irq_request;
   wire w65_wake_vector = W65C02 && WAIExec && RDY_IN && CE && w65_irq_request;
   wire hardware_interrupt = GotInterrupt || w65_irq_fetch;
   assign NextIR = ((STATE != 4'b0000)) ? IR :
                   hardware_interrupt ? 8'h00 :
                   D_IN;

   // Consume the cache-proven first operand with its opcode. These
   // instructions have another microcycle before the interrupt boundary.
   wire fold_direct = folds_direct_page(D_IN) && D[7:0] == 0;
   // x7 and xF encode bit operations on the 65C02; their first operand
   // uses the compatibility microcode. Other eligible operand reads share
   // the 65816 sequence and may take the same program-cache shortcut.
   assign FOLD_ADDRESS = AHEAD_VALID && STATE == 0 && !hardware_interrupt &&
                         (!W65C02 || D_IN[2:0] != 3'b111) &&
                         (folds_address_byte(D_IN) || fold_direct);


   logic [3:0] unfolded_next, step_next;
   always_comb
      case (bus_mc.STATE_CTRL)
         3'b000 :
            unfolded_next = STATE + 4'd1;
         3'b001 :
            if (AALCarry == 1'b0 & (XF == 1'b1 | EF == 1'b1))
               unfolded_next = STATE + 4'd2;
            else
               unfolded_next = STATE + 4'd1;
         3'b010 :
            if (IsBranchCycle1 == 1'b1 & JumpTaken == 1'b1)
               unfolded_next = 4'b0010;
            else
               unfolded_next = 4'b0000;
         3'b011 :
            if (JumpNoOverflow == 1'b1 | EF == 1'b0)
               unfolded_next = 4'b0000;
            else
               unfolded_next = STATE + 4'd1;
         3'b100 :
            if ((bus_mc.LOAD_AXY[1] == 1'b0 & MF == 1'b0 & EF == 1'b0) | (bus_mc.LOAD_AXY[1] == 1'b1 & XF == 1'b0 & EF == 1'b0))
               unfolded_next = STATE + 4'd1;
            else
               unfolded_next = 4'b0000;
         3'b101 :
            if (DLNoZero == 1'b1)
               unfolded_next = STATE + 4'd1;
            else
               unfolded_next = STATE + 4'd2;
         3'b110 :
            if ((bus_mc.LOAD_AXY[1] == 1'b0 & MF == 1'b0 & EF == 1'b0) | (bus_mc.LOAD_AXY[1] == 1'b1 & XF == 1'b0 & EF == 1'b0))
               unfolded_next = STATE + 4'd1;
            else
               unfolded_next = STATE + 4'd2;
         3'b111 :
            if (EF == 1'b0)
               unfolded_next = STATE + 4'd1;
            else
               unfolded_next = STATE + 4'd2;
         default :
            ;
      endcase

   // Width, branch direction and indexed carry are known at prepare.
   // Folded fetches always lead to a non-final state.
   wire bit_branch = W65C02 && IR[3:0] == 4'hF;
   wire skip_bit_branch = bit_branch && STATE == 4 && T[IR[6:4]] != IR[7];
   wire indexed_shift = IR[7] == 0 && IR[4:0] == 5'h1E;
   wire skip_index_fix = W65C02 && indexed_shift && STATE == 2 && !AALCarry;
   wire w65_decimal = W65C02 && P[3] && (IR[7:5] == 3'b011 || IR[7:5] == 3'b111) &&
                      bus_mc.LOAD_AXY == 3'b101 && (bus_mc.ALU_CTRL.secOp == 3'b011 ||
                      bus_mc.ALU_CTRL.secOp == 3'b111) && unfolded_next == 0;
   wire sleep_dummy = W65C02 && STATE == 1 && (IR == 8'hCB || IR == 8'hDB);
   wire [3:0] prepared_next = sleep_dummy ? 4'd0 : w65_decimal ? 4'd9 :
                              skip_bit_branch ? 4'd0 : skip_index_fix ? 4'd4 : unfolded_next;
   wire single_nop = W65C02 && STATE == 0 && !hardware_interrupt && w65_group(D_IN) == W65_NOP1;
   logic prepared_last;
   if (PIPELINED) begin : sequencer_stage
      always_ff @(posedge CLK) begin
         step_next <= PREPARE ? prepared_next : 4'd1;
         prepared_last <= PREPARE && prepared_next == 0;
      end
   end else begin
      assign step_next = prepared_next;
      assign prepared_last = prepared_next == 0;
   end
   assign LAST_CYCLE = single_nop || prepared_last;
   assign NextState = w65_wake_vector ? 4'd1 : single_nop ? 4'd0 :
                      FOLD_ADDRESS ? (fold_direct ? 4'd3 : 4'd2) : step_next;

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

         if (EN || w65_wake_vector)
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
               $display("MVN_P2_TRACK: %02x:%04x STATE=%d P[2]=%d IRQ_ACTIVE=%d LAST_CYCLE=%d",
                        PBR, PC, STATE, P[2], IRQ_ACTIVE, LAST_CYCLE);
            end
`endif
         end
      end


   wire [1:0] low_address_source;
   mcode MCode(.CLK(CLK), .RST_N(RST_N), .EN(EN || w65_wake_vector), .W65C02(W65C02), .IR(NextIR), .STATE(NextState),
               .M(bus_mc), .low_address_source(low_address_source));


   AddrGen #(.PIPELINED(PIPELINED)) AddrGen(.prepare(PREPARE), .index_ctrl(bus_mc.IND_CTRL),
                   .index_addr_ctrl(bus_mc.ADDR_CTRL), .CLK(CLK), .RST_N(RST_N), .EN(EN), .LOAD_PC(MC.LOAD_PC), .bus_load_pc(bus_mc.LOAD_PC), .PCDec(|A), .GotInterrupt(hardware_interrupt), .ADDR_CTRL(MC.ADDR_CTRL), .IND_CTRL(MC.IND_CTRL), .D_IN(D_IN), .X(X), .Y(Y), .D(D), .S(SP), .T(T), .DR(DR), .DBR(DBR), .e6502(EF), .PC(PC), .AA(AA), .AB(AB), .DX(DX), .AALCarry(AALCarry), .JumpNoOfl(JumpNoOverflow),
                   .index_carried(index_carried), .fold_address(FOLD_ADDRESS), .fold_dbr(starts_in_dbr(D_IN)),
                   .fold_direct(fold_direct), .operand_low(AHEAD_DATA));

   assign bus_w16 = (bus_mc.ALU_CTRL.w16 == 1'b1) ? 1'b1 :
                (IR == 8'hEB | IR == 8'hAB) ? 1'b0 :
                ((IR == 8'h44 | IR == 8'h54) & STATE == 4'b0101) ? 1'b1 :
                ((bus_mc.LOAD_AXY[1] == 1'b0) & MF == 1'b0 & EF == 1'b0) ? 1'b1 :
                ((bus_mc.LOAD_AXY[1] == 1'b1) & XF == 1'b0 & EF == 1'b0) ? 1'b1 :
                1'b0;

   assign bus_sb = (bus_mc.BUS_CTRL[5:3] == 3'b000) ? A :
               (bus_mc.BUS_CTRL[5:3] == 3'b001) ? X :
               (bus_mc.BUS_CTRL[5:3] == 3'b010) ? Y :
               (bus_mc.BUS_CTRL[5:3] == 3'b011) ? D :
               (bus_mc.BUS_CTRL[5:3] == 3'b100) ? T :
               (bus_mc.BUS_CTRL[5:3] == 3'b101) ? (EF ? {8'h01, SP[7:0]} : SP) :
               (bus_mc.BUS_CTRL[5:3] == 3'b110) ? {8'h00, PBR} :
               (bus_mc.BUS_CTRL[5:3] == 3'b111) ? {8'h00, DBR} :
               16'h0000;

   always_comb begin
      case (bus_mc.BUS_CTRL[2:0])
         3'b001: reg_operand = {8'h00, DR};
         3'b010: reg_operand = bus_sb;
         3'b011: reg_operand = D;
         3'b100: reg_operand = T;
         3'b101: reg_operand = 16'd1;
         default: reg_operand = 16'd0;
      endcase
   end

   // The pins present the current bus transaction during prepare. Execute
   // uses its registered control word and operands once the reply is ready.
   if (PIPELINED) begin : execute_stage
      // At retirement the common bank-zero opcode fetch can follow on the
      // next edge. Other microcycles prepare their decoded word as usual.
      always_ff @(posedge CLK)
         MC <= PREPARE ? bus_mc : FETCH_MC;
      always_ff @(posedge CLK) if (PREPARE) begin
         SB <= bus_sb;
         db_base <= reg_operand;
         memory_lo <= bus_mc.BUS_CTRL[2:0] == 3'b000;
         memory_hi <= bus_mc.BUS_CTRL[2:0] == 3'b001;
         w16 <= bus_w16;
      end
   end else begin
      assign MC = bus_mc;
      assign SB = bus_sb;
      assign db_base = reg_operand;
      assign memory_lo = bus_mc.BUS_CTRL[2:0] == 3'b000;
      assign memory_hi = bus_mc.BUS_CTRL[2:0] == 3'b001;
      assign w16 = bus_w16;
   end
   assign DB = db_base | {({8{memory_hi}} & D_IN), ({8{memory_lo}} & D_IN)};

   ALU ALU(.CTRL(MC.ALU_CTRL), .L(SB), .R(DB), .w16(w16), .BCD(P[3]), .CI(P[0]), .VI(P[6]), .SI(P[7]), .CO(CO), .VO(VO), .SO(SO), .ZO(ZO), .RES(AluR), .IntR(AluIntR));

   assign MF = P[5];
   assign XF = P[4];
   assign EF = P[8];


   wire bus_xce = IR == 8'hFB && (P[0] || EF) && bus_mc.LOAD_P == 3'b101;
   wire load_a = bus_mc.LOAD_AXY == 3'b101 && !bus_xce;
   wire wide_a = IR == 8'hEB || (bus_mc.BYTE_SEL[1] && ((!MF && !EF) || bus_w16));
   wire [1:0] select_a = {load_a && wide_a,
                          load_a && (wide_a || (bus_mc.BYTE_SEL[0] && (MF || EF)))};
   logic [1:0] write_a;
   wire decimal_operand = W65C02 && P[3] && write_a[0] &&
                          (MC.ALU_CTRL.secOp == 3'b011 || MC.ALU_CTRL.secOp == 3'b111);
   wire decimal_commit = W65C02 && STATE == 9;
   // The W65C02 corrects an invalid low BCD digit across the byte. The
   // 65816 corrects each digit independently. Only an extra borrow differs.
   wire extra_sbc_borrow = IR[7] && ({1'b0,A[3:0]} + 5'd9 + {4'd0,P[0]}) < {1'b0,DB[3:0]};
   wire [7:0] decimal_byte = {T[7:4] - {3'd0,T[10]}, T[3:0]};
   if (PIPELINED) begin : accumulator_enable
      always_ff @(posedge CLK)
         write_a <= PREPARE ? select_a : 2'b00;
   end else begin
      assign write_a = select_a;
   end
   always_ff @(posedge CLK or negedge RST_N) begin
      if (!RST_N)
         A <= 16'd0;
      else begin
         if (EN && write_a[0] && !decimal_operand) A[7:0] <= IR == 8'hEB ? A[15:8] : AluR[7:0];
         if (EN && write_a[1]) A[15:8] <= IR == 8'hEB ? A[7:0] : AluR[15:8];
         if (EN && decimal_commit) A[7:0] <= decimal_byte;
      end
   end

   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         X <= {16{1'b0}};
         Y <= {16{1'b0}};
         SP <= 16'h0100;
         oldXF <= 1'b1;
      end
      else
      begin
         // XCE: Force SP high=$01, X/Y high=0 when involving emulation mode.
         // P[0]=carry, P[8]=emulation BEFORE the swap. After XCE: new_E=old_C, new_C=old_E.
         // Force when: entering emulation (P[0]=1), OR leaving emulation (P[8]=1, SP was
         // constrained to 0x01xx). Only skip when both=0 (native with C=0, stays native).
         if (EN && IR == 8'hFB & (P[0] == 1'b1 | P[8] == 1'b1) & MC.LOAD_P == 3'b101)
         begin
            X[15:8] <= 8'h00;
            Y[15:8] <= 8'h00;
            SP[15:8] <= 8'h01;
            oldXF <= 1'b1;
         end
         else if (EN == 1'b1)
         begin
            if (MC.LOAD_AXY == 3'b110)
            begin
               if (MC.BYTE_SEL[1] == 1'b1 & XF == 1'b0 & EF == 1'b0)
               begin
                  X[15:8] <= AluR[15:8];
                  X[7:0] <= AluR[7:0];
               end
               else if (MC.BYTE_SEL[0] == 1'b1 & (XF == 1'b1 | EF == 1'b1))
               begin
                  X[7:0] <= AluR[7:0];
                  X[15:8] <= 8'h00;
               end
            end
            if (MC.LOAD_AXY == 3'b111)
            begin
               if (MC.BYTE_SEL[1] == 1'b1 & XF == 1'b0 & EF == 1'b0)
               begin
                  Y[15:8] <= AluR[15:8];
                  Y[7:0] <= AluR[7:0];
               end
               else if (MC.BYTE_SEL[0] == 1'b1 & (XF == 1'b1 | EF == 1'b1))
               begin
                  Y[7:0] <= AluR[7:0];
                  Y[15:8] <= 8'h00;
               end
            end

            oldXF <= XF;
            if (EF == 1'b0 && ((XF && !oldXF) ||
                (MC.LOAD_P == 3'b011 && D_IN[4]) ||
                (MC.LOAD_P == 3'b110 && IR[5] && DR[4])))
            begin
               X[15:8] <= 8'h00;
               Y[15:8] <= 8'h00;
            end

            if (W65C02 && IsResetInterrupt && STATE == 0)
               SP <= 16'h01FF;
            else case (MC.LOAD_SP)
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
                     SP <= A;
                  else begin
                     SP[15:8] <= 8'h01;
                     SP <= {8'h01, A[7:0]};
                  end
               3'b101 :
                  if (EF == 1'b0)
                     SP <= X;
                  else begin
                     SP[15:8] <= 8'h01;
                     SP <= {8'h01, X[7:0]};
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
         P <= 9'b100110100;
      else
      begin
         if (EN && !decimal_operand)
            case (MC.LOAD_P)
               3'b000 :
                  P <= P;
               3'b001 :
                  begin
                     if (IR == 8'hAB)  // PLB - Set N and Z based on D_IN
                     begin
                        P[7] <= D_IN[7];  // N flag
                        P[1] <= (D_IN == 8'h00);  // Z flag
                     end
                     else if (IR == 8'h2B)  // PLD - Set N and Z based on 16-bit value from stack
                     begin
                        P[7] <= D_IN[7];  // N flag from high byte
                        P[1] <= ({D_IN, DR} == 16'h0000);  // Z flag
                     end
                     else if (IR == 8'hBA)  // TSX - Set N and Z based on SP value transferred to X
                     begin
                        if (XF == 1'b1 | EF == 1'b1)  // 8-bit X
                        begin
                           P[7] <= SP[7];  // N flag from low byte
                           P[1] <= (SP[7:0] == 8'h00);  // Z flag
                        end
                        else  // 16-bit X
                        begin
                           P[7] <= SP[15];  // N flag from high byte
                           P[1] <= (SP == 16'h0000);  // Z flag
                        end
                     end
                     else if ((MC.LOAD_AXY[1] == 1'b0 & MC.BYTE_SEL[0] == 1'b1 & (MF == 1'b1 | EF == 1'b1)) | (MC.LOAD_AXY[1] == 1'b1 & MC.BYTE_SEL[0] == 1'b1 & (XF == 1'b1 | EF == 1'b1)) | (MC.LOAD_AXY[1] == 1'b0 & MC.BYTE_SEL[1] == 1'b1 & (MF == 1'b0 & EF == 1'b0)) | (MC.LOAD_AXY[1] == 1'b1 & MC.BYTE_SEL[1] == 1'b1 & (XF == 1'b0 & EF == 1'b0)) | (MC.LOAD_AXY[1] == 1'b0 & MC.BYTE_SEL[1] == 1'b1 & w16 == 1'b1) | IR == 8'hEB | IR == 8'h5B)
                     begin
                        P[1:0] <= {ZO, CO};
                        P[7:6] <= {SO, VO};
                     end
                  end
               3'b010 :
                  begin
                     P[2] <= 1'b1;
                     P[3] <= 1'b0;
                  end
               3'b011 :
                  begin
                     P[7:6] <= D_IN[7:6];
                     P[5] <= D_IN[5] | EF;
                     P[4] <= !W65C02 && (D_IN[4] | EF);
                     P[3:0] <= D_IN[3:0];
                  end
               3'b100 :
                  case (IR[7:6])
                     2'b00 :
                        P[0] <= IR[5];
                     2'b01 :
                        P[2] <= IR[5];
                     2'b10 :
                        P[6] <= 1'b0;
                     2'b11 :
                        P[3] <= IR[5];
                     default :
                        ;
                  endcase
               3'b101 :
                  begin
                     P[8] <= P[0];
                     P[0] <= P[8];
                     if (P[0] == 1'b1)
                     begin
                        P[4] <= 1'b1;
                        P[5] <= 1'b1;
                     end
                  end
               3'b110 :
                  case (IR[5])
                     1'b1 :
                        P[7:0] <= P[7:0] | ({DR[7:6], (DR[5] & (~EF)), (DR[4] & (~EF)), DR[3:0]});
                     1'b0 :
                        P[7:0] <= P[7:0] & ((~({DR[7:6], (DR[5] & (~EF)), (DR[4] & (~EF)), DR[3:0]})));
                     default :
                        ;
                  endcase
               3'b111 :
                  P[1] <= ZO;
               default :
                  ;
            endcase

            if (EN && W65C02 && IsResetInterrupt && STATE == 0) P[4] <= 1'b0;
            if (EN && decimal_commit) begin
               {P[7],P[6],P[1],P[0]} <= {decimal_byte[7], T[9], decimal_byte == 0, T[8]};
            end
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
            if (!(W65C02 && ((IR == 8'h20 && STATE >= 2 && STATE <= 4) ||
                             (IR == 8'h6C && STATE == 4))))
               DR <= FOLD_ADDRESS ? AHEAD_DATA : D_IN;

            if (decimal_operand)
               T <= {5'd0,extra_sbc_borrow,VO,CO,AluR[7:0]};
            else case (MC.LOAD_T)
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

   wire [7:0] bit_mask = 8'b1 << IR[6:4];
   wire bit_write = W65C02 && IR[3:0] == 4'h7 && bus_mc.OUT_BUS == 3'b111;
   assign D_OUT = bit_write ? (IR[7] ? T[7:0] | bit_mask : T[7:0] & ~bit_mask) :
                  (bus_mc.OUT_BUS == 3'b001) ? {P[7], P[6], (P[5] | EF), ( EF ? ~GotInterrupt : P[4] ), P[3:0]} :
                  (bus_mc.OUT_BUS == 3'b010 & bus_mc.BYTE_SEL[1] == 1'b1) ? PC[15:8] :
                  (bus_mc.OUT_BUS == 3'b010 & bus_mc.BYTE_SEL[1] == 1'b0) ? PC[7:0] :
                  (bus_mc.OUT_BUS == 3'b011 & bus_mc.BYTE_SEL[1] == 1'b1) ? AA[15:8] :
                  (bus_mc.OUT_BUS == 3'b011 & bus_mc.BYTE_SEL[1] == 1'b0) ? AA[7:0] :
                  (bus_mc.OUT_BUS == 3'b100) ? PBR :
                  (bus_mc.OUT_BUS == 3'b101 & bus_mc.BYTE_SEL[1] == 1'b1) ? bus_sb[15:8] :
                  (bus_mc.OUT_BUS == 3'b101 & bus_mc.BYTE_SEL[1] == 1'b0) ? bus_sb[7:0] :
                  (bus_mc.OUT_BUS == 3'b110) ? DR :
                  8'h00;


   // Write enable is active-low when OUT_BUS drives data onto the bus.
   // Do not gate writes on reset/interrupt state here; microcode controls sequencing.
   always @* begin
      WE = 1'b1;
      if (bus_mc.OUT_BUS != 3'b000 && !(W65C02 && IsResetInterrupt))
         WE = 1'b0;
   end

   // Track emulation-mode stack behavior for 4'b1000 addressing
   always @(posedge CLK or negedge RST_N) begin
      if (!RST_N) begin
         EmuSPWrap <= 1'b0;
         EmuStackSeqActive <= 1'b0;
         EmuSPZeroAtStart <= 1'b0;
         EmuSPFFAtStart <= 1'b0;
         PLD_SeqActive <= 1'b0;
         PLD_SP0 <= 8'h00;
         PLD_Addr0_Valid <= 1'b0;
         PLD_Addr0 <= 16'h0000;
         PERPEI_SeqActive <= 1'b0;
         PERPEI_FirstDone <= 1'b0;
         JSRL_SeqActive <= 1'b0;
         JSRL_WrapFF <= 1'b0;
         RTL_SeqActive <= 1'b0;
         RTL_BaseAddr <= 16'h0000;
         RTL_Offset <= 2'b00;
         RTL_WrapFF <= 1'b0;
         RTL_SPW0 <= 8'h00;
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
            PLD_SeqActive <= 1'b0;
            PLD_Addr0_Valid <= 1'b0;
            PLD_Low0 <= 8'h00;
            PLD_FirstCarry <= 1'b0;
         PERPEI_SeqActive <= 1'b0;
         PERPEI_FirstDone <= 1'b0;
         RTL_SeqActive <= 1'b0;
         RTL_BaseAddr <= 16'h0000;
         RTL_Offset <= 2'b00;
         PLD_WrapFF_Latched <= 1'b0;
            JSRL_SeqActive <= 1'b0;
            JSRL_WrapFF <= 1'b0;
         end else if (EF == 1'b1 && MC.ADDR_BUS == 4'b1000 && EmuStackSeqActive == 1'b0) begin
            EmuStackSeqActive <= 1'b1;
            EmuSPZeroAtStart <= (SPW[7:0] == 8'h00);
            EmuSPFFAtStart <= (SPW[7:0] == 8'hFF);
            // For RTL (6B), capture original SP low for carry computation
            if (IR == 8'h6B)
              RTL_SPW0 <= SPW[7:0];
         end

         // Latch SP low at first PLD stack read in this instruction
         if (EF == 1'b1 && IR == 8'h2B && MC.ADDR_BUS == 4'b1000 && MC.OUT_BUS == 3'b000 && PLD_SeqActive == 1'b0) begin
            PLD_SeqActive <= 1'b1;
            PLD_SP0 <= SP[7:0];
            PLD_SPW0 <= SPW[7:0];
            PLD_Low0 <= (SPW[7:0] + 8'h01);
            PLD_FirstCarry <= (SPW[7:0] == 8'hFF);
            PLD_Addr0_Valid <= 1'b1; // reuse as have low0
            // If this cycle increments SP from 0xFF->0x00, second read should use page 0x02
            PLD_WrapFF_Latched <= ((MC.LOAD_SP == 3'b110 || MC.LOAD_SP == 3'b111) && (SP[7:0] == 8'hFF));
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
               RTL_SPW0 <= SPW[7:0];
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
         // Sample NMI at fabric speed so a pulse during that wait survives.
         OLD_NMI_N <= NMI_N;
         if (W65C02 && ((w65_irq_fetch && EN) || w65_wake_vector))
            NMI_SYNC <= 1'b0;
         else if (!IsResetInterrupt && !NMI_N && OLD_NMI_N)
            NMI_SYNC <= 1'b1;
         else if (!W65C02 && LAST_CYCLE && EN)
            NMI_SYNC <= 1'b0;

         if (RDY_IN && CE && !IsResetInterrupt)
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

            if (W65C02) begin
               if ((w65_irq_fetch && EN) || w65_wake_vector) begin
                  GotInterrupt <= 1'b1;
                  IsNMIInterrupt <= w65_nmi;
                  IsIRQInterrupt <= !w65_nmi;
               end else if (LAST_CYCLE && EN) begin
                  GotInterrupt <= 1'b0;
                  IsResetInterrupt <= 1'b0;
                  IsNMIInterrupt <= 1'b0;
                  IsIRQInterrupt <= 1'b0;
               end
            end else if (LAST_CYCLE == 1'b1 & EN == 1'b1)
            begin
               if (GotInterrupt == 1'b0)
               begin
                  GotInterrupt <= (IRQ_ACTIVE & (~P[2])) | NMI_ACTIVE;

                  // Debug: Track interrupt decisions
                  if ((IRQ_ACTIVE & (~P[2])) | NMI_ACTIVE) begin
                     //$display("INTERRUPT_CHECK: %02x:%04x LAST_CYCLE, setting GotInterrupt=1 (IRQ_ACTIVE=%d P[2]=%d NMI_ACTIVE=%d) IR=%02x STATE=%d", PBR, PC, IRQ_ACTIVE, P[2], NMI_ACTIVE, IR, STATE);
                  end
                  else if (IRQ_ACTIVE & P[2]) begin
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
               IsIRQInterrupt <= IRQ_ACTIVE & (~P[2]);
            end
         end
      end

   assign IsBRKInterrupt = (IR == 8'h00) ? 1'b1 :
                           1'b0;
   assign IsCOPInterrupt = (!W65C02 && IR == 8'h02) ? 1'b1 :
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
            // A 65C02 can accept the falling NMI edge on this clock.
            // Clear WAI on the very edge that starts its vector sequence.
            if (WAIExec && ((W65C02 ? w65_nmi : NMI_SYNC) || !IRQ_N || !ABORT_N))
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
      ADDR_INC = { 14'b0, bus_mc.ADDR_INC[1:0] };
      sp_inc9 = 9'((SP + ADDR_INC) & 16'h01FF);
      case (bus_mc.ADDR_BUS)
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
            if (EF == 1'b0 || bus_mc.ADDR_BUS[2] == 1'b0 || D[7:0] != 8'h00)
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
               if (bus_mc.OUT_BUS == 3'b000) begin
                  // Reads: for PLD, special handling; otherwise force stack page to 0x01xx in emulation
                  if (IR == 8'h2B) begin
                      // PLD reads: first read uses SP+inc; second read uses prev addr + 1
                      if (PLD_Addr0_Valid == 1'b1)
                        begin
                          // Second byte: base on original SPW
                          logic [8:0] sum2low;
                          logic [8:0] sum2car;
                          sum2low = {1'b0, PLD_Low0} + 9'd1;
                          sum2car = {1'b0, PLD_SPW0} + 9'd2;
                          ADDR_BUS = {8'h00, (8'h01 + {7'b0, sum2car[8]}), sum2low[7:0]};
                        end
                      else begin
                          // First byte: low0 = (previous SP low + 1); page += 1 if previous SP low was 0xFF
                          logic [8:0] sum1;
                          sum1 = {1'b0, SPW[7:0]} + 9'd1;
                          ADDR_BUS = {8'h00, (8'h01 + {7'b0, (SPW[7:0] == 8'hFF)}), sum1[7:0]};
                      end
                  end else if (IR == 8'h6B) begin
                     // RTL reads: low byte from current SP (post-increment per microcode)
                     // Page determined by carry of (SPW.low + 1 + offset)
                     begin
                       logic [1:0] off;
                       logic [8:0] sum9;
                       off = RTL_SeqActive ? (RTL_Offset + 2'b01) : 2'b00; // effective offsets: 0,1,2
                       sum9 = {1'b0, (RTL_SeqActive ? RTL_SPW0 : SPW[7:0])} + 9'd1 + {7'b0, off};
                       ADDR_BUS = {8'h00, (8'h01 + {7'b0, sum9[8]}), SP[7:0]};
                     end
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
                  if (IR == 8'h22 && bus_mc.OUT_BUS == 3'b010) begin
                     // First PC-byte push decides wrap (SP low==FF) and latches JSRL_WrapFF; second uses latched value
                     logic useWrap;
                     useWrap = (JSRL_WrapFF | (SP[7:0] == 8'hFF));
                     ADDR_BUS = {8'h00, (useWrap ? 8'h00 : 8'h01), SP[7:0]};
                  end else if (bus_mc.OUT_BUS == 3'b100) begin
                     ADDR_BUS = {8'h00, 8'h01, SP[7:0]};
                  end else if (bus_mc.BYTE_SEL[1] == 1'b1) begin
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
                  ADDR_BUS[3:0] = {3'b110, bus_mc.ADDR_INC[0]};
               else if (IsABORTInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b100, bus_mc.ADDR_INC[0]};
               else if (IsNMIInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b101, bus_mc.ADDR_INC[0]};
               else if (IsIRQInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b111, bus_mc.ADDR_INC[0]};
               else if (IsCOPInterrupt == 1'b1)
                  ADDR_BUS[3:0] = {3'b010, bus_mc.ADDR_INC[0]};
               else
                  ADDR_BUS[3:0] = {EF, 2'b11, bus_mc.ADDR_INC[0]};
            end
         default :
            ADDR_BUS = 24'h000000;
      endcase

      // Final emulation-mode overrides for known stack-push opcodes
      if (EF == 1'b1) begin
         // BRK/COP: all push cycles go to page 0x01xx
         if ((IR == 8'h00 || IR == 8'h02) && bus_mc.OUT_BUS != 3'b000 && bus_mc.ADDR_BUS != 4'b1111)
            ADDR_BUS = {8'h00, {8'h01, SP[7:0]} + ADDR_INC};
         // PHD handled above in 4'b1000 branch with wrap-aware low byte behavior
         // PER and PEI handled above in 4'b0101 branch with proper byte-order handling
      end
   end
   /* verilator lint_on LATCH */

   logic [15:0] previous_address;
   always_ff @(posedge CLK) if (EN)
      previous_address <= A_OUT[15:0];
   wire repeat_branch_read = bit_branch && STATE == 6;
   wire cross_read = (IR == 8'h80 || IR[4:0] == 5'h10) && STATE == 3;
   wire indexed_dummy = bus_mc.VA == 0 && bus_mc.ADDR_CTRL == 8'h04;
   wire zp_dummy = bus_mc.VA == 0 && bus_mc.ADDR_CTRL == 8'h90;
   wire stack_dummy = bus_mc.VA == 0 && bus_mc.LOAD_SP == 3'b001 && STATE == 2;
   logic [15:0] w65_address;
   always_comb begin
      w65_address = ADDR_BUS[15:0];
      if (STATE == 9)
         w65_address = IR == 8'h69 ? 16'h007F : IR == 8'hE9 ? 16'h0000 : previous_address;
      else if (IR == 8'h6C && STATE == 4)
         w65_address = {AA[15:8],AA[7:0] + 8'd1};
      else if (repeat_branch_read || (bus_mc.VA == 0 && bus_mc.LOAD_T == 2'b10))
         w65_address = previous_address;
      else if (cross_read)
         w65_address = {previous_address[15:8], PC[7:0]};
      else if (zp_dummy)
         w65_address = {8'd0, DX[7:0]};
      else if (indexed_dummy && (!(IR == 8'h99 || IR == 8'h9D) || index_carried))
         w65_address = IR == 8'h7C ? PC - 16'd2 : PC - 16'd1;
      else if (stack_dummy)
         w65_address = {8'h01, SP[7:0]};
      else if (IR == 8'h60 && STATE == 5)
         w65_address = PC;
      else if (bus_mc.ADDR_BUS == 4'b0011)
         w65_address = {8'd0,ADDR_BUS[7:0]};
   end
   assign A_OUT = W65C02 ? {8'd0,w65_address} : ADDR_BUS;
   // Start the low-page RAM lookup alongside the full bus address. The
   // controller compares all nine index bits and the bank before use.
   // Incremented addresses and special stack wraps can take the demand path.
   assign LOW_LOOKUP_ADDR = low_address_source[1] ? {EF | SP[8], SP[7:0]} :
                            low_address_source[0] ? DX[8:0] : AA[8:0];
   assign DEBUG_PC = PC;
   // This address-mux selection drives {PBR, PC}. A read also
   // excludes the emulation-mode stack write override above.
   assign BANK0_PC_READ = bus_mc.ADDR_BUS == 4'b0000 && bus_mc.OUT_BUS == 3'b000 && PBR == 0 &&
                          (!W65C02 || bus_mc.VA[0]);
   assign BUS_ACTIVE = ~(WAIExec | STPExec);
   assign BANK0_OPCODE = STATE == 0 && !hardware_interrupt && PBR == 0 && BUS_ACTIVE;

   logic twoCls;

   always @*
   begin: xhdl1
      logic           rmw;
      logic           softInt;
      if (IR == 8'h06 | IR == 8'h0E | IR == 8'h16 | IR == 8'h1E | IR == 8'hC6 | IR == 8'hCE | IR == 8'hD6 | IR == 8'hDE | IR == 8'hE6 | IR == 8'hEE | IR == 8'hF6 | IR == 8'hFE | IR == 8'h46 | IR == 8'h4E | IR == 8'h56 | IR == 8'h5E | IR == 8'h26 | IR == 8'h2E | IR == 8'h36 | IR == 8'h3E | IR == 8'h66 | IR == 8'h6E | IR == 8'h76 | IR == 8'h7E | IR == 8'h14 | IR == 8'h1C | IR == 8'h04 | IR == 8'h0C)
         rmw = 1'b1;
      else
         rmw = 1'b0;

      if (bus_mc.ADDR_BUS == 4'b1111)
         VPB = 1'b0;
      else
         VPB = 1'b1;

      I_FLAG = P[2];

      if ((bus_mc.ADDR_BUS == 4'b0001 | bus_mc.ADDR_BUS == 4'b0011 | bus_mc.ADDR_BUS == 4'b0111) & rmw == 1'b1)
         MLB = 1'b0;
      else
         MLB = 1'b1;

      // In state 1 neither increment can wrap. Only these three
      // microcode controls can end the instruction on this clock.
      twoCls = STATE == 4'd1 && bus_mc.VA == 2'b00 &&
               ((bus_mc.STATE_CTRL == 3'b010 && !(IsBranchCycle1 && JumpTaken)) ||
                (bus_mc.STATE_CTRL == 3'b011 && (JumpNoOverflow || !EF)) ||
                (bus_mc.STATE_CTRL == 3'b100 && (EF || (bus_mc.LOAD_AXY[1] ? XF : MF))));

      if ((IsBRKInterrupt == 1'b1 | IsCOPInterrupt == 1'b1) & STATE == 1 & GotInterrupt == 1'b0)
         softInt = 1'b1;
      else
         softInt = 1'b0;

      VDA = bus_mc.VA[1];
      VPA = bus_mc.VA[0] | (twoCls & ((IRQ_ACTIVE & (~P[2])) | NMI_ACTIVE)) | softInt;
      // twoCls requires VA=00, so its branch and IRQ logic has no bearing
      // on a data-only cycle. Keep it out of the memory input selector.
      DATA_ONLY = bus_mc.VA == 2'b10 && !softInt;
      if (W65C02) begin
         // Every stock 65C02 cycle drives a read or a write. Keep SYNC
         // confined to opcode fetches. WAI/STP idle is gated by BUS_ACTIVE.
         VPA = bus_mc.VA[0] && !(IsResetInterrupt && STATE == 0);
         VDA = !VPA || STATE == 0;
         DATA_ONLY = !VPA;
         MLB = !((rmw && (bus_mc.LOAD_T == 2'b10 || !WE)) ||
                 (IR[3:0] == 4'h7 && (STATE == 3 || STATE == 4)));
      end
   end

   assign RDY_OUT = EN;

`ifndef SYNTHESIS
   always @(posedge CLK) if (RST_N)
      assert (DATA_ONLY === (VDA && !VPA)) else $fatal(1, "Data cycle disagrees with VDA/VPA");
   // Only the block-move loop decrements PC. It subtracts one from A
   // and repeats while the original 16-bit count was nonzero.
   always @(posedge CLK) if (RST_N && EN && MC.LOAD_PC == 3'b111)
      assert ((IR == 8'h44 || IR == 8'h54) && CO == (|A))
         else $fatal(1, "Block-move repeat disagrees with the ALU carry");
   always @(posedge CLK)
      if (RST_N && EN && !W65C02)
         assert (twoCls == (LAST_CYCLE && STATE == 4'd1 && MC.VA == 2'b00))
            else $fatal(1, "two-cycle interrupt bus status disagrees with the microcode");
`endif

endmodule
