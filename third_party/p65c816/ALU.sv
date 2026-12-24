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
module ALU #(parameter CPU_CONTROL_TABLE=0, FETCH_WRITEBACK=0)
  (
   input [15:0]        L,
   input [15:0]        R,
   input ALUCtrl_r     CTRL,
   input               w16,
   input               BCD,
   input               CI,
   input               VI,
   input               SI,
   output logic        CO,
   output logic        VO,
   output logic        SO,
   output logic        ZO,
   output logic [15:0] RES,
   output logic [15:0] IntR
   );

  logic [15:0]         IntR16;
  logic [7:0]          IntR8;
  logic                CR8;
  logic                CR16;
  logic                CR;
  logic                ZR;
  logic                CIIn;
  logic                ADDIn;
  logic                BCDIn;

  logic [15:0]         AddR;
  logic                AddCO;
  logic                AddVO, AddZO;
  logic [15:0]         Result16;
  logic [7:0]          Result8;

  always_comb begin
    CR8 = CI;
    CR16 = CI;
    case (CTRL.fstOp)
      3'b000:
        begin
          CR8 = R[7];
          CR16 = R[15];
          IntR8 = {R[6:0], 1'b0};
          IntR16 = {R[14:0], 1'b0};
        end
      3'b001 :
        begin
          CR8 = R[7];
          CR16 = R[15];
          IntR8 = {R[6:0], CI};
          IntR16 = {R[14:0], CI};
        end
      3'b010 :
        begin
          CR8 = R[0];
          CR16 = R[0];
          IntR8 = {1'b0, R[7:1]};
          IntR16 = {1'b0, R[15:1]};
        end
      3'b011 :
        begin
          CR8 = R[0];
          CR16 = R[0];
          IntR8 = {CI, R[7:1]};
          IntR16 = {CI, R[15:1]};
        end
      3'b100 :
        begin
          IntR8 = R[7:0];
          IntR16 = R;
        end
      3'b101 :
        begin
          IntR8 = R[15:8];
          IntR16 = {R[7:0], R[15:8]};
        end
      3'b110 :
        begin
          IntR8 = ((R[7:0]) - 8'd1);
          IntR16 = (R - 16'd1);
        end
      3'b111 :
        begin
          IntR8 = ((R[7:0]) + 8'd1);
          IntR16 = (R + 16'd1);
        end
    endcase
  end

  assign CR = (w16 == 1'b0) ? CR8 : CR16;

  assign CIIn = CR | ~CTRL.secOp[0];
  assign ADDIn = ~CTRL.secOp[2];
  assign BCDIn = BCD & CTRL.secOp[0];


  AddSubBCD AddSub
    (
     .A    (L),
     .B    (FETCH_WRITEBACK ? 16'd1 : R),
     .CI   (CIIn),
     .ADD  (ADDIn),
     .BCD  (BCDIn),
     .w16  (w16),
     .S    (AddR),
     .CO   (AddCO),
     .ZO   (AddZO),
     .VO   (AddVO)
     );

  // In the CPU table only the pass operation uses the shifter or
  // incrementer. Keep their carry chains out of the binary operations.
  wire [15:0] logic_r16 = CPU_CONTROL_TABLE ? R : IntR16;
  wire [7:0] logic_r8 = CPU_CONTROL_TABLE ? R[7:0] : IntR8;
  always_comb begin : xhdl0
    logic [7:0]     temp8;
    logic [15:0]    temp16;
    ZR = 1'b0;
    temp8 = 8'h00;
    temp16 = 16'h0000;
    case (CTRL.secOp)
      3'b000 :
        begin
          CO = CR;
          Result8 = L[7:0] | logic_r8;
          Result16 = L | logic_r16;
        end
      3'b001 :
        begin
          CO = CR;
          Result8 = L[7:0] & logic_r8;
          Result16 = L & logic_r16;
        end
      3'b010 :
        begin
          CO = CR;
          Result8 = L[7:0] ^ logic_r8;
          Result16 = L ^ logic_r16;
        end
      3'b011, 3'b110, 3'b111 :
        begin
          CO = AddCO;
          Result8 = AddR[7:0];
          Result16 = AddR;
        end
      3'b100 :
        begin
          CO = CR;
          Result8 = IntR8;
          Result16 = IntR16;
        end
      3'b101 :
        begin
          CO = CR;
          if (CTRL.fc == 1'b0)
            begin
              Result8 = logic_r8 & ((~L[7:0]));
              Result16 = logic_r16 & ((~L));
            end
          else
            begin
              Result8 = logic_r8 | L[7:0];
              Result16 = logic_r16 | L;
            end

          temp8 = logic_r8 & L[7:0];
          temp16 = logic_r16 & L;
          if ((temp8 == 8'h00 & w16 == 1'b0) | (temp16 == 16'h0000 & w16 == 1'b1))
            ZR = 1'b1;
        end
      default :
        begin
          // Default case for unused secOp values
          CO = CR;
          Result8 = 8'h00;
          Result16 = 16'h0000;
        end
    endcase
  end : xhdl0

  always_comb begin
    VO = VI;
    if (w16 == 1'b0)
      SO = Result8[7];
    else
      SO = Result16[15];
    case (CTRL.secOp)
      3'b001 :
        if (CTRL.fc == 1'b1)
          begin
            if (w16 == 1'b0)
              begin
                VO = logic_r8[6];
                SO = logic_r8[7];
              end
            else
              begin
                VO = logic_r16[14];
                SO = logic_r16[15];
              end
          end
      3'b011 :
        VO = AddVO;
      3'b101 :
        SO = SI;
      3'b111 :
        if (CTRL.fc == 1'b1)
          VO = AddVO;
      default :
        begin
          // Use default values already assigned (VO=VI, SO from Result)
        end
    endcase
  end

  // Generate flags beside the result mux. The fixed ALU control table uses
  // an unmodified R for all arithmetic and logic instructions. Only the
  // pass-through operation selects the shifter or incrementer.
  wire zero8 = (R[7:0] == 8'h00);
  wire upper_zero = (R[15:8] == 8'h00);
  logic unary_zero;
  always_comb begin
    case (CTRL.fstOp)
      3'b000, 3'b001: unary_zero =
          ((w16 ? R[14:0] : {8'h00,R[6:0]}) == 15'b0) && (!CTRL.fstOp[0] || !CI);
      3'b010, 3'b011: unary_zero =
          ((w16 ? R[15:1] : {8'h00,R[7:1]}) == 15'b0) && (!CTRL.fstOp[0] || !CI);
      3'b100: unary_zero = zero8 && (!w16 || upper_zero);
      3'b101: unary_zero = upper_zero && (!w16 || zero8);
      3'b110: unary_zero = R[7:0] == 8'h01 && (!w16 || upper_zero);
      3'b111: unary_zero = (&R[7:0]) && (!w16 || (&R[15:8]));
    endcase
    case (CTRL.secOp)
      3'b000: ZO = ((L[7:0] | R[7:0]) == 0) && (!w16 || ((L[15:8] | R[15:8]) == 0));
      3'b001, 3'b101: ZO = ((L[7:0] & R[7:0]) == 0) && (!w16 || ((L[15:8] & R[15:8]) == 0));
      3'b010: ZO = (L[7:0] == R[7:0]) && (!w16 || (L[15:8] == R[15:8]));
      3'b100: ZO = unary_zero;
      default: ZO = AddZO;
    endcase
    // Standalone ALU callers can combine an arbitrary first and second
    // operation. CPU microcode only transforms R for the pass operation.
    if (!CPU_CONTROL_TABLE && CTRL.fstOp!=3'b100 && CTRL.secOp!=3'b100)
      ZO = CTRL.secOp==3'b101 ? ZR : (w16 ? Result16==0 : Result8==0);
  end

  assign RES = (w16 == 1'b0) ? {8'h00, Result8} :
               Result16;
  assign IntR = (w16 == 1'b0) ? {8'h00, IntR8} :
                IntR16;

endmodule
