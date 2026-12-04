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
`ifndef _P65C816_PKG
`define _P65C816_PKG

package P65C816_pkg;
  typedef enum logic [3:0] {
    W65_COMMON, W65_NOP1, W65_IMM, W65_ZP, W65_ZPX, W65_ABS,
    W65_BIT_WRITE, W65_BIT_BRANCH, W65_JSR, W65_RTI, W65_JMP_IND, W65_DECIMAL
  } w65_group_t;

  function automatic w65_group_t w65_group(input logic [7:0] op);
    case (op[3:0])
      4'h7: return W65_BIT_WRITE;
      4'hF: return W65_BIT_BRANCH;
      4'h3: return W65_NOP1;
      4'hB: return (op == 8'hCB || op == 8'hDB) ? W65_COMMON : W65_NOP1;
      default: case (op)
        8'h20: return W65_JSR;
        8'h40: return W65_RTI;
        8'h6C: return W65_JMP_IND;
        8'h02,8'h22,8'h42,8'h62,8'h82,8'hC2,8'hE2: return W65_IMM;
        8'h44: return W65_ZP;
        8'h54,8'hD4,8'hF4: return W65_ZPX;
        8'h5C,8'hDC,8'hFC: return W65_ABS;
        default: return W65_COMMON;
      endcase
    endcase
  endfunction
  // These absolute and long addressing modes all fetch the low address
  // byte in state one. mcode checks the complete control word below.
  function automatic logic folds_address_byte(input logic [7:0] opcode);
    return opcode[3:0] == 4'hD || opcode[3:0] == 4'hF || opcode[4:0] == 5'h19;
  endfunction

  function automatic logic starts_in_dbr(input logic [7:0] opcode);
    return opcode[4:0] == 5'h1D || opcode[4:0] == 5'h19;
  endfunction

  function automatic logic folds_direct_page(input logic [7:0] opcode);
    return opcode[3:0] == 4'h1 || opcode[3:0] == 4'h5 ||
           opcode[3:0] == 4'h6 || opcode[3:0] == 4'h7 || opcode[4:0] == 5'h12;
  endfunction
  typedef struct packed {
    logic [2:0]  stateCtrl;
    logic [3:0]  addrBus;
    logic [1:0]  addrInc;
    logic [2:0]  loadP;
    logic [1:0]  loadT;
    logic [1:0]  muxCtrl;
    logic [7:0]  addrCtrl;
    logic [2:0]  loadPC;
    logic [2:0]  loadSP;
    logic [2:0]  regAXY;
    logic [1:0]  loadDKB;
    logic [5:0]  busCtrl;
    logic [4:0]  ALUCtrl;
    logic [1:0]  byteSel;
    logic [2:0]  outBus;
    logic [1:0]  va;
  } MicroInst_r;

  typedef struct packed {
    logic [2:0]  fstOp;
    logic [2:0]  secOp;
    logic        fc;
    logic        w16;
  } ALUCtrl_r;

  typedef struct packed {
    ALUCtrl_r    ALU_CTRL;
    logic [2:0]  STATE_CTRL;
    logic [3:0]  ADDR_BUS;
    logic [1:0]  ADDR_INC;
    logic [1:0]  IND_CTRL;
    logic [7:0]  ADDR_CTRL;
    logic [2:0]  LOAD_PC;
    logic [2:0]  LOAD_SP;
    logic [2:0]  LOAD_AXY;
    logic [2:0]  LOAD_P;
    logic [1:0]  LOAD_T;
    logic [1:0]  LOAD_DKB;
    logic [5:0]  BUS_CTRL;
    logic [1:0]  BYTE_SEL;
    logic [2:0]  OUT_BUS;
    logic [1:0]  VA;
  } MCode_r;

  localparam MCode_r FETCH_MC = '{ALU_CTRL:{3'b100,3'b100,2'b00},
                                  LOAD_PC:3'b001, VA:2'b11, default:'0};

endpackage // P65C816_pkg
`endif //  `ifndef _P65C816_PKG
