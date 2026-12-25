`timescale 1ns / 1ps
module tb_apple_gs_cpu_ram;
    logic clk = 0, rstn = 0, start = 0, rw, vector_n = 1;
    always #5 clk = !clk;
    globals::gs_ram_map_t map;
    logic [23:0] addr;
    logic [7:0] wdata;
    wire sh_en, sh_we, done, fill, forward_cycle, line_valid, line_rw;
    wire [16:0] sh_addr;
    wire [7:0] sh_wdata;
    wire [23:0] line_addr;
    wire [63:0] line_wdata;
    wire [31:0] word;
    wire [7:0] rbyte;
    logic accept = 0, response = 0, retire = 0;
    logic [63:0] rline;
    logic [31:0] sh_word;
    apple_gs_cpu_ram dut (.*);

    logic [63:0] mem[0:63], expected[0:63];
    logic [7:0] bram[0:131071];
    int reads, writes, ports;
    always @(posedge clk) if (sh_en) begin
        ports++;
        if (sh_we) bram[sh_addr] <= sh_wdata;
        for (int k=0; k<4; k++)
            sh_word[k*8 +: 8] <= bram[{sh_addr[16:2],2'b00}+k];
    end

    // Stall the request, the memory response and the CPU independently.
    task automatic cycle(input logic [23:0] a, input logic rd,
                         input logic [7:0] value, input bit bus=0, local_rom=0);
        logic [88:0] command;
        int index;
        @(negedge clk);
        start = 1;
        addr = a;
        rw = rd;
        wdata = value;
        @(negedge clk);
        start = 0;
        while (!done && !forward_cycle) begin
            if (line_valid) begin
                command = {line_rw,line_addr,line_wdata};
                if (line_addr[23:9] != 15'h100 || line_addr[2:0] != 0)
                    $fatal(1,"bad line %h",line_addr);
                repeat ($urandom_range(0,3)) begin
                    @(negedge clk);
                    if (!line_valid || command !== {line_rw,line_addr,line_wdata})
                        $fatal(1,"unstable command");
                end
                index = line_addr[8:3];
                if (line_rw) begin
                    reads++;
                    rline = mem[index];
                end else begin
                    writes++;
                    if (line_wdata !== expected[index]) $fatal(1,"writeback %h",line_addr);
                    mem[index] = line_wdata;
                end
                accept = 1;
                @(negedge clk);
                accept = 0;
                repeat ($urandom_range(1,5)) begin
                    if (done || line_valid || forward_cycle) $fatal(1,"early completion");
                    @(negedge clk);
                end
                response = 1;
                @(negedge clk);
                response = 0;
            end else @(negedge clk);
        end
        if (forward_cycle !== bus) $fatal(1,"wrong route at %h",a);
        if (bus) begin
            if (!local_rom) for (int k=0; k<64; k++)
                if (mem[k] !== expected[k]) $fatal(1,"dirty at fence %d",k);
            accept = 1;
        end else begin
            repeat ($urandom_range(0,2)) @(negedge clk);
            if (!done || (rd && (rbyte !== value || word[a[1:0]*8 +: 8] !== value)))
                $fatal(1,"read %h got %h expected %h",a,word,value);
            if (!rd && a[23:16] == 2)
                expected[a[8:3]][a[2:0]*8 +: 8] = value;
            retire = 1;
        end
        @(negedge clk);
        accept = 0;
        retire = 0;
    endtask

    task automatic fence;
        cycle(24'h00CFF5,1,0,1);
    endtask

    initial begin
        map = '0;
        map.enabled = 1;
        map.rdrom = 1;
        for (int k=0; k<64; k++) begin
            mem[k] = {$urandom,$urandom};
            expected[k] = mem[k];
        end
        repeat (5) @(negedge clk);
        rstn = 1;
        cycle(24'h001210,0,8'h19);
        cycle(24'h011210,0,8'h32);
        map.ramrd = 1;
        cycle(24'h001210,1,8'h32);
        map.ramrd = 0;
        cycle(24'h001210,1,8'h19);
        cycle(24'h019D01,0,0,1);
        cycle(24'h00FFFF,1,0,1);
        if (ports != 4 || reads || writes) $fatal(1,"low bank port selection");

        for (int n=0; n<128; n++) cycle(24'h020000+n,0,n);
        fence();
        if (reads || writes != 16) $fatal(1,"aligned stream %d/%d",reads,writes);
        reads=0; writes=0;
        cycle(24'h020009,0,8'hAF);
        cycle(24'h020009,1,8'hAF);
        cycle(24'h020010,0,8'h99);
        cycle(24'h020009,1,8'hAF);
        if (reads || writes) $fatal(1,"partial store did not forward");
        map.rom3 = 1;
        cycle(24'h00F800,1,0,1,1);
        cycle(24'hE1D100,1,0,1,1);
        cycle(24'hFC1234,1,0,1,1);
        cycle(24'hFD1234,1,0,1,1);
        cycle(24'h00C700,1,0,1,1);
        if (reads || writes) $fatal(1,"ROM refill drained private RAM");
        cycle(24'h02000F,1,15);
        cycle(24'h020008,1,8);
        if (reads != 1 || writes) $fatal(1,"both half words need one read");
        map.external_rom[7] = 1;
        cycle(24'h00C700,1,0,1);  // an external slot does require a fence
        if (reads != 2 || writes != 2) $fatal(1,"partial drain");
        mem[1][15:8] = 8'hBB;
        expected[1] = mem[1];
        cycle(24'h020009,1,8'hBB);
        map.all_banks = 1;
        cycle(24'h020009,1,0,1);
        map.all_banks = 0;
        for (int n=0; n<4096; n++) begin
            int off;
            off = $urandom_range(0,n%3 ? 15 : 511);
            if (n%71 == 0) fence();
            if ($urandom_range(0,1)) cycle(24'h020000+off,1,expected[off>>3][8*(off%8) +: 8]);
            else cycle(24'h020000+off,0,$urandom);
        end
        fence();
        $display("PASS GS CPU RAM: direct banks, 128 stores / 16 writes, partial merges, DMA and 4096 random operations");
        $finish;
    end
    initial #5000000 $fatal(1,"RAM test timeout");
endmodule
