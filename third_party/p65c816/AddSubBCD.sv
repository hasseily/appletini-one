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
module AddSubBCD
  (
   input [15:0]  A,
   input [15:0]  B,
   input         CI,
   input         ADD,
   input         BCD,
   input         w16,
   output [15:0] S,
   output        CO,
   output        VO,
   output        ZO
   );

   // Both possible decimal corrections are local to a nibble. Computing
   // them in parallel removes the four serial correction paths from a
   // 16-bit ADC/SBC. The original digit cell defines invalid BCD behavior.
   wire [3:0] carry_zero, carry_one;
   wire [3:0] overflow_zero, overflow_one, overflow;
   wire [3:0] zero_digit;
   wire [4:0] carry;
   assign carry[0] = CI;

   for (genvar n = 0; n < 4; n++) begin : digit
      wire [3:0] sum_zero, sum_one;
      BCDAdder zero (.A(A[4*n +: 4]), .B(B[4*n +: 4]), .CI(1'b0),
                     .ADD(ADD), .BCD(BCD), .S(sum_zero),
                     .CO(carry_zero[n]), .VO(overflow_zero[n]));
      BCDAdder one  (.A(A[4*n +: 4]), .B(B[4*n +: 4]), .CI(1'b1),
                     .ADD(ADD), .BCD(BCD), .S(sum_one),
                     .CO(carry_one[n]), .VO(overflow_one[n]));
      assign carry[n+1] = carry_zero[n] | (carry_one[n] & carry[n]);
      assign S[4*n +: 4] = carry[n] ? sum_one : sum_zero;
      assign zero_digit[n] = carry[n] ? sum_one == 0 : sum_zero == 0;
      assign overflow[n] = carry[n] ? overflow_one[n] : overflow_zero[n];
   end
   assign VO = w16 ? overflow[3] : overflow[1];
   assign CO = w16 ? carry[4] : carry[2];
   assign ZO = (&zero_digit[1:0]) && (!w16 || (&zero_digit[3:2]));
endmodule
