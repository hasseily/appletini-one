`timescale 1ns/1ps
module tb_apple_gs_boot_master;
    logic clk=0, cclk=0, reset_n=0, start=0, stop=0, allowed=1, revoke=0;
    always #3.75 clk = !clk;
    always #5 cclk = !cclk;
    // Keep a short bus period for regression runs. 130 fabric clocks
    // give a 975 ns PHI0 period for the optional boot measurement.
    int period=16, phase=0;
    always @(posedge clk) phase <= phase==period-1 ? 0 : phase+1;
    wire phi=phase>=period/2;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out, normal_bus;
    wire run, ack, busy, finished, valid, active, rw, vpa, vda, vector_n, write_cycle;
    wire disk_timing;
    wire [23:0] address, host_address;
    wire [7:0] wdata, rdata, write_data, host_wdata;
    wire [31:0] status, last_fetch, transfers;
    wire host_rw, host_vda, host_vpa;
    logic [7:0] main_ram[65536], aux_ram[65536], expansion[65536], slow_ram[65536];
    logic [7:0] rom_ff[65536], rom_fe[65536], cn[256], c8[2048], block0[512];
    logic [7:0] gs_slot[128];
    logic [7:0] dma_bank=0, shadow=0, saved_command=0;
    logic aux_read=0, aux_write=0, lc_ram=0, irq_n=1, nmi_n=1;
    logic internal_cx=1, slot7_external=1, c8_claim=0;
    int data_index, disk_commands, selectors, host_resets, vector_reads, nmi_reads;
    int rom_fetches, real_rom, watched_ff, watched_fe, rom_goal=100;
    logic [15:0] doc_pointer=0;
    logic [7:0] doc_control=8'h3F, osc_control[2];
    int doc_stores, doc_acks, doc_reads;
    int rom_hits, ram_hits, expansion_hits, test_ram_reads;
    int cache_handoffs;
    bit update_on_handback;
    logic corrupt_doc_sample=0, drop_doc_sample=0;
    logic [23:0] recent_pc[16];
    logic [15:0] last_io;
    logic owns=0;
    wire [15:0] offset=owns ? bus_out.wr_addr : host_address[15:0];
    wire [7:0] selected=owns ? dma_bank : host_address[23:16];
    wire mem_rw=owns ? bus_out.wr_rw : host_rw;
    wire [7:0] byte_out=owns ? write_data : host_wdata;
    wire io_bank=selected[7:1]==7'h70 || (selected[7:1]==0 && !shadow[6]);
    wire io=io_bank && offset[15:12]==4'hC;
    wire doc=io && offset[15:2]==14'h300F;
    wire slot=io && !internal_cx && slot7_external &&
              (offset[15:8]==8'hC7 || (offset>=16'hC800 && c8_claim));
    wire host_ce=phase==period-1 && !bus_out.assert_dma;
    logic [7:0] native_data, memory_data, reply;
    logic [15:0] sp_base;
    logic [7:0] sp_status=0;
    logic sp_start=0;
    bit pio, fault, floppy, native_floppy;
    int sp_bytes, sp_bursts, sp_commits;
    time disk_start, dma_start;
    wire sp_request, sp_grant, sp_zero, sp_copy, sp_busy, sp_finished, sp_step, sp_success, sp_write;
    wire [7:0] sp_wdata, sp_byte;
    globals::AppleBus_write sp_bus;
    wire sp_poll = bus_in.serve_en && slot && mem_rw && offset == 16'hCFF5;
    apple_gs_smartport_dma dma (
        .clk, .rstn(reset_n), .allowed(allowed && run), .bus_in, .data_tick(phase==period-2),
        .guest(busy), .guest_zero(sp_zero), .guest_grant(sp_grant),
        .guest_request(sp_request), .guest_copy(sp_copy),
        .start(sp_start), .poll(sp_poll), .to_ram(1'b1), .base(sp_base),
        .payload(block0[sp_bytes%512]), .busy(sp_busy), .finished(sp_finished),
        .success(sp_success), .step(sp_step), .ram_byte(sp_byte), .bus_out(sp_bus),
        .write_cycle(sp_write), .write_data(sp_wdata)
    );
    always_comb begin
        reply = offset<16'hC800 ? cn[offset[7:0]] : c8[offset[10:0]];
        case (offset)
            16'hCFF0: reply = saved_command==8'h40 ? 1 :
                (data_index<0 ? 0 : block0[data_index%512]);
            16'hCFF1: reply = !pio && saved_command==1 && data_index==0 ? 8'h90 : 8'h80;
            16'hCFF5: reply = sp_status;
            default: ;
        endcase
        if (selected==8'hFF || (io_bank && offset>=16'hD000 && !lc_ram))
            memory_data=rom_ff[offset];
        else if (selected==8'hFE) memory_data=rom_fe[offset];
        else if (slot) memory_data=8'hDB; // only the qualified internal reply has the opcode
        else if (io) case (offset)
            16'hC035: memory_data=shadow;
            16'hC037: memory_data=dma_bank;
            16'hC03C: memory_data=doc_control;
            16'hC03D: memory_data=doc_pointer[7:0]==8'hE0 ? 8'hC3 : 0;
            16'hC03E: memory_data=doc_pointer[7:0];
            16'hC03F: memory_data=doc_pointer[15:8];
            16'hC02D: memory_data={slot7_external,7'd0};
            16'hC068: memory_data={2'd0,aux_read,aux_write,!lc_ram,2'b10,internal_cx};
            default: memory_data=offset>=16'hC100 ? rom_ff[offset] : 0;
        endcase
        else if (selected[7:1]==7'h70) memory_data=slow_ram[offset];
        else if (selected==1 || (selected==0 && aux_read && offset<16'hC000 && offset>=16'h0200))
            memory_data=aux_ram[offset];
        else if (selected==0) memory_data=main_ram[offset];
        else memory_data=expansion[offset];
        native_data=memory_data;
        // Exercise the slot bootstrap in the fixture and the BASIC helper
        // in the private-ROM run. Both copy the same 32-byte resident loop.
        if (!real_rom && !owns && host_address[23:7]==17'h00196)
            native_data=gs_slot[host_address[6:0]];
        if (!owns && host_address==24'h00FFFC) native_data=0;
        if (!owns && host_address==24'h00FFFD)
            native_data=native_floppy ? 8'h08 : real_rom ? 8'h20 : 8'hCB;
        bus_in='0;
        bus_in.phi0=phi;
        bus_in.res=reset_n;
        bus_in.nmi=nmi_n;
        bus_in.irq=irq_n;
        bus_in.b1_dma_wait=!owns;
        bus_in.b1_dma_abort=revoke;
        bus_in.addr=offset;
        bus_in.rw=mem_rw;
        bus_in.data=mem_rw ? memory_data : byte_out;
        if (corrupt_doc_sample && doc && !owns && !mem_rw) bus_in.data=~byte_out;
        bus_in.m2sel=!(io || selected[7:1]==7'h70);
        if (fault && sp_copy && sp_bytes==91) bus_in.m2sel=0;
        bus_in.serve_en=phase==period-6 && !bus_in.m2sel;
        bus_in.data_en=phase==period-2 && !bus_in.m2sel && (owns || host_vda || host_vpa) &&
                       !(drop_doc_sample && doc && !mem_rw);
    end
    P65C816 motherboard (
        .CLK(clk), .RST_N(reset_n), .CE(host_ce), .RDY_IN(1'b1),
        .NMI_N(1'b1), .IRQ_N(1'b1), .ABORT_N(1'b1), .D_IN(native_data),
        .D_OUT(host_wdata), .A_OUT(host_address), .WE(host_rw), .VPA(host_vpa), .VDA(host_vda)
    );
    vtw_core_top vtw (
        .clk(clk), .rstn(reset_n), .cpu_clock_source(cclk),
        .enable(1'b0), .core_run(1'b0), .cpu_65c02(1'b0), .virtual_motherboard(1'b0),
        .pause(1'b0), .assert_apple_res(1'b0), .host_is_iiplus(1'b0),
        .ab_read(bus_in), .ab_write(normal_bus), .gs_test_run(run), .gs_boot_run(run),
        .gs_disk_timing(disk_timing),
        .gs_vector_n(vector_n), .gs_test_valid(valid), .gs_test_addr(address),
        .gs_test_wdata(wdata), .gs_test_rw(rw), .gs_test_vda(vda),
        .gs_test_vpa(vpa), .gs_test_active(active), .gs_test_ack(ack), .gs_test_rdata(rdata)
    );
    apple_gs_boot_master dut (
        .clk(clk), .rstn(reset_n), .start(start), .stop(stop), .allowed(allowed),
        .disk_tick(phase==period-12), .disk_data(memory_data),
        .external_disk(1'b0), .disk_timing,
        .bus_in(bus_in), .data_tick(phase==period-2), .slot_reply(slot), .slot_data(reply),
        .sp_request, .sp_copy, .sp_finished, .sp_write, .sp_grant, .sp_zero,
        .sp_addr(sp_bus.wr_addr), .sp_wdata,
        .bus_out(bus_out), .write_cycle(write_cycle), .write_data(write_data),
        .valid(valid), .active(active), .rw(rw), .vpa(vpa), .vda(vda), .vector_n(vector_n),
        .address(address), .wdata(wdata), .run(run), .ack(ack), .busy(busy),
        .finished(finished), .rdata(rdata), .status(status), .last_fetch(last_fetch), .transfers(transfers)
    );
    always @(posedge clk) begin
        if (!bus_out.assert_dma) owns<=0;
        else if (phase==0) owns<=1;
        sp_start <= 0;
        if (sp_step) sp_bytes <= sp_bytes+1;
        if (sp_grant && !sp_copy && phase==0) sp_bursts++;
        if (sp_finished) begin
            sp_status <= {7'b0,sp_success};
            if (sp_success) sp_commits++;
            $display("TIMING SmartPort DMA bytes=%0d bursts=%0d success=%b elapsed_ns=%0d",
                     sp_bytes,sp_bursts,sp_success,$time-dma_start);
        end
        if (sp_copy && (!owns || !run || !write_cycle || ack || dma_bank!=0 ||
                        offset != sp_base+sp_bytes+sp_step || dut.grant_cycles[7]))
            $fatal(1,"bad delegated copy at %h:%h, byte %0d",dma_bank,offset,sp_bytes);
        if (sp_bus.assert_dma || sp_bus.wr_addr_rw_en) $fatal(1,"second GS master");
        if (bus_out.wr_addr_rw_en && !owns) $fatal(1,"drive without ownership");
        if (normal_bus.assert_dma || normal_bus.wr_addr_rw_en) $fatal(1,"legacy vTW drove bus");
        if (dut.state==dut.DISPATCH && dut.grant_cycles[7]) cache_handoffs++;
        if (dut.state==dut.CACHE_LOOKUP && valid && dut.cache_hit) begin
            if (dut.fixed_rom) rom_hits++;
            else if (dut.low_bank) ram_hits++;
            else if (vpa && !address[23]) expansion_hits++;
            else $fatal(1,"unexpected cache hit at %h",address);
        end
        if (!real_rom && owns && phase==period-1 && bus_out.wr_addr_rw_en && mem_rw &&
            selected==0 && offset==16'h1234) test_ram_reads++;
        if (start) update_on_handback=0;
        if (!real_rom && valid && address==24'h021234 && !owns && !update_on_handback) begin
            main_ram['h1234]<=8'h94;
            update_on_handback=1;
        end
        if (phase==period-1 && reset_n && (owns ? bus_out.wr_addr_rw_en : host_ce && (host_vda || host_vpa))) begin
            if (doc && !mem_rw) begin
                if (owns || !valid || rw || !active || !vda ||
                    address[15:0]!==offset || wdata!==byte_out || doc_stores!=doc_acks)
                    $fatal(1,"unexpected physical sound store %h=%h guest=%h",offset,byte_out,address);
                doc_stores++;
            end
            if (doc && mem_rw && offset==16'hC03D) begin
                if (!owns) $fatal(1,"unexpected native sound data read");
                doc_reads++;
                if (doc_control[5]) doc_pointer<=doc_pointer+1'b1;
            end
            if (io && offset==16'hCFFF) c8_claim<=0;
            else if (slot && offset[15:8]==8'hC7 && mem_rw) c8_claim<=1;
            if (!mem_rw) begin
                if (owns && !write_cycle) $fatal(1,"unqualified store");
                if (io) case (offset)
                    16'hC037: begin
                        dma_bank<=byte_out;
                        if (owns) selectors++; else host_resets++;
                    end
                    16'hC035: shadow<=byte_out;
                    16'hC03C: doc_control<=byte_out;
                    16'hC03D: begin
                        if (doc_pointer[7:1]==7'h50) osc_control[doc_pointer[0]]<=byte_out;
                        if (doc_control[5]) doc_pointer<=doc_pointer+1'b1;
                    end
                    16'hC03E: doc_pointer[7:0]<=byte_out;
                    16'hC03F: doc_pointer[15:8]<=byte_out;
                    16'hC002,16'hC003: aux_read<=offset[0];
                    16'hC004,16'hC005: aux_write<=offset[0];
                    16'hC006,16'hC007: internal_cx<=offset[0];
                    16'hC02D: slot7_external<=byte_out[7];
                    16'hC068: begin
                        {aux_read,aux_write}<=byte_out[5:4];
                        internal_cx<=byte_out[0]; lc_ram<=!byte_out[3];
                    end
                    16'hC041: if (!real_rom) irq_n<=0;
                    16'hC047: if (!real_rom) nmi_n<=0;
                    16'hC04F: if (!real_rom) $fatal(1,"ROM test failed at %h",last_fetch);
                    16'hCFF1: begin
                        saved_command<=byte_out;
                        data_index<=-1;
                        if (byte_out==1) begin
                            disk_commands++;
                            disk_start=$time;
                        end
                    end
                    16'hCFF2: data_index<=data_index+1;
                    16'hCFF3: sp_base[7:0]<=byte_out;
                    16'hCFF4: sp_base[15:8]<=byte_out;
                    16'hCFF5: begin
                        if (!slot || !sp_zero || byte_out!=8'hD1 || sp_busy || sp_base!=16'h0800)
                            $fatal(1,"invalid slot ROM setup");
                        sp_start<=1;
                        sp_status<=8'h80;
                        dma_start=$time;
                    end
                    default: ;
                endcase
                else if (selected==1 || (selected==0 && aux_write && offset<16'hC000 && offset>=16'h0200))
                    aux_ram[offset]<=byte_out;
                else if (selected==0) begin
                    main_ram[offset]<=byte_out;
                    if (offset[15:13]==3'b001 && !shadow[1]) slow_ram[offset]<=byte_out;
                end
                else if (selected[7:1]==7'h70) slow_ram[offset]<=byte_out;
                else if (selected<8'h80) expansion[offset]<=byte_out;
            end else if (io && offset==16'hC083) lc_ram<=1;
            else if (io && offset==16'hC082) lc_ram<=0;
        end
        if (ack && valid && active && !rw && dut.sound_write) begin
            if (doc_stores!=doc_acks+1 || aux_ram['hBFEC]!==0 ||
                corrupt_doc_sample || drop_doc_sample)
                $fatal(1,"guest acknowledged before native sound write and command clear");
            doc_acks++;
        end
        if (ack && valid && active && !vector_n && rw) begin
            $display("VECTOR %h -> %h",address,rdata);
            if (address[15:0]==16'hFFFC || address[15:0]==16'hFFFD) vector_reads++;
            if (address[15:0]==16'hFFEA || address[15:0]==16'hFFEB) nmi_reads++;
            if (!shadow[6] && dma_bank!=8'hFF) $fatal(1,"wrong physical vector bank");
        end
        if (phase==period-1 && owns && bus_out.wr_addr_rw_en && io) last_io<=offset;
        if (irq_n==0 && main_ram[16'h0300]!=0) irq_n<=1;
    end
    // Count CPU completions, including the cycles that need no FIFO request.
    // Trace only valid bus cycles. The sample includes data and vector pulls.
    int trace_fd, guest_cycles, local_hits, internal_cycles;
    wire [23:0] guest_addr = vtw.acc_island_i.a;
    wire guest_opcode = vtw.acc_island_i.vpa && vtw.acc_island_i.vda && vtw.acc_island_i.rw;
    always @(posedge cclk) if (run && vtw.acc_island_i.crst_n && vtw.acc_island_i.ce) begin
        guest_cycles++;
        if (vtw.acc_island_i.free_hit) begin
            local_hits++;
            if (!vtw.acc_island_i.vector_n || guest_addr[23:17] != 7'h7F ||
                vtw.acc_island_i.l0_byte !== (guest_addr[16] ?
                    rom_ff[guest_addr[15:0]] : rom_fe[guest_addr[15:0]]))
                $fatal(1,"invalid local ROM read at %h",guest_addr);
        end
        if (vtw.acc_island_i.free_store || vtw.acc_island_i.tick_only)
            $fatal(1,"guest posted a GS store or Disk II tick");
        if (vtw.acc_island_i.free_idle) internal_cycles++;
        if (trace_fd && (vtw.acc_island_i.is_read || vtw.acc_island_i.is_store))
            $fdisplay(trace_fd,"%06h %b%b%b%b %02h",guest_addr,vtw.acc_island_i.rw,
                vtw.acc_island_i.vpa,vtw.acc_island_i.vda,vtw.acc_island_i.vector_n,
                vtw.acc_island_i.rw ? vtw.acc_island_i.accelerator_cpu.D_IN : vtw.acc_island_i.wdata);
        if (guest_opcode) begin
            recent_pc[rom_fetches%16]=guest_addr;
            rom_fetches++;
            if (guest_addr[23:16]==8'hFF) watched_ff++;
            if (guest_addr[23:16]==8'hFE) watched_fe++;
        end
    end
    task automatic pulse_start;
        @(negedge clk); start=1;
        @(negedge clk); start=0;
    endtask
    // Count actual writes on the motherboard bus. The guest can finish
    // 32 cycles while the controller sees a much longer interval.
    task automatic check_floppy;
        int writes, previous, shifts, mode_changes;
        bit drive35;
        logic [7:0] expected;
        writes=0; shifts=0; mode_changes=0; drive35=0;
        if (!native_floppy) pulse_start();
        for (int tick=0; tick<15000; tick++) begin
            do @(negedge clk); while (phase!=period-1);
            if (disk_timing && (drive35 || !owns || native_floppy))
                $fatal(1,"unexpected timing mode or premature handback");
            if ((owns ? bus_out.wr_addr_rw_en : host_ce && host_vda) && io) begin
                if (!mem_rw && offset==16'hC031) begin
                    drive35=byte_out[6];
                    mode_changes++;
                end
                if (offset==16'hC0EC && mem_rw) shifts++;
                if (offset==16'hC0ED && !mem_rw) begin
                    expected=writes<65 ? 8'h80+writes : writes<130 ? 8'hD5 : 8'hAA;
                    if (owns==native_floppy || disk_timing==native_floppy ||
                        byte_out!==expected || shifts!=writes)
                        $fatal(1,"floppy byte %0d data=%h shifts=%0d",writes,byte_out,shifts);
                    if (writes%65 && tick-previous!=32)
                        $fatal(1,"floppy byte %0d took %0d PHI0 cycles",writes,tick-previous);
                    previous=tick;
                    writes++;
                end
            end
            if (main_ram[16'h0302]==8'h5A) begin
                if (writes!=195 || shifts!=195 || disk_timing || mode_changes!=2 ||
                    (!native_floppy && (!run || !vtw.acc_island_i.free_q)))
                    $fatal(1,"floppy exit writes=%0d shifts=%0d timing=%b",writes,shifts,disk_timing);
                $display("PASS GS floppy: 3 x 64 intervals of 32 PHI0 cycles, 195 bytes and release");
                return;
            end
        end
        $fatal(1,"floppy timeout status=%h fetch=%h writes=%0d",status,last_fetch,writes);
    endtask
    initial begin
        floppy=$test$plusargs("FLOPPY");
        native_floppy=floppy && $test$plusargs("NATIVE");
        pio=$test$plusargs("PIO");
        fault=$test$plusargs("SP_FAULT");
        real_rom=$test$plusargs("ROM01");
        if ($test$plusargs("PHI975")) period=130;
        if ($test$plusargs("GUEST_TRACE")) trace_fd=$fopen("guest.trace","w");
        void'($value$plusargs("OPCODES%d",rom_goal));
        foreach (main_ram[i]) begin
            main_ram[i]=0; aux_ram[i]=0; slow_ram[i]=0; expansion[i]=0;
            rom_ff[i]=8'hDB; rom_fe[i]=8'hDB;
        end
        $readmemh("GSBOOT.mem",main_ram,16'h2000);
        $readmemh("gs_vtw_slot.mem",gs_slot);
        $readmemh("smartport_a2retronet_style_c700.mem",cn);
        $readmemh("smartport_a2retronet_style_c800.mem",c8);
        $readmemh("prodos_block0.mem",block0);
        if (real_rom) begin
            $readmemh("private_rom_ff.mem",rom_ff);
            $readmemh("private_rom_fe.mem",rom_fe);
        end else begin
            $readmemh("gs_boot_fixture.mem",rom_ff,16'hF800);
            rom_ff['hC700]='h42;
            rom_ff['hFFFC]=0; rom_ff['hFFFD]='hF8;
            rom_ff['hFFEE]='h60; rom_ff['hFFEF]=4;
            rom_ff['hFFEA]='h68; rom_ff['hFFEB]=4;
            // INC $0300 / RTI and INC $0301 / RTI. LC RAM vectors are zero.
            main_ram['h460]='hEE; main_ram['h461]=0; main_ram['h462]=3; main_ram['h463]='h40;
            main_ram['h468]='hEE; main_ram['h469]=1; main_ram['h46A]=3; main_ram['h46B]='h40;
        end
        repeat(30) @(negedge clk);
        reset_n=1;
        if (floppy) begin
            $readmemh("gs_floppy_fixture.mem",main_ram,16'h0800);
            rom_ff[16'hFFFD]=8'h08;
            check_floppy();
            $finish;
        end
        allowed=0;
        pulse_start();
        if (busy || bus_out.assert_dma) $fatal(1,"started without permission");
        allowed=1;
        pulse_start();
        fork
            begin
                if (real_rom) begin
                    wait(last_fetch=={8'd0,8'd0,rom_ff['hFFFD],rom_ff['hFFFC]});
                    wait(rom_fetches>=rom_goal && selectors>=3);
                    $display("TIMING ROM01 reset=%h%h last=%h opcode_fetches=%d selectors=%d",
                        rom_ff['hFFFD],rom_ff['hFFFC],recent_pc[(rom_fetches-1)%16],rom_fetches,selectors);
                    if (rom_goal>100) begin
                        $display("ROM01 last_io=%h banks FF/FE=%d/%d", last_io,watched_ff,watched_fe);
                        for (int i=0;i<16;i++) $display("PC %h",recent_pc[(rom_fetches+i)%16]);
                    end
                end else begin
                    wait(last_fetch==24'h000801);
                    $display("TIMING SmartPort CTRL to $0801 pio=%b fault=%b elapsed_ns=%0d",
                             pio,fault,$time-disk_start);
                    if (sp_busy || (pio ? sp_bytes!=0 : fault ? sp_bytes!=91 : sp_bytes!=512) ||
                        (pio || fault ? sp_commits!=0 || data_index!=512 : sp_commits!=1 ||
                         data_index!=0 || sp_bursts!=8))
                        $fatal(1,"SmartPort bytes=%0d commits=%0d pops=%0d",sp_bytes,sp_commits,data_index);
                    for (int i=0;i<512;i++) if (main_ram['h800+i]!==block0[i])
                        $fatal(1,"boot block differs at %d",i);
                    if (expansion['hC037]!=8'h79 || aux_ram['hBFE0]!=8'hA9 ||
                        main_ram['hC037]!=8'h40 || main_ram['h300]!=1 || main_ram['h301]!=1 ||
                        nmi_reads!=2 || disk_commands!=1)
                        $fatal(1,"expansion=%h helper=%h flat=%h irq=%h nmi=%h vectors=%d disk=%d",
                            expansion['hC037],aux_ram['hBFE0],main_ram['hC037],
                            main_ram['h300],main_ram['h301],nmi_reads,disk_commands);
                    if (doc_stores!=7 || doc_acks!=7 || doc_reads!=35 ||
                        doc_pointer!==16'h12E0 || doc_control!==8'h05 ||
                        osc_control[0]!==1 || osc_control[1]!==1 ||
                        aux_ram['hBFEC]!==0 || aux_ram['hBFF3]!==8'hE0 ||
                        expansion['hC03C]!==8'h79 || main_ram['hC03E]!==8'h40)
                        $fatal(1,"Sound GLU sequence count %d/%d/%d pointer %h control %h",
                            doc_stores,doc_acks,doc_reads,doc_pointer,doc_control);
                    if (local_hits==0 || internal_cycles==0 || ram_hits==0 || expansion_hits==0 || cache_handoffs==0 ||
                        test_ram_reads!=3 || !update_on_handback)
                        $fatal(1,"local/ROM/RAM hits=%d/%d/%d, physical test reads=%d",local_hits,rom_hits,ram_hits,test_ram_reads);
                    $display("TIMING Sound GLU: %0d native writes, %0d acknowledgments, %0d guest data reads, pointer %h",
                        doc_stores,doc_acks,doc_reads,doc_pointer);
                end
                if (vector_reads!=2 || host_resets<2) $fatal(1,"missing vector or host handoff");
                if (trace_fd) begin
                    $fclose(trace_fd);
                    trace_fd=0;
                end
                $display("TIMING guest ns=%0.2f cycles=%0d local_reads=%0d local_internal=%0d handoffs=%0d",
                    $realtime,guest_cycles,local_hits,internal_cycles,cache_handoffs);
                $display("TIMING GS cache ROM hits=%0d base RAM hits=%0d expansion code hits=%0d physical transfers=%0d",
                    rom_hits,ram_hits,expansion_hits,transfers);
                @(negedge clk); stop=1;
                @(negedge clk); stop=0;
                wait(finished);
                if (run || bus_out.assert_dma || write_cycle || status[7:5]) $fatal(1,"stop failed");
                pulse_start();
                wait(bus_out.wr_addr_rw_en);
                @(negedge clk); revoke=1;
                @(negedge clk);
                if (busy || status[7:5]!=4 || bus_out.assert_dma || write_cycle) $fatal(1,"grant loss");
                if (!real_rom) begin
                    @(negedge clk); revoke=0; corrupt_doc_sample=1;
                    pulse_start();
                    wait(finished);
                    if (run || bus_out.assert_dma || write_cycle || status[7:5]!=5 ||
                        doc_stores!=8 || doc_acks!=7) $fatal(1,"bad native write accepted");
                    @(negedge clk); corrupt_doc_sample=0; drop_doc_sample=1;
                    doc_acks=0; doc_stores=0;
                    pulse_start();
                    wait(finished);
                    if (run || bus_out.assert_dma || write_cycle || status[7:5]!=1 ||
                        doc_stores!=1 || doc_acks!=0) $fatal(1,"missing native write accepted or retried");
                    $display("TIMING Sound GLU: corrupt sample and missing sample both stop without retry");
                end
                $display("PASS GS boot: vectors, cached reads, physical writes and handback");
                $finish;
            end
            begin
                repeat(4000000+(rom_goal*16+30000)*period) @(posedge clk);
                $fatal(1,"timeout status=%h bus=%h/%h host=%h guest=%h fetch=%h count=%d irq=%h nmi=%h disk=%d byte=%d",
                    status,dma_bank,offset,host_address,address,last_fetch,transfers,main_ram['h300],main_ram['h301],disk_commands,data_index);
            end
        join
    end
endmodule
