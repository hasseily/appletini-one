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
module AddrGen #(parameter bit PIPELINED = 0)
  (
   input               CLK,
   input               RST_N,
   input               EN,
   input               prepare,
   input [1:0]         index_ctrl,
   input [7:0]         index_addr_ctrl,
   input [2:0]         LOAD_PC,
   input [2:0]         bus_load_pc,
   input               PCDec,
   input               GotInterrupt,
   input [7:0]         ADDR_CTRL,
   input [1:0]         IND_CTRL,
   input [7:0]         D_IN,
   input [15:0]        X,
   input [15:0]        Y,
   input [15:0]        D,
   input [15:0]        S,
   input [15:0]        T,
   input [7:0]         DR,
   input [7:0]         DBR,
   input               e6502,
   output logic [15:0] PC,
   output logic [16:0] AA,
   output logic [7:0]  AB,
   output logic [15:0] DX,
   output logic        AALCarry,
   output wire         index_carried,
   output logic        JumpNoOfl,
   input logic         fold_address,
   input logic         fold_dbr,
   input logic         fold_direct,
   input logic [7:0]   operand_low
   );

  logic [7:0]          AAL;
  logic [7:0]          AAH;
  logic [7:0]          DL;
  logic [7:0]          DH;
  logic                SavedCarry;
  logic                AAHCarry;

  logic [8:0]          NewAAL;
  logic [8:0]          NewAAH;
  logic [8:0]          NewAAHWithCarry;
  logic [8:0]          NewDL;
  logic [15:0]         InnerDS;

  logic [15:0]         PCr;
  logic [15:0]         NextPC;
  logic [15:0]         NewPCWithOffset;
  logic [15:0]         NewPCWithOffset16;
  logic [15:0]         PCOffset;

  logic [2:0]          AALCtrl;
  logic [2:0]          AAHCtrl;
  logic [1:0]          ABSCtrl;

   assign NewPCWithOffset16 = (PCr + PCOffset);
   assign NewPCWithOffset = PCr + { {8{DR[7]}}, DR };

  always_comb begin
    case (LOAD_PC)
      3'b000 :
        NextPC = PCr;
      3'b001 :
        if (GotInterrupt == 1'b0)
          NextPC = (PCr + 16'd1);
        else
          NextPC = PCr;
      3'b010 :
        NextPC = {D_IN, DR};
      3'b011 :
        NextPC = NewPCWithOffset16;
      3'b100 :
        NextPC = NewPCWithOffset;
      3'b101 :
        NextPC = NewPCWithOffset16;
      3'b110 :
        NextPC = {AAH, AAL};
      3'b111 :
        if (PCDec == 1'b1)
          NextPC = (PCr - 16'd3);
        else
          NextPC = PCr;
      default :
        NextPC = PCr;
    endcase
  end

   always @(posedge CLK, negedge RST_N)
   begin
      if (RST_N == 1'b0)
      begin
         PCr <= 16'b0;
         PCOffset <= 16'b0;
      end
      else
      begin
         if (EN == 1'b1)
         begin
            PCOffset <= fold_address ? {operand_low, D_IN} : {D_IN, DR};
            PCr <= fold_address ? PCr + 16'd2 : NextPC;
         end
      end
   end

   assign JumpNoOfl = ((~(PCr[8] ^ NewPCWithOffset[8]))) & (bus_load_pc == 3'b100);

   assign AALCtrl = ADDR_CTRL[7:5];
   assign AAHCtrl = ADDR_CTRL[4:2];
   assign ABSCtrl = ADDR_CTRL[1:0];


   wire [15:0] index_value = index_ctrl[0] ? Y : X;
   wire [7:0] low_base = index_addr_ctrl[7] ? DL : AAL;
   wire [7:0] high_base = index_addr_ctrl[4] ? DH : AAH;
   wire [8:0] indexed_low = {1'b0, index_value[7:0]} +
                            {1'b0, (index_ctrl[1] ? 8'd0 : low_base)};
   wire [8:0] indexed_high = {1'b0, index_value[15:8]} +
                             {1'b0, (index_ctrl[1] ? 8'd0 : high_base)};
   wire carry_to_high = !index_ctrl[1] && index_addr_ctrl[4] &&
                        !(e6502 && D[7:0] == 0) && indexed_low[8];
   logic [8:0] high_sum;
   logic low_carry;

   // Prepare both byte sums in parallel. The high address register uses
   // SavedCarry for AAHCtrl=001, or the low sum's carry for indexed DH.
   if (PIPELINED) begin : index_stage
      always_ff @(posedge CLK) if (prepare) begin
         NewAAL <= indexed_low;
         high_sum <= indexed_high;
         low_carry <= carry_to_high;
      end
   end else begin
      assign NewAAL = indexed_low;
      assign high_sum = indexed_high;
      assign low_carry = carry_to_high;
   end
   assign NewAAH = high_sum + {8'd0, low_carry};
   assign NewAAHWithCarry = high_sum + {8'd0, SavedCarry};

   assign InnerDS = (ABSCtrl == 2'b11 & (AALCtrl[2] == 1'b1 | AAHCtrl[2] == 1'b1)) ?
                    (e6502 == 1'b1 ? {8'h01, S[7:0]} : S) : D;

   assign NewDL = {1'b0, InnerDS[7:0]} + {1'b0, D_IN};

   always @(posedge CLK or negedge RST_N)
      if (RST_N == 1'b0)
      begin
         AAL <= 8'd0;
         AAH <= 8'd0;
         AB <= 8'd0;
         DL <= 8'd0;
         DH <= 8'd0;
         AAHCarry <= 1'b0;
         SavedCarry <= 1'b0;
      end
      else
      begin
         if (EN == 1'b1)
         begin
            case (AALCtrl)
               3'b000 :
                  begin
                     if (IND_CTRL[1] == 1'b1)
                        AAL <= NewAAL[7:0];
                     SavedCarry <= 1'b0;
                  end
               3'b001 :
                  begin
                     AAL <= NewAAL[7:0];
                     SavedCarry <= NewAAL[8];
                  end
               3'b010 :
                  begin
                     AAL <= D_IN;
                     SavedCarry <= 1'b0;
                  end
               3'b011 :
                  begin
                     AAL <= NewPCWithOffset16[7:0];
                     SavedCarry <= 1'b0;
                  end
               3'b100 :
                  begin
                     DL <= NewAAL[7:0];
                     SavedCarry <= NewAAL[8];
                  end
               3'b101 :
                  begin
                     DL <= NewDL[7:0];
                     SavedCarry <= NewDL[8];
                  end
               3'b111 :
                  ;
               default :
                  ;
            endcase

            case (AAHCtrl)
               3'b000 :
                  if (IND_CTRL[1] == 1'b1)
                  begin
                     AAH <= NewAAH[7:0];
                     AAHCarry <= 1'b0;
                  end
               3'b001 :
                  begin
                     AAH <= NewAAHWithCarry[7:0];
                     AAHCarry <= NewAAHWithCarry[8];
                  end
               3'b010 :
                  begin
                     AAH <= D_IN;
                     AAHCarry <= 1'b0;
                  end
               3'b011 :
                  begin
                     AAH <= NewPCWithOffset16[15:8];
                     AAHCarry <= 1'b0;
                  end
               3'b100 :
                  begin
                     DH <= NewAAH[7:0];
                     AAHCarry <= 1'b0;
                  end
               3'b101 :
                  begin
                     DH <= InnerDS[15:8];
                     AAHCarry <= 1'b0;
                  end
               3'b110 :
                  begin
                     DH <= (DH + ({7'b0000000, SavedCarry}));
                     AAHCarry <= 1'b0;
                  end
               3'b111 :
                  ;
               default :
                  ;
            endcase

            case (ABSCtrl)
               2'b00 :
                  ;
               2'b01 :
                  AB <= D_IN;
               2'b11 :
                  if (AALCtrl[2] == 1'b0 & AAHCtrl[2] == 1'b0)
                     AB <= DBR;
               // The microcode table never selects 10. Building a
               // bank increment here extends the indexed-address carry
               // chain through a second adder on every CPU clock.
               default :
                  ;
            endcase
            if (fold_address) begin
               if (fold_direct) begin
                  // With aligned D the add of the operand has no carry.
                  DL <= operand_low;
                  DH <= D[15:8];
                  AAHCarry <= 1'b0;
               end else begin
                  AAL <= operand_low;
                  if (fold_dbr) AB <= DBR;
               end
            end
         end
      end

   assign AALCarry = indexed_low[8];
   assign index_carried = SavedCarry;
   assign AA = {AAHCarry, AAH, AAL};
   assign DX = {DH, DL};
   assign PC = PCr;

endmodule
