`timescale 1ns/1ps
// Exercise the real B1 ownership history and the GS cache together. Supply
// a different slot byte on hits, so a needless physical read fails too.
module tb_gs_motherboard_cache;
    logic clk=0, rstn=0, start=0, valid=0, rw=1, vpa=1;
    always #3.75 clk = !clk;
    int phase, handbacks, selectors, stores;
    logic [1:0] host_step;
    logic [23:0] address;
    logic [7:0] wdata, board_byte;
    wire [7:0] rdata, write_data;
    wire [31:0] transfers;
    wire run, ack, drive_low, owned, quiet_return, abort_request;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out;
    typedef enum {CLEAN, VISIBLE_RESET, UPSTREAM, DOWNSTREAM, HOST_WRITE, HOST_NMI,
                  HOST_READ, BAD_RESET, REVERSED, REPEATED, MISS_FIRST, MISS_SECOND} gap_t;
    gap_t gap=CLEAN;

    // 975 ns PHI0. A second master can run before the native helper.
    wire other = !bus_out.assert_dma && host_step==0 && phase>=32 && phase<55;
    wire grant = !(other && gap==UPSTREAM);
    wire dma_n = !(drive_low || (other && gap==DOWNSTREAM));
    apple_b1_dma_owner owner (
        .clk, .board_b1_valid(1'b1), .request(bus_out.assert_dma), .permitted(rstn),
        .phi0_edge(phase==0 || phase==65), .drive_point(phase==35),
        .gs_early(1'b1), .assert_point(phase==0),
        .grant_raw(grant), .grant_sample(grant), .dma_n_sample(dma_n),
        .dma_drive_low(drive_low), .client_owned(owned), .quiet_return, .abort_request
    );
    always @(posedge clk) begin
        phase <= phase==129 ? 0 : phase+1;
        // Keep the final poll on the pins through the data phase even
        // though the controller requests DMA at the address strobe.
        if (!rstn) host_step<=0;
        else if (phase==0) host_step<=bus_out.assert_dma ? 0 : host_step+1'b1;
        if (phase==0 && dut.state==dut.YIELD_BUS) handbacks++;
        if (phase==0 && bus_out.wr_addr_rw_en && !bus_out.wr_rw) begin
            if (bus_out.wr_addr==16'hC037) begin
                if (dut.bank!=8'hE0 && (!dut.low_bank_switch || write_data>1))
                    $fatal(1,"bad bank select %h -> %h",dut.bank,write_data);
                selectors++;
            end else begin
                if (write_data!==wdata || bus_out.wr_addr!==address[15:0])
                    $fatal(1,"wrong physical write at %h",address);
                stores++;
            end
        end
    end
    // A malformed sample can lose a data tick without losing the address
    // strobe that lets the arbiter reacquire the bus.
    wire missing_tick = !bus_out.wr_addr_rw_en &&
                        ((gap==MISS_FIRST && host_step==2) ||
                         (gap==MISS_SECOND && host_step==3));
    always_comb begin
        bus_in='0;
        bus_in.res=rstn;
        bus_in.nmi=!(other && gap==HOST_NMI);
        bus_in.phi0=phase>=65;
        bus_in.b1_dma_wait=!owned;
        bus_in.b1_dma_abort=abort_request;
        bus_in.b1_dma_quiet=quiet_return;
        bus_in.addr=bus_out.wr_addr;
        bus_in.rw=bus_out.wr_rw;
        bus_in.data=board_byte;
        bus_in.m2sel=1;
        if (!bus_out.wr_addr_rw_en) begin
            bus_in.serve_en=phase==90;
            bus_in.m2sel=0;
            bus_in.rw=1;
            case (host_step)
                0: begin
                    bus_in.m2sel=gap!=HOST_WRITE && gap!=HOST_READ;
                    bus_in.addr=16'h1234;
                    bus_in.rw=gap==HOST_READ;
                end
                1: begin
                    // Normally neither the reset address nor the data
                    // needs to reach the slot. Only the two polls do.
                    bus_in.m2sel=!(gap==VISIBLE_RESET || gap==BAD_RESET ||
                                   gap==REVERSED || gap==REPEATED);
                    bus_in.rw=gap==REVERSED || gap==REPEATED;
                    bus_in.addr=gap==REVERSED ? 16'hBFD5 :
                                gap==REPEATED ? 16'hBFD4 : 16'hC037;
                    bus_in.data=gap==BAD_RESET ? 8'h01 : 8'hE0;
                end
                2: bus_in.addr=16'hBFD4;
                3: bus_in.addr=16'hBFD5;
            endcase
        end
        if (bus_in.m2sel) bus_in.serve_en=0;
    end
    apple_gs_boot_master dut (
        .clk, .rstn, .start, .stop(1'b0), .allowed(1'b1), .bus_in, .bus_out,
        .data_tick(phase==128 && !missing_tick), .slot_reply(1'b0), .slot_data(8'd0),
        .disk_tick(phase==117), .disk_data(8'd0), .external_disk(1'b0),
        .sp_request(1'b0), .sp_copy(1'b0), .sp_finished(1'b0), .sp_write(1'b0),
        .sp_addr(16'd0), .sp_wdata(8'd0), .valid, .active(1'b1), .rw,
        .vpa, .vda(1'b1), .vector_n(1'b1), .address, .wdata, .rdata,
        .write_data, .run, .ack, .transfers
    );

    task automatic access(input logic [23:0] addr, input logic [7:0] data,
                          input bit hit=0, store=0, code=1);
        int previous, writes;
        @(negedge clk);
        previous=transfers;
        writes=stores;
        valid=1; address=addr; rw=!store; vpa=code && !store;
        wdata=data; board_byte=hit ? ~data : data;
        wait(ack);
        @(negedge clk);
        if (transfers!=previous+!hit || stores!=writes+store || (!store && rdata!==data))
            $fatal(1,"access %h hit=%b store=%b got %h expected %h transfers %d writes %d",
                   addr,hit,store,rdata,data,transfers-previous,stores-writes);
        @(negedge clk);
        valid=0;
    endtask

    task automatic handoff(input gap_t event_kind);
        gap=event_kind;
        wait (!bus_out.assert_dma);
        wait (dut.state==dut.DISPATCH);
        gap=CLEAN;
    endtask

    int old_returns, old_selects;
    initial begin
        repeat (8) @(negedge clk);
        rstn=1; start=1;
        @(negedge clk); start=0;
        wait(run && !dut.wiping);
        access('h008200,'hA9);
        access('h000050,'h35,0,1);
        access('h000050,'h35,1);
        access('h0001FF,'hFE,0,1);
        access('h0001FF,'hFE,1);
        access('h003456,'h14,0,1);
        access('h008200,'hA9,1);
        // A store to code must discard that byte, including an aux alias.
        access('h008200,'hEA,0,1);
        access('h008200,'hEA);
        old_returns=handbacks; old_selects=selectors;
        access('h018200,'h67,0,1);
        access('h008200,'hEA);
        if (old_returns!=handbacks || selectors!=old_selects+2)
            $fatal(1,"expected two in-grant low bank switches");
        access('h00C009,0,0,1); // ALTZP
        access('h000050,'h44);
        access('h000050,'h45,0,1);
        access('h000050,'h45,1);
        access('h00C008,0,0,1);
        access('h000050,'h35);
        // RAMWRT selects aux. A store to bank zero must evict the
        // matching bank-one tag and leave main reads on the motherboard.
        access('h00C005,0,0,1);
        access('h012400,'h12);
        access('h002400,'h34,0,1);
        access('h012400,'h34);
        access('h002400,'h56);
        access('h00C004,0,0,1);
        access('h00C035,'h40,0,1);
        old_returns=handbacks;
        access('h011000,'hAB);
        if (old_returns==handbacks) $fatal(1,"direct select in flat RAM");
        access('hE0C035,0,0,1);

        // A real periodic handback must preserve instruction and data
        // hits. The same addresses must miss after either kind of DMA.
        access('h028200,'hA2);
        access('h028240,'h60,0,1);
        access('h028200,'hA2,1);
        access('h028200,'hEA,0,1);
        access('h028200,'hEA);
        access('h028200,'h44,0,0,0); // sizing data always reaches the slot
        access('h028200,'hEA,1);
        access('h001234,'h31,0,0,0);
        handoff(CLEAN);
        access('h028200,'hEA,1);
        access('h001234,'h31,1,0,0);
        handoff(DOWNSTREAM);
        access('h028200,'hA5);
        access('h001234,'h72,0,0,0);
        handoff(UPSTREAM);
        access('h001234,'h94,0,0,0);
        access('h028200,'hEA);
        handoff(HOST_WRITE);
        access('h001234,'h42);
        handoff(VISIBLE_RESET);
        access('h001234,'h42,1);
        handoff(BAD_RESET);
        access('h001234,'h99);
        handoff(HOST_READ);
        access('h001234,'h71);
        handoff(REVERSED);
        access('h001234,'h72);
        handoff(REPEATED);
        access('h001234,'h73);
        handoff(MISS_FIRST);
        access('h001234,'h74);
        handoff(MISS_SECOND);
        access('h001234,'h75);
        handoff(HOST_NMI);
        access('h001234,'h55);
        handoff(CLEAN);
        access('h001234,'h55,1);
        $display("PASS GS motherboard cache: write-through, aliases, low banks, hidden $C037 and DMA handbacks");
        $finish;
    end
    initial begin
        repeat(320000) @(posedge clk);
        $fatal(1,"timeout at %h state=%d host=%d",address,dut.state,host_step);
    end
endmodule
