`timescale 1ns/1ps
// Run the real loader through both complete ROM sizes. Shorten PHI0
// for the sweep. The pad bench checks the same path at 975 ns.
module tb_gs_rom_copy;
    logic clk=0, rstn=0, start=0, stop=0, allowed=1, abort_dma=0;
    always #3.75 clk=!clk;
    logic [2:0] phase=0;
    logic poll=0, rom3=0, valid=0, vector_n=1, miss=0, wrong_bank=0;
    logic [23:0] address=0;
    logic bank_latch=1;
    logic [7:0] bank=8'hE0, seed=8'h09;
    wire run, busy, finished, ack, line_valid, line_rw, write_cycle;
    wire [31:0] transfers, status;
    wire [7:0] wdata, rdata;
    wire [23:0] line_addr;
    wire [63:0] line_wdata;
    logic [63:0] line_rdata;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out;
    int copied, committed, selects, returns, held, max_held, refills;
    wire drive=bus_out.wr_addr_rw_en;
    wire [15:0] offset=bus_out.wr_addr;
    wire [23:0] source={bank,offset};
    wire tick=!miss && (offset[0] ? phase==0 : phase==6);
    function automatic logic [7:0] image(input logic [23:0] a);
        if (a==24'hFFFB59) return rom3 ? 3 : 1;
        if (a==24'hFF0302) return 8'h7F;
        return a[23:16] ^ a[15:8] ^ a[7:0] ^ seed;
    endfunction
    wire [31:0] rom_bytes = rom3 ? 262144 : 131072;
    localparam int SLOW_BYTES = 2 * (1024 + 5120 + 8192);
    function automatic logic [23:0] location(input int i);
        int off;
        if (i < rom_bytes) return 24'hFC0000 | (24'(i+131072) & 24'h03FFFF);
        off = (i - rom_bytes) % 14336;
        return (i < rom_bytes + 14336 ? 24'hE00000 : 24'hE10000) +
               (off < 1024 ? off : off < 6144 ? off+2048 : off+34816);
    endfunction
    // The slot cannot see the helper's bank write. Present two valid
    // polls and poison the data pins outside the selected sample edge.
    always_comb begin
        bus_in='0;
        bus_in.res=rstn;
        bus_in.phi0=phase[2];
        bus_in.b1_dma_abort=abort_dma;
        bus_in.m2sel=drive && ((bank[7:1]!=7'h70) ^ wrong_bank);
        bus_in.serve_en=!drive && phase==5;
        bus_in.addr=drive ? offset : (poll ? 16'hBFD5 : 16'hBFD4);
        bus_in.rw=bus_out.wr_rw;
        bus_in.data=run ? 8'hA7 : tick ? image(source) : ~image(source);
    end
    logic [63:0] psram [0:65535];
    int delay_left;
    logic line_done=0;
    wire accept=line_valid && delay_left==0 && phase==3;
    wire [15:0] index={line_addr[20],line_addr[17:3]};
    always @(posedge clk) begin
        phase<=phase+1'b1;
        line_done<=0;
        if (start) begin
            copied=0; committed=0; selects=0; returns=0; max_held=0; refills=0;
        end
        if (!drive) begin
            bank<=8'hE0;
            held=0;
            if (phase==5) poll<=!poll;
        end else if (phase==0) begin
            held++;
            if (held>max_held) max_held=held;
            if (held>130) $fatal(1,"lost periodic handback");
            if (write_cycle) begin
                if (run || offset!==16'hC037 || bank!=8'hE0 ||
                    wdata!==location(copied)>>16 || copied%8!=0)
                    $fatal(1,"bad copy selector %h/%h=%h byte %d",bank,offset,wdata,copied);
                bank<=wdata;
                selects++;
            end else if (!run && dut.state==dut.ROM_READ) begin
                if (source!==location(copied)) $fatal(1,"copy skipped byte %h at %d",source,copied);
                copied++;
            end else if (run && offset!==16'hBFD2)
                $fatal(1,"ROM access leaked to bus %h",source);
            if (dut.state==dut.YIELD_BUS) returns++;
        end
        if (accept) begin
            if ((line_addr[23:18]!==6'h3F && line_addr[23:17]!==7'h70) ||
                line_addr[2:0]!=0 || line_rw!==run)
                $fatal(1,"wrong PSRAM request %h",line_addr);
            if (line_rw) begin
                line_rdata<=psram[index];
                refills++;
            end else begin
                if (line_addr!==location(committed) || copied!=committed+8)
                    $fatal(1,"out-of-order line %h %d",line_addr,committed);
                for (int j=0;j<8;j++)
                    if (line_wdata[8*j+:8]!==image(line_addr+j))
                        $fatal(1,"wrong ROM byte at %h lane %d",line_addr,j);
                psram[index]<=line_wdata;
                committed+=8;
            end
            // Force a delay longer than the B1 grant once per copy.
            delay_left=(committed==16 || committed==rom_bytes+16) ? 1250 : 5;
        end else if (delay_left>0) begin
            delay_left--;
            if (!delay_left) line_done<=1;
        end
        if (run && (committed!=rom_bytes+(bank_latch ? SLOW_BYTES : 0) || !dut.rom_loaded || transfers!=0))
            $fatal(1,"partial image or charged startup to guest");
        if (!run && busy && (ack || dut.trace_count)) $fatal(1,"spurious guest reply");
    end
    logic opcode=1;
    apple_gs_boot_master dut (
        .clk,.rstn,.start,.stop,.allowed,.ram_mode(2'd2),.bank_latch,.bus_in,.bus_out,.data_tick(tick),
        .write_cycle,.write_data(wdata),.slot_reply(1'b1),.slot_data(8'hA9),
        .disk_tick(1'b0),.disk_data(8'd0),.external_disk(1'b0),
        .sp_request(1'b0),.sp_copy(1'b0),.sp_finished(1'b0),.sp_write(1'b0),
        .sp_addr(16'd0),.sp_wdata(8'd0),.valid,.active(1'b1),.rw(1'b1),
        .vpa(1'b1),.vda(opcode),.vector_n,.address,.wdata(8'd0),
        .line_valid,.line_rw,.line_addr,.line_wdata,.line_accept(accept),.line_done,.line_rdata,
        .run,.busy,.finished,.ack,.transfers,.rdata,.status
    );
    task automatic launch;
        @(negedge clk); start=1;
        @(negedge clk); start=0;
        wait (dut.state==dut.ROM_READ);
    endtask
    // Enter at the final ROM line for the two negative slow RAM tests.
    task automatic final_rom_line;
        @(negedge clk); start=1;
        @(negedge clk); start=0;
        copied=rom_bytes-8;
        committed=copied;
        force dut.copy_addr=18'h3FFF8;
        wait (dut.state==dut.SELECT_BANK);
        @(negedge clk);
        release dut.copy_addr;
    endtask
    task automatic fetch(input logic [23:0] a, input logic [7:0] expected,
                         input bit vec=0, operand=0);
        @(negedge clk);
        vector_n=!vec; address=a; valid=1; opcode=!operand;
        wait(ack);
        @(posedge clk);
        if (rdata!==expected || transfers || write_cycle)
            $fatal(1,"local read %h got %h expected %h",a,rdata,expected);
        @(negedge clk); valid=0;
    endtask
    task automatic halt;
        @(negedge clk); stop=1;
        wait(finished);
        @(negedge clk); stop=0;
        if (run || drive || status[7:5] || line_valid) $fatal(1,"failed stop");
    endtask
    initial begin
        repeat(5) @(negedge clk);
        rstn=1;
        launch(); wait(committed==16); halt();
        launch(); @(negedge clk); abort_dma=1;
        wait(finished); @(negedge clk); abort_dma=0;
        if (run || status[7:5]!=4 || drive) $fatal(1,"grant loss");
        launch(); @(negedge clk); miss=1;
        wait(finished); @(negedge clk); miss=0;
        if (run || status[7:5]!=3 || drive) $fatal(1,"missing data tick");
        launch(); @(negedge clk); wrong_bank=1;
        wait(finished); @(negedge clk); wrong_bank=0;
        if (run || status[7:5]!=3 || drive) $fatal(1,"slow bank during copy");
        launch(); wait(committed==8); @(negedge clk); rstn=0;
        repeat(4) @(negedge clk);
        if (run || drive || busy || line_valid) $fatal(1,"reset during copy");
        rstn=1;
        final_rom_line();
        wait(dut.slow_copy); @(negedge clk); wrong_bank=1;
        wait(finished); @(negedge clk); wrong_bank=0;
        if (run || status[7:5]!=3 || drive || committed!=rom_bytes)
            $fatal(1,"accepted fast bus sample during slow copy");
        bank_latch=0;
        final_rom_line();
        wait(run);
        if (dut.ram_map.slow_local || committed!=rom_bytes)
            $fatal(1,"seeded both banks with the latch off");
        halt();
        bank_latch=1;
        for (int version=1; version<=3; version+=2) begin
            rom3=version==3;
            seed=8'(version*27);
            launch();
            wait(run);
            if (dut.rom3!==rom3 || returns<1000 || selects!=returns || bank!=8'hE0 || delay_left)
                $fatal(1,"wrong startup version, grant or final write %d %d",selects,returns);
            fetch(24'h00FFFC,image(24'hFFFFFC),1);
            fetch(24'h00FFFD,image(24'hFFFFFD),1);
            if (refills!=1) $fatal(1,"missed line reuse");
            fetch(24'hFF0302,8'hDE,0,1);
            fetch(24'hFF0302,8'h7F);
            for (int b=255;b>=(rom3 ? 252 : 254);b--) begin
                fetch({b[7:0],16'h0000},image({b[7:0],16'h0000}));
                fetch({b[7:0],16'hC037},image({b[7:0],16'hC037}));
                fetch({b[7:0],16'hFFFF},image({b[7:0],16'hFFFF}));
                fetch({b[7:0],16'h0812},image({b[7:0],16'h0812}));
                fetch({b[7:0],16'h0012},image({b[7:0],16'h0012}));
            end
            fetch(24'hFE0000,image(24'hFE0000));
            for (int b=224; b<=225; b++) begin
                for (int j=0; j<4; j++)
                    fetch({b[7:0], 16'(j)}, image({b[7:0], 16'(j)}));
                fetch({b[7:0],16'h03FF},image({b[7:0],16'h03FF}));
                fetch({b[7:0],16'h0C00},image({b[7:0],16'h0C00}));
                fetch({b[7:0],16'h1D12},image({b[7:0],16'h1D12}));
                fetch({b[7:0],16'h1FFF},image({b[7:0],16'h1FFF}));
                fetch({b[7:0],16'hA000},image({b[7:0],16'hA000}));
                fetch({b[7:0],16'hBFFF},image({b[7:0],16'hBFFF}));
            end
            fetch(24'hFE0000,image(24'hFE0000));
            if (copied!=committed || !dut.ram_map.slow_local) $fatal(1,"incomplete slow RAM");
            halt();
            $display("PASS GS ROM copy version=%0d bytes=%0d slow=%0d grants=%0d max_hold=%0d refills=%0d",version,rom_bytes,copied-rom_bytes,selects,max_held,refills);
        end
        $finish;
    end
    initial begin
        repeat(7000000) @(posedge clk);
        $fatal(1,"copy timeout %h bytes %d writes %d",status,copied,committed);
    end
endmodule
