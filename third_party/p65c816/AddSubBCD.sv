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
// Multitini port, 2026-10-14: reproduced by scripts/port_apple_iigs_core.py.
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
   output        ZO,
   output        VO
   );

   wire [15:0] operand = B ^ {16{~ADD}};
   wire [3:0] generate_carry, propagate_carry, decimal_carry, decimal_equal;
   wire [4:0] carry;
   wire [3:0] overflow, digit_zero;
   assign carry[0] = CI;
   genvar digit;
   for (digit=0; digit<4; digit=digit+1) begin : digits
      wire [3:0] a = A[digit*4+:4];
      wire [3:0] b = B[digit*4+:4];
      wire [3:0] z = operand[digit*4+:4];
      // Four-input pair comparisons generate the decimal carry in parallel
      // for each digit, including invalid packed BCD inputs.
      wire [2:0] high_pair = {1'b0,a[3:2]} + {1'b0,b[3:2]};
      wire [2:0] low_pair  = {1'b0,a[1:0]} + {1'b0,b[1:0]};
      assign decimal_carry[digit] = (high_pair >= 3) ||
          (high_pair == 2 && low_pair >= 2) || (high_pair == 1 && low_pair >= 6);
      assign decimal_equal[digit] = (high_pair == 2 && low_pair == 1) ||
          (high_pair == 1 && low_pair == 5);
      assign generate_carry[digit] = (BCD && ADD) ? decimal_carry[digit] : (a > ~z);
      assign propagate_carry[digit] = (BCD && ADD) ? decimal_equal[digit] : (&(a ^ z));
      // Correct both local sums while the preceding digits resolve carry.
      wire [3:0] sum0 = a + z;
      wire [3:0] sum1 = a + z + 4'd1;
      wire correction0 = BCD && (generate_carry[digit] == ADD);
      wire correction1 = BCD && ((generate_carry[digit] || propagate_carry[digit]) == ADD);
      wire [3:0] bias = ADD ? 4'd6 : 4'd10;
      (* keep="true" *) wire [3:0] result0 = correction0 ? sum0 + bias : sum0;
      (* keep="true" *) wire [3:0] result1 = correction1 ? sum1 + bias : sum1;
      assign S[digit*4+:4] = carry[digit] ? result1 : result0;
      wire [3:0] sum = carry[digit] ? sum1 : sum0;
      // With the incoming carry fixed, a binary zero digit has one
      // matching B. A decimal addition is zero at sums 0, 10 or 26.
      // Decimal subtraction is zero at raw sums 6 or 16 (A+~B+C).
      wire zero_c0_add = BCD ? ((a==0 && b==0) || b==(4'd10-a)) : (b==(4'd0-a));
      wire zero_c1_add = BCD ? (b==(4'd9-a)) : (b==~a);
      wire zero_c0_sub = BCD ? ((a!=0 && b==(a-4'd1)) || (a<=6 && b==(a+4'd9)))
                             : (b==(a-4'd1));
      wire zero_c1_sub = (b==a) || (BCD && a<=5 && b==(a+4'd10));
      wire zero_c0 = ADD ? zero_c0_add : zero_c0_sub;
      wire zero_c1 = ADD ? zero_c1_add : zero_c1_sub;
      assign digit_zero[digit] = carry[digit] ? zero_c1 : zero_c0;
      assign overflow[digit] = ~(a[3] ^ z[3]) & (a[3] ^ sum[3]);
   end
   // Group and digit carries do not depend on any digit's corrected sum.
   assign carry[1] = generate_carry[0] | (propagate_carry[0] & CI);
   assign carry[2] = generate_carry[1] | (propagate_carry[1] & generate_carry[0]) |
                     ((&propagate_carry[1:0]) & CI);
   assign carry[3] = generate_carry[2] | (propagate_carry[2] & carry[2]);
   assign carry[4] = generate_carry[3] | (propagate_carry[3] & generate_carry[2]) |
                     ((&propagate_carry[3:2]) & carry[2]);
   assign CO = w16 ? carry[4] : carry[2];
   assign ZO = (&digit_zero[1:0]) && (!w16 || (&digit_zero[3:2]));
   assign VO = w16 ? overflow[3] : overflow[1];
endmodule
