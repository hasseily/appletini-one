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

module ALU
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
  logic                CIIn;
  logic                ADDIn;
  logic                BCDIn;

  logic [15:0]         AddR;
  logic                AddCO;
  logic                AddVO;
  logic                AddZO;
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

  // Every arithmetic microinstruction uses the unshifted operand. Its
  // carry input is P.C for ADC/SBC and one for compare.
  assign CIIn = CI | ~CTRL.secOp[0];
  assign ADDIn = ~CTRL.secOp[2];
  assign BCDIn = BCD & CTRL.secOp[0];


  AddSubBCD AddSub
    (
     .A    (L),
     .B    (R),
     .CI   (CIIn),
     .ADD  (ADDIn),
     .BCD  (BCDIn),
     .w16  (w16),
     .S    (AddR),
     .CO   (AddCO),
     .VO   (AddVO),
     .ZO   (AddZO)
     );

  always_comb begin : xhdl0
    case (CTRL.secOp)
      3'b000 :
        begin
          CO = CR;
          Result8 = L[7:0] | R[7:0];
          Result16 = L | R;
        end
      3'b001 :
        begin
          CO = CR;
          Result8 = L[7:0] & R[7:0];
          Result16 = L & R;
        end
      3'b010 :
        begin
          CO = CR;
          Result8 = L[7:0] ^ R[7:0];
          Result16 = L ^ R;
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
              Result8 = R[7:0] & ((~L[7:0]));
              Result16 = R & ((~L));
            end
          else
            begin
              Result8 = R[7:0] | L[7:0];
              Result16 = R | L;
            end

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
                VO = R[6];
                SO = R[7];
              end
            else
              begin
                VO = R[14];
                SO = R[15];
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

  // ALU_TAB uses an unmodified R for the binary operations. Test the
  // operands in parallel with the result. INC/DEC can determine Z before
  // the carry propagates through the result word.
  wire r_zero_after_inc = (&R[7:0]) && (!w16 || (&R[15:8]));
  wire r_zero_after_dec = (R[7:0] == 8'd1) && (!w16 || R[15:8] == 8'd0);
  always_comb begin
    case (CTRL.secOp)
      3'b000: ZO = ((L[7:0] | R[7:0]) == 0) && (!w16 || ((L[15:8] | R[15:8]) == 0));
      3'b001, 3'b101: ZO = ((L[7:0] & R[7:0]) == 0) && (!w16 || ((L[15:8] & R[15:8]) == 0));
      3'b010: ZO = (L[7:0] == R[7:0]) && (!w16 || L[15:8] == R[15:8]);
      3'b100: begin
        case (CTRL.fstOp)
          3'b110: ZO = r_zero_after_dec;
          3'b111: ZO = r_zero_after_inc;
          default: ZO = w16 ? (IntR16 == 0) : (IntR8 == 0);
        endcase
      end
      3'b110: ZO = (L[7:0] == R[7:0]) && (!w16 || L[15:8] == R[15:8]);
      default: ZO = AddZO;
    endcase
  end

  assign RES = (w16 == 1'b0) ? {8'h00, Result8} :
               Result16;
  assign IntR = (w16 == 1'b0) ? {8'h00, IntR8} :
                IntR16;

endmodule
