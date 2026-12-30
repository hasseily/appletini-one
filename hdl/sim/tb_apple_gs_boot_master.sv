`timescale 1ns/1ps
module tb_apple_gs_boot_master;
    logic clk=0, reset_n=0, start=0, stop=0, allowed=1, revoke=0;
    always #3.75 clk = !clk;
    // Keep a short bus period for regression runs. 130 fabric clocks
    // give a 975 ns PHI0 period for the optional boot measurement.
    int period=16, phase=0;
    always @(posedge clk) phase <= phase==period-1 ? 0 : phase+1;
    wire phi=phase>=period/2;
    globals::AppleBus_read bus_in;
    globals::AppleBus_write bus_out, normal_bus;
    wire run, ack, busy, finished, valid, active, rw, vpa, vda, vector_n, write_cycle;
    wire disk_timing;
    wire guest_slow, ram_fill, ram_flush;
    wire [31:0] disk_status;
    wire sp_forward_scb;
    wire [23:0] address, host_address;
    wire [7:0] wdata, rdata, write_data, host_wdata;
    wire [31:0] status, last_fetch, transfers, gs_retired_cycles;
    logic [8:0] trace_index = 0;
    logic [23:0] trace_skip = 0;
    wire [9:0] trace_count;
    wire [63:0] trace_data;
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
    int rom_hits, test_ram_reads;
    int cache_handoffs;
    logic a14_low_start=0;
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
    // The native CPU finishes $BFD5 before the B1 grant. Stopping it
    // on the earlier address request replays $BFD5 at every release.
    wire host_ce=phase==period-1 && !owns;
    logic [7:0] native_data, memory_data, reply;
    logic [15:0] sp_base;
    logic [7:0] sp_base_bank;
    wire [23:0] sp_target = {sp_base_bank, sp_base};
    wire crossing = sp_target == 24'h04FFF7;
    wire aux_block = sp_base_bank == 1;
    int aux_commits, aux_retries, aux_video;
    int cpu_scb, dma_scb;
    wire scb_block = sp_target == 24'h019CF9;
    wire scb_offset = offset >= 16'h9D00 && offset <= 16'h9DC7;
    wire dma_scb_store = aux_block && !shadow[3] && scb_offset;
    wire [23:0] sp_local_addr;
    wire [7:0] sp_local_byte;
    wire sp_local, sp_local_valid, sp_local_last, sp_local_ready, sp_next_bank;
    int cross_commits;
    logic [7:0] sp_status=0;
    logic sp_start=0, sp_to_ram=1;
    bit saved_block;
    bit pio, fault, floppy, native_floppy, sizing, sizing_rom3;
    logic [1:0] ram_mode;
    bit private_video, video_rom01;
    wire video_local, video_valid;
    wire [16:0] video_addr;
    wire [7:0] video_data;
    int local_graphics, local_text, local_palette, local_dma;
    int fill_count, fill_retired, fill_overlap;
    bit fill_read, fill_tail, fill_io;
    realtime fill_start;
    globals::gs_ram_map_t gs_ram_map;
    wire gs_line_req, gs_line_ack;
    wire gs_probe, gs_probe_hit, gs_probe_blocked;
    wire [23:3] gs_probe_addr;
    wire [63:0] gs_probe_data;
    wire [63:0] gs_cpu_wline;
    wire extended, sh_en, sh_we, sh_word_we, line_valid, line_rw;
    wire [16:0] sh_addr;
    wire [7:0] sh_wdata, sh_rdata;
    wire [23:0] line_addr;
    wire [63:0] line_wdata;
    logic [63:0] line_rdata;
    logic line_accept=0, line_done=0;
    logic [63:0] psram [0:2097151];
    // Update this reference on guest stores and fabric writes, independently
    // of the two CPU lines. Check the merged data on every writeback.
    logic [63:0] expected_ram [0:2097151];
    // XSim implements the large backing arrays as sparse memories.
    // Seed complete lines on first touch, including preserved lanes.
    task automatic seed_line(input logic [20:0] index);
        if ($isunknown(psram[index])) begin
            psram[index] = 64'hA6D25930_1D0BE34F ^ 64'(index);
            expected_ram[index] = psram[index];
        end
    endtask
    logic [7:0] local_main [65536];
    bit full_copy, map_test;
    int map_reads, map_hits, slot_reads, c8_reads, c3_reads;
    int slow_calls, first_call_grant, slow_grants, slow_lines, slow_bus;
    realtime first_call_time;
    bit physical_dispatch;
    bit [3:0] high_hits;

    function automatic logic [7:0] fixture_rom(input logic [23:0] a);
        if (map_test && a[15:0]==16'h1234) return a[23:16];
        return a[16] ? rom_ff[a[15:0]] : rom_fe[a[15:0]];
    endfunction
    wire installed_rom3 = rom_ff[16'hFB59] == 3;
    int delay_count, line_ops, rom_writes, slow_writes;
    always @(posedge clk) begin
        line_accept <= 0;
        line_done <= 0;
        if (delay_count > 0) begin
            delay_count--;
            if (!delay_count) line_done <= 1;
        end else if (line_valid && line_addr[23:18] == 6'h3F) begin
            if (line_rw!==run || line_addr[2:0] || (!line_addr[17] && !installed_rom3))
                $fatal(1,"bad local ROM command %h",line_addr);
            line_accept <= 1;
            delay_count=19;
            if (!line_rw) begin
                if (!full_copy || line_addr!==(24'hFC0000 | ((24'h020000 + 8*rom_writes) & 24'h03FFFF)))
                    $fatal(1,"unexpected startup write %h",line_addr);
                psram[line_addr[23:3]] <= line_wdata;
                rom_writes++;
            end else if (full_copy) begin
                if (rom_writes!=(installed_rom3 ? 32768 : 16384)) $fatal(1,"short copy");
                line_rdata <= psram[line_addr[23:3]];
            end else begin
                // The remaining CPU cases start with a populated image.
                for (int lane=0; lane<8; lane++)
                    line_rdata[8*lane +: 8] <= fixture_rom(line_addr+lane);
            end
        end else if (line_valid && line_addr[23:17] == 7'h70) begin
            if ((!full_copy && !map_test) || !busy || line_addr[2:0] || line_addr[15:0]>=16'hC000)
                $fatal(1,"unexpected slow PSRAM command %h",line_addr);
            line_accept <= 1;
            delay_count=19;
            if (!run) begin
                if (line_rw) $fatal(1,"read before slow copy");
                for (int k=0;k<8;k++)
                    if (line_wdata[8*k+:8] !== slow_ram[line_addr[15:0]+k])
                        $fatal(1,"bad slow RAM seed %h",line_addr);
                slow_writes++;
            end else begin
                slow_lines++;
                if (!line_rw && gs_line_req && line_wdata!==expected_ram[line_addr[23:3]])
                    $fatal(1,"slow line mismatch at %h",line_addr);
            end
            if (line_rw) line_rdata <= psram[line_addr[23:3]];
            else begin
                psram[line_addr[23:3]] <= line_wdata;
                expected_ram[line_addr[23:3]] <= line_wdata;
            end
        end else if (line_valid) begin
            if (!busy || line_addr[2:0] || line_addr < 24'h020000 ||
                line_addr >= (extended ? 24'hE00000 : 24'h800000))
                $fatal(1,"bad local PSRAM operation at %h",line_addr);
            line_accept <= 1;
            line_ops++;
            delay_count=19;
            seed_line(line_addr[23:3]);
            if (line_rw) line_rdata <= psram[line_addr[23:3]];
            else begin
                if (gs_line_req && line_wdata !== expected_ram[line_addr[23:3]])
                    $fatal(1,"bad writeback at %h: %h expected %h",
                           line_addr,line_wdata,expected_ram[line_addr[23:3]]);
                expected_ram[line_addr[23:3]] <= line_wdata;
                psram[line_addr[23:3]] <= line_wdata;
            end
        end
        if (sh_en && sh_we && !sh_addr[16]) begin
            if (sh_word_we)
                for (int j=0; j<4; j++) local_main[sh_addr+j] <= 0;
            else local_main[sh_addr] <= sh_wdata;
        end
    end
    int sp_bytes, sp_bursts, sp_commits, boot_dma_requests;
    time disk_start, dma_start;
    wire [7:0] sp_bank;
    wire sp_request, sp_grant, sp_bank_valid, sp_copy, sp_busy, sp_finished, sp_step, sp_success, sp_write;
    wire video_ready = sp_copy || phase == 0 || phase > 4;
    wire local_fill = video_valid && video_ready && video_addr[16:10]==7'h08;
    wire physical_fill = owns && phase==period-1 && write_cycle && dma_bank==0 &&
                         offset[15:10]==6'h08;
    // Count CPU progress at retirement, independently of both the fabric
    // acknowledgement and the actual store on the motherboard pins.
    always @(posedge clk) if (run && !real_rom && !sizing && !floppy) begin
        if (dut.capture && !rw && address==24'h002000) fill_start=$realtime;
        if (vtw.acc_island_i.crst_n && vtw.acc_island_i.ce) begin
            if (vtw.acc_island_i.is_store && vtw.acc_island_i.a[23:10]==14'h0008)
                fill_retired++;
            else if (!private_video && fill_retired>fill_count && !physical_fill &&
                     vtw.acc_island_i.free_hit)
                fill_overlap++;
        end
        if (local_fill || physical_fill) begin
            if (fill_count>=1024 || local_fill!=private_video || physical_fill==private_video ||
                (physical_fill && (!bus_out.wr_addr_rw_en || mem_rw || aux_write || shadow[1])) ||
                (local_fill ? video_addr[9:0] : offset[9:0]) !== {fill_count[1:0],fill_count[9:2]} ||
                (local_fill ? video_data : byte_out) !== fill_count[9:2])
                $fatal(1,"wrong HGR destination, address or byte at %0d",fill_count);
            fill_count++;
            // Include the last PHI0 store or renderer handshake in the time.
            if (fill_count==1024)
                $display("TIMING HGR 1024 stores private=%b ns=%0.2f overlap=%0d",
                         private_video,$realtime-fill_start,fill_overlap);
        end
        if (!private_video && owns && phase==period-1 && bus_out.wr_addr_rw_en &&
            fill_retired && !fill_io) begin
            // gs_boot_fixture reads slow RAM, writes $2400, then inhibits
            // HGR shadowing. Neither the read nor the switch may pass a store.
            if (mem_rw && {dma_bank,offset}==24'hE023FE) begin
                if (fill_read || fill_retired!=1024 || fill_count!=1024 || slow_ram['h23FE]!==8'hFE)
                    $fatal(1,"HGR slow read before drain, retired=%d physical=%d",fill_retired,fill_count);
                if (!fill_overlap)
                    $fatal(1,"no private CPU read retired while a mirrored HGR store was pending");
                fill_read=1;
            end
            if (!mem_rw && {dma_bank,offset}==24'h002400) begin
                if (!fill_read || fill_tail || byte_out!==8'h72)
                    $fatal(1,"HGR tail store out of order");
                fill_tail=1;
            end
            if (!mem_rw && io && offset==16'hC035) begin
                if (!fill_tail || slow_ram['h2400]!==8'h72 || byte_out!==8'h02)
                    $fatal(1,"SHADOW changed before the last HGR store");
                fill_io=1;
            end
        end
    end
    wire [7:0] sp_wdata, sp_byte;
    globals::AppleBus_write sp_bus;
    wire sp_poll = bus_in.serve_en && slot && mem_rw && offset == 16'hCFF5;
    // Local blocks have no /M2SEL sample. Revoke just the block transfer
    // at the same byte that the physical fault test rejects on the pins.
    wire local_fault = fault && sp_target==24'h000800 && sp_to_ram && sp_local && sp_bytes==91;
    apple_gs_smartport_dma dma (
        .clk, .rstn(reset_n), .allowed(allowed && run && !local_fault), .bus_in, .data_tick(phase==period-2),
        .guest(busy), .guest_bank_valid(sp_bank_valid), .guest_bank(sp_bank), .guest_grant(sp_grant),
        .guest_map(gs_ram_map), .guest_poll(1'b0),
        .guest_byte(sh_rdata), .guest_extended(extended),
        .next_bank(sp_next_bank), .local_active(sp_local), .local_valid(sp_local_valid),
        .local_last(sp_local_last), .local_addr(sp_local_addr),
        .local_ready(sp_local_ready), .local_byte(sp_local_byte),
        .guest_private_video(video_local), .guest_forward_scb(sp_forward_scb),
        .guest_request(sp_request), .guest_copy(sp_copy),
        .start(sp_start), .poll(sp_poll), .to_ram(sp_to_ram), .base(sp_target),
        .payload(block0[sp_bytes%512]), .busy(sp_busy), .finished(sp_finished),
        .success(sp_success), .step(sp_step), .ram_byte(sp_byte), .bus_out(sp_bus),
        .write_cycle(sp_write), .write_data(sp_wdata)
    );
    always_comb begin
        reply = offset<16'hC800 ? cn[offset[7:0]] : c8[offset[10:0]];
        case (offset)
            16'hCFF0: reply = saved_command==8'h40 ? 1 :
                (data_index<0 ? 0 : block0[data_index%512]);
            16'hCFF1: reply = !pio && (saved_command==1 || saved_command==2) && data_index==0 ? 8'h90 : 8'h80;
            16'hCFF5: reply = sp_next_bank ? 8'h02 : sp_status;
            default: ;
        endcase
        if (selected==8'hFF || (io_bank && offset>=16'hD000 && !lc_ram))
            memory_data=rom_ff[offset];
        else if (selected==8'hFE) memory_data=rom_fe[offset];
        else if (busy && selected==8'hFC) memory_data=rom_fe[offset];
        else if (busy && selected==8'hFD) memory_data=rom_ff[offset];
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
            // An external test card drives a distinct byte at C300.
            16'hC300: memory_data=map_test ? 8'h3E : rom_ff[offset];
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
        bus_in.m2sel=!(io || selected[7:1]==7'h70);
        // The native STA still sets dma_bank below. A real IIgs does
        // not select the slot for that store between DMA grants.
        if (!owns && !mem_rw && offset==16'hC037) bus_in.m2sel=1;
        if (fault && sp_target==24'h000800 && sp_to_ram && sp_copy && sp_bytes==91) bus_in.m2sel=0;
        bus_in.serve_en=phase==period-6 && !bus_in.m2sel;
        bus_in.data_en=phase==period-2 && !bus_in.m2sel && (owns || host_vda || host_vpa);
    end
    P65C816 motherboard (
        .CLK(clk), .RST_N(reset_n), .CE(host_ce), .RDY_IN(1'b1),
        .NMI_N(1'b1), .IRQ_N(1'b1), .ABORT_N(1'b1), .D_IN(native_data),
        .D_OUT(host_wdata), .A_OUT(host_address), .WE(host_rw), .VPA(host_vpa), .VDA(host_vda)
    );
    logic [7:0] live_divider = 0;
    wire gs_gfx_we;
    wire [15:0] gs_gfx_waddr, gs_gfx_raddr;
    wire [8:0] gs_gfx_wdata, gs_gfx_rdata;
    vtw_core_top vtw (
        .gs_gfx_owner(video_local),
        .gs_gfx_we, .gs_gfx_waddr, .gs_gfx_wdata, .gs_gfx_raddr, .gs_gfx_rdata,
        .gs_pace_divider(live_divider),
        .clk(clk), .rstn(reset_n),
        .enable(1'b0), .core_run(1'b0), .cpu_65c02(1'b0), .virtual_motherboard(1'b0),
        .pause(1'b0), .assert_apple_res(1'b0), .host_is_iiplus(1'b0),
        .ab_read(bus_in), .ab_write(normal_bus), .gs_test_run(run), .gs_boot_run(run), .gs_retired_cycles,
        .gs_disk_timing(disk_timing),
        .gs_guest_slow(guest_slow), .gs_ram_fill(ram_fill), .gs_ram_flush(ram_flush),
        .gs_ram_map, .gs_line_req, .gs_line_ack, .gs_cpu_wline,
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_blocked, .gs_probe_data,
        .gs_extended(extended), .gs_ram_line(line_wdata),
        .sh_en, .sh_we, .sh_word_we, .sh_addr({1'b0,sh_addr}), .sh_wdata,
        .sh_wdata32(32'b0), .sh_rdata,
        .gs_vector_n(vector_n), .gs_test_valid(valid), .gs_test_addr(address),
        .gs_test_wdata(wdata), .gs_test_rw(rw), .gs_test_vda(vda),
        .gs_test_vpa(vpa), .gs_test_active(active), .gs_test_ack(ack), .gs_test_rdata(rdata)
    );
    // PHI0 is high for eight clocks in the short period.
    apple_gs_boot_master #(.A14_DELAY(6'd2), .SHARED_GRAPHICS(1'b1)) dut (
        .gs_gfx_we, .gs_gfx_waddr, .gs_gfx_wdata, .gs_gfx_raddr, .gs_gfx_rdata,
        .ram_mode, .fast_extended(extended),
        .guest_slow, .ram_fill, .ram_flush,
        .private_video, .video_local, .video_valid, .video_addr, .video_data, .video_ready,
        .sp_to_ram,
        .sh_en, .sh_we, .sh_word_we, .sh_addr, .sh_wdata, .sh_rdata,
        .gs_probe, .gs_probe_addr, .gs_probe_hit, .gs_probe_blocked, .gs_probe_data,
        .ram_map(gs_ram_map), .cpu_line(gs_line_req), .cpu_wline(gs_cpu_wline), .cpu_ack(gs_line_ack),
        .line_valid, .line_rw, .line_addr, .line_wdata, .line_accept, .line_done, .line_rdata,
        .clk(clk), .rstn(reset_n), .start(start), .stop(stop), .allowed(allowed),
        .disk_tick(phase==period-12), .disk_data(memory_data),
        .external_disk(1'b0), .disk_timing, .disk_status, .sp_forward_scb,
        .bus_in(bus_in), .data_tick(phase==period-2), .slot_reply(slot), .slot_data(reply),
        .sp_request, .sp_copy, .sp_finished, .sp_write, .sp_grant, .sp_bank_valid, .sp_bank,
        .sp_local, .sp_local_valid, .sp_local_last, .sp_local_addr,
        .sp_local_ready, .sp_local_byte, .sp_payload(block0[sp_bytes%512]),
        .sp_addr(sp_bus.wr_addr), .sp_wdata,
        .bus_out(bus_out), .write_cycle(write_cycle), .write_data(write_data),
        .valid(valid), .active(active), .rw(rw), .vpa(vpa), .vda(vda), .vector_n(vector_n),
        .address(address), .wdata(wdata), .run(run), .ack(ack), .busy(busy),
        .trace_index, .trace_data, .trace_count, .trace_skip,
        .finished(finished), .rdata(rdata), .status(status), .last_fetch(last_fetch), .transfers(transfers)
    );
    // The fixture covers private and mirrored blocks, RAM saves and an
    // inhibited repeat of the same SCB buffer. Only visible writes need B1.
    wire aux_physical = sp_to_ram && ((scb_block && !shadow[3]) ||
                        (!private_video && (sp_base==16'h0BEE || sp_base==16'h9F00)));
    int local_bytes;
    always @(posedge clk) begin
        if (!bus_out.assert_dma) owns<=0;
        else if (phase==0) owns<=1;
        sp_start <= 0;
        if (sp_step) begin
            if (!sp_to_ram && (crossing || aux_block) && sp_byte !== block0[sp_bytes])
                $fatal(1,"block write mismatch at %h byte %d",sp_target,sp_bytes);
            if (!sp_to_ram && !crossing && !aux_block && (sp_byte !== local_main[sp_base+sp_bytes] ||
                               main_ram[sp_base+sp_bytes] !== 0))
                $fatal(1,"bad save byte %0d: local=%h sent=%h",sp_bytes,local_main[sp_base+sp_bytes],sp_byte);
            sp_bytes <= sp_bytes+1;
        end
        if (sp_grant && !sp_copy && phase==0) sp_bursts++;
        if (sp_finished) begin
            sp_status <= {7'b0,sp_success};
            if (crossing) begin
                if (!sp_success || sp_bytes!=512 || sp_bursts!=0)
                    $fatal(1,"cross-bank DMA bytes=%0d bursts=%0d",sp_bytes,sp_bursts);
                cross_commits++;
            end else if (aux_block) begin
                if (sp_base == 16'hBDE1) begin
                    if (sp_success || sp_bytes || sp_bursts) $fatal(1,"DMA touched the handoff loop");
                    aux_retries++;
                end else begin
                    if (!sp_success || sp_bytes!=512 || sp_bursts!=(aux_physical ? 8 : 0) ||
                        aux_video != (private_video && sp_to_ram ?
                            (scb_block && !shadow[3] ? 512 : sp_base == 16'h9F00 ? 256 :
                             sp_base == 16'h0BEE && !video_rom01 ? 18 : 0) : 0))
                        $fatal(1,"aux DMA %h bytes=%0d bursts=%0d video=%0d",sp_target,sp_bytes,sp_bursts,aux_video);
                    if (private_video && dma_scb != (scb_block && sp_to_ram && !shadow[3] ? 200 : 0))
                        $fatal(1,"wrong physical SCB count for %h: %0d",sp_target,dma_scb);
                    aux_commits++;
                end
            end else if (sp_success && sp_to_ram) sp_commits++;
            if (!crossing && !aux_block && !sp_to_ram) begin
                if (!sp_success || sp_bytes!=512 || sp_bursts!=0 || local_main['h1000]!==8'h5C ||
                    local_main['h1040]!==8'h81 || local_main['h11FF]!==8'hDA)
                    $fatal(1,"private block save failed");
                saved_block=1;
            end
            if (sp_target[23:17]==0 && local_bytes!=(sp_bursts ? 0 : sp_bytes))
                $fatal(1,"local DMA %h accesses=%0d steps=%0d",sp_target,local_bytes,sp_bytes);
            $display("TIMING SmartPort DMA bytes=%0d bursts=%0d success=%b elapsed_ns=%0d addr=%h to_ram=%b",
                     sp_bytes,sp_bursts,sp_success,$time-dma_start,sp_target,sp_to_ram);
        end
        if (sp_local && sp_target[23:17]==0) begin
            if (sp_request || sp_copy || sp_grant || line_valid)
                $fatal(1,"local low-bank DMA requested the bus or PSRAM");
            if (sh_en) begin
                if (sh_addr!==sp_target+local_bytes || sh_we!==sp_to_ram ||
                    (sh_we && sh_wdata!==block0[local_bytes]))
                    $fatal(1,"bad local DMA port at %h byte %0d",sh_addr,local_bytes);
                local_bytes++;
            end
        end
        if (video_valid && video_ready) begin
            if (!private_video) $fatal(1,"unexpected private write");
            if (sp_busy && aux_block) begin
                if (video_addr !== sp_target + aux_video || video_data !== block0[aux_video])
                    $fatal(1,"wrong auxiliary video store %h at %0d",video_addr,aux_video);
                aux_video++;
            end
            if (video_addr=='h2400 && video_data=='h72) local_graphics++;
            if (video_addr=='h400 && video_data=='h35) local_text++;
            if (video_addr=='h19E00 && video_data=='h7B) local_palette++;
            if (video_addr>='h800 && video_addr<'hA00) local_dma++;
        end
        // A device store starts at a RAM address and ends at the register.
        if (private_video && owns && write_cycle && dut.state!=dut.A14_WRITE &&
            (offset>='h400 && offset<'hC00 || offset>='h2000 && offset<'hA000) && !scb_offset)
            $fatal(1,"private video write leaked to GS at %h:%h",dma_bank,offset);
        if (sp_copy && (!owns || !run || write_cycle!==(sp_to_ram && (!video_local || dma_scb_store)) || ack ||
                        {dma_bank,offset} != sp_target+sp_bytes+sp_step || dut.grant_cycles[7]))
            $fatal(1,"bad delegated copy at %h:%h, byte %0d",dma_bank,offset,sp_bytes);
        if (sp_copy && phase==period-2 &&
            (!sh_en || sh_addr !== {dma_bank[0],offset} || sh_we != sp_to_ram ||
             (sp_to_ram && sh_wdata !== block0[sp_bytes])))
            $fatal(1,"bad private DMA port at %h:%h, %h",dma_bank,offset,sh_addr);
        if (sp_bus.assert_dma || sp_bus.wr_addr_rw_en) $fatal(1,"second GS master");
        if (bus_out.wr_addr_rw_en && !owns) $fatal(1,"drive without ownership");
        if (normal_bus.assert_dma || normal_bus.wr_addr_rw_en) $fatal(1,"legacy vTW drove bus");
        if (dut.state==dut.DISPATCH && dut.grant_cycles[7]) cache_handoffs++;
        if (dut.state==dut.CACHE_LOOKUP && valid && dut.issue_rom && dut.rom_hit) rom_hits++;
        if (!real_rom && owns && phase==period-1 && bus_out.wr_addr_rw_en && mem_rw &&
            selected==0 && offset==16'h1234) test_ram_reads++;
        if (map_test && run && owns && bus_out.wr_addr_rw_en && phase==period-1 &&
            dma_bank[7:1]==7'h70 && (offset<16'h0400 || offset[15:8]==8'h1D)) begin
            slow_bus++;
            if (!physical_dispatch)
                $fatal(1,"dispatcher access reached the motherboard at %h:%h",dma_bank,offset);
        end
        if (map_test && run && phase==period-1 && owns && bus_out.wr_addr_rw_en && mem_rw) begin
            // Only the external reads in gs_rom_map_fixture may get here.
            if (offset==16'hC700) slot_reads++;
            if (offset==16'hC800) c8_reads++;
            if (offset==16'hC300) c3_reads++;
            if (offset>=16'hD000 || (offset>=16'hC071 && offset<=16'hC07F))
                $fatal(1,"mapped ROM escaped to the slot at %h:%h",selected,offset);
        end
        if (phase==period-1 && reset_n && (owns ? bus_out.wr_addr_rw_en : host_ce && (host_vda || host_vpa))) begin
            // A guest Sound GLU store is one card write cycle in a slow
            // bank. It starts with A14 low and ends at the register.
            if (doc && !mem_rw) begin
                if (!owns || !a14_low_start || selected[7:1]!=7'h70 || !valid || rw || !active || !vda ||
                    address[15:0]!==offset || wdata!==byte_out || doc_stores!=doc_acks)
                    $fatal(1,"unexpected sound store %h=%h guest=%h",offset,byte_out,address);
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
                if (owns && private_video && scb_offset && !real_rom && !sizing && !floppy) begin
                    if (sp_copy) begin
                        if (dma_bank!=1 || offset!=16'h9D00+dma_scb || byte_out!==block0[sp_bytes])
                            $fatal(1,"bad DMA SCB %h:%h=%h",dma_bank,offset,byte_out);
                        dma_scb++;
                    end else begin
                        case (cpu_scb)
                            200: if ({dma_bank,offset,byte_out}!==32'h019D00C0) $fatal(1,"fast SCB");
                            201: if ({dma_bank,offset,byte_out}!==32'h009DC7C0 || !aux_write) $fatal(1,"RAMWRT SCB");
                            202: if ({dma_bank,offset,byte_out}!==32'hE19D0080) $fatal(1,"direct SCB clear");
                            default: if (cpu_scb>=200 || dma_bank!=8'hE1 || offset!=16'h9DC7-cpu_scb ||
                                         byte_out!==offset[7:0]) $fatal(1,"bad CPU SCB %h:%h=%h",dma_bank,offset,byte_out);
                        endcase
                        cpu_scb++;
                    end
                end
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
                        if (!slot || !sp_bank_valid || sp_busy ||
                            !((sp_base==16'hFFF7 && sp_bank==4 && (byte_out==8'hD1 || byte_out==8'hD2)) ||
                              (sp_bank==1 && (byte_out==8'hD1 || byte_out==8'hD2)) ||
                              (byte_out==8'hD1 && sp_base==16'h0800) ||
                              (byte_out==8'hD2 && sp_base==16'h1000)))
                            $fatal(1,"invalid slot ROM setup");
                        // The fixture saves a private block before the slot ROM
                        // chooses DMA or PIO for its boot read.
                        if (sp_base==16'h0800 && byte_out==8'hD1) boot_dma_requests++;
                        sp_base_bank <= sp_bank;
                        aux_video=0;
                        dma_scb=0;
                        sp_bytes <= 0;
                        sp_bursts=0;
                        local_bytes=0;
                        sp_to_ram<=byte_out==8'hD1;
                        sp_start<=1;
                        sp_status<=8'h80;
                        dma_start=$time;
                    end
                    default: ;
                endcase
                else if (selected==1 || (selected==0 && aux_write && offset<16'hC000 && offset>=16'h0200)) begin
                    aux_ram[offset]<=byte_out;
                    if (scb_offset && !shadow[3]) slow_ram[offset]<=byte_out;
                end
                else if (selected==0) begin
                    main_ram[offset]<=byte_out;
                    if (offset[15:13]==3'b001 && !shadow[1]) slow_ram[offset]<=byte_out;
                end
                else if (selected[7:1]==7'h70) slow_ram[offset]<=byte_out;
                else if (selected<8'h80) expansion[offset]<=byte_out;
            end else if (io && offset==16'hC083) lc_ram<=1;
            else if (io && offset==16'hC082) lc_ram<=0;
        end
        if (phase==period/2) a14_low_start<=owns && bus_out.wr_addr_rw_en && !bus_out.wr_addr[14];
        if (ack && valid && active && !rw && dut.a14_glu) begin
            if (doc_stores!=doc_acks+1) $fatal(1,"guest acknowledged before the sound store");
            doc_acks++;
        end
        if (ack && valid && active && !vector_n && rw) begin
            $display("VECTOR %h -> %h",address,rdata);
            if (address[15:0]==16'hFFFC || address[15:0]==16'hFFFD) vector_reads++;
            if (address[15:0]==16'hFFEA || address[15:0]==16'hFFEB) nmi_reads++;
            if (!shadow[6] && (!dut.issue_rom || rdata!==rom_ff[address[15:0]]))
                $fatal(1,"wrong local vector at %h",address);
        end
        if (phase==period-1 && owns && bus_out.wr_addr_rw_en && io) last_io<=offset;
        if (irq_n==0 && local_main[16'h0300]!=0) irq_n<=1;
    end
    // Count CPU completions, including the cycles that need no FIFO request.
    // Trace only valid bus cycles. The sample includes data and vector pulls.
    int trace_fd, guest_cycles, local_hits, internal_cycles;
    int expansion_opcodes, expansion_data;
    bit high_bank_hit, updated_hit;
    // The ROM cache must hold its output until the next request. This
    // includes an empty queue, backpressure and CPU-local RAM cycles.
    logic [15:0] prev_rom;
    logic check_hold = 0;
    always @(posedge clk) begin
        if (run && check_hold && dut.rom_q !== prev_rom)
            $fatal(1,"GS cache read without request capture");
        check_hold <= run && !dut.capture;
        prev_rom <= dut.rom_q;
    end

    // Check the frozen trace through its synchronous read port. Use the
    // motherboard model's DMA bank, independent of the controller's copy.
    logic [43:0] expected_row [0:511];
    int trace_seen = 0;
    always @(posedge clk) if (trace_fd && real_rom && valid && ack && active && (vpa || vda)) begin
        if (trace_seen >= trace_skip && trace_seen - trace_skip < 512)
            expected_row[trace_seen - trace_skip] = {vector_n,vpa,vda,rw,dma_bank,address,rw ? rdata : wdata};
        trace_seen++;
    end

    task automatic check_boot_trace;
        int fd, count;
        if (trace_seen <= trace_skip) $fatal(1, "trace window beyond ROM run");
        count = trace_seen - trace_skip;
        if (count > 512) count = 512;
        if (!count || trace_count !== count) $fatal(1,"trace count %d expected %d",trace_count,count);
        fd = $fopen("boot.trace","w");
        for (int i=0; i<count; i++) begin
            @(negedge clk); trace_index=i;
            @(negedge clk);
            if (trace_data[43:0] !== expected_row[i] || $isunknown(trace_data))
                $fatal(1,"trace %d got %h expected %h",i,trace_data,expected_row[i]);
            $fdisplay(fd,"%016h",trace_data);
        end
        $fclose(fd);
        $display("TIMING GS trace kept %0d of %0d bus requests",count,trace_seen);
    endtask

    int direct_reads, direct_stores, cpu_lines;
    always @(posedge clk) if (run && vtw.acc_island_i.crst_n) begin
        if (vtw.gs_sh_en) begin
            if (vtw.acc_island_i.c2f_push || disk_timing || sp_copy || sp_local || sh_en)
                $fatal(1,"conflicting direct access at %h",vtw.gs_sh_addr);
            if (vtw.gs_sh_we) direct_stores++;
            else direct_reads++;
        end
        if (vtw.acc_island_i.send_line) cpu_lines++;
    end
    wire [23:0] guest_addr = vtw.acc_island_i.a;
    logic [63:0] expansion_line;
    always @(posedge clk) if (run && vtw.gs_sh_en && vtw.gs_sh_we && !vtw.gs_sh_addr[16])
        local_main[vtw.gs_sh_addr[15:0]] <= vtw.gs_sh_data;
    int local_ram_hits, local_low_hits, slow_cycles, fast_cycles;
    bit slow_seen, entered_block;
    realtime slow_start, fast_start;
    realtime pace_start;
    int pace_cycle;
    task automatic check_speed(input realtime ns_per_cycle);
        realtime elapsed;
        elapsed = $realtime - pace_start;
        if (elapsed < (guest_cycles-pace_cycle)*ns_per_cycle - 10.0 ||
            elapsed > (guest_cycles-pace_cycle)*ns_per_cycle + 10.0)
            $fatal(1,"live divider %0d took %0.1f ns for %0d cycles",
                   live_divider, elapsed, guest_cycles-pace_cycle);
    endtask
    // Compare every local hit with the actual shadow port contents under
    // the current read mapping, including hits after stores and DMA.
    wire read_aux = guest_addr[15:9] == 0 ? dut.fast_ram_i.map_q.altzp :
                    (dut.fast_ram_i.map_q.store80 && (guest_addr[15:10] == 1 ||
                     (dut.fast_ram_i.map_q.hires && guest_addr[15:13] == 1))) ?
                    dut.fast_ram_i.map_q.page2 : dut.ramrd;
    wire [31:0] backing = read_aux ? vtw.shadow_i.mem_aux[guest_addr[15:2]] :
                                     vtw.shadow_i.mem_main[guest_addr[15:2]];
    wire guest_opcode = vtw.acc_island_i.vpa && vtw.acc_island_i.vda && vtw.acc_island_i.rw;
    wire guest_fold = vtw.acc_island_i.cpu_fold;
    wire [23:0] operand_addr = guest_addr + 24'd1;
    wire [7:0] operand = vtw.acc_island_i.accelerator_cpu.OPND_L0;
    wire cross_word = guest_addr[1:0] == 3;
    bit no_fold, no_cross;
    int rom_folds, ram_folds, cross_rom, cross_ram;
    // Look up the operand independently, using the GS controller map
    // and the operand's own L0 slot, shadow word or expansion line.
    task automatic check_operand;
        globals::gs_ram_map_t m;
        logic [7:0] operand_slot;
        logic [19:0] tag;
        logic fixed, translated, aux;
        logic [31:0] shadow;
        logic [7:0] expected;
        m = dut.fast_ram_i.current_map;
        operand_slot = {operand_addr[9:4] ^ operand_addr[15:10], operand_addr[3:2]};
        tag = vtw.acc_island_i.main_meta[operand_slot];
        fixed = globals::gs_fixed_rom(m,operand_addr);
        translated = globals::gs_alt_rom(m,operand_addr);
        if (vtw.acc_island_i.rom_read !== (fixed || globals::gs_rom_alias(m,operand_addr,1'b1)))
            $fatal(1,"GS mapping changed at folded operand %h",operand_addr);
        if (cross_word && (no_cross || vtw.acc_island_i.cross_valid_q !== 1'b1 ||
            vtw.acc_island_i.cross_ok !== 1'b1 || vtw.acc_island_i.msg_valid || vtw.acc_island_i.spare_q ||
            vtw.acc_island_i.cross_source_q !== guest_addr[23:2] ||
            vtw.acc_island_i.cross_slot_q !== operand_slot ||
            operand !== vtw.acc_island_i.cross_byte_q ||
            operand !== vtw.acc_island_i.g_lane[0].main_mem[operand_slot] ||
            {tag[19:12],tag[9:4]} !== {operand_addr[23:16],operand_addr[15:10]}))
            $fatal(1,"wrong next word at %h slot=%h tag=%h",operand_addr,operand_slot,tag);
        if (vtw.acc_island_i.rom_read) begin
            if (tag[11:10] !== {1'b1,translated} || tag[operand_addr[1:0]] !== 1'b1 ||
                (!fixed && (guest_addr[15:0]==16'hC07F || operand_addr[15:0]==16'hCFFF ||
                 (operand_addr[15:8]==8'hC3 && !m.external_rom[3] && !m.intc8rom))))
                $fatal(1,"invalid folded ROM byte at %h tag=%h",operand_addr,tag);
            expected = fixed ? fixture_rom(operand_addr) :
                       rom_ff[operand_addr[15:0] ^ (translated ? 16'h4000 : 16'h0000)];
            if (cross_word) cross_rom++;
        end else begin
            if (cross_word && {tag[11],tag[3:0]} !== {1'b0,vtw.acc_island_i.epoch_q})
                $fatal(1,"stale next RAM tag at %h tag=%h",operand_addr,tag);
            if (operand_addr < 24'h00C000) begin
                aux = globals::gs_use_aux(m,operand_addr[15:0],1'b1);
                shadow = aux ? vtw.shadow_i.mem_aux[operand_addr[15:2]] :
                               vtw.shadow_i.mem_main[operand_addr[15:2]];
                expected = shadow[8*operand_addr[1:0] +: 8];
            end else begin
                if (m.all_banks || operand_addr < 24'h020000 ||
                    operand_addr >= (m.extended ? 24'hE00000 : 24'h800000))
                    $fatal(1,"unmapped expansion operand at %h",operand_addr);
                expected = expected_ram[operand_addr[23:3]][8*operand_addr[2:0] +: 8];
            end
            if (cross_word) cross_ram++;
        end
        if (operand !== expected)
            $fatal(1,"folded operand at %h got %h expected %h",operand_addr,operand,expected);
    endtask
    always @(posedge clk) if (run && vtw.acc_island_i.crst_n) begin
        if (guest_fold !== (vtw.acc_island_i.cpu_advance &&
                            vtw.acc_island_i.accelerator_cpu.FOLD_ADDRESS))
            $fatal(1,"wrong GS fold pulse at %h",guest_addr);
        if (guest_fold && (no_fold || !guest_opcode || !vtw.acc_island_i.free_hit ||
                           !vtw.acc_island_i.vector_n || disk_timing || vtw.acc_island_i.slow_q ||
                           vtw.acc_island_i.pace_clocks_q != 0 || guest_addr[7:0]==8'hFF ||
                           guest_addr < 24'h000200 ||
                           $isunknown(operand)))
            $fatal(1,"invalid GS fold at %h operand=%h",guest_addr,operand);
    end
    always @(posedge clk) if (run && vtw.acc_island_i.crst_n && vtw.acc_island_i.ce) begin
        if (full_copy && dut.fast_ram_i.rom3 !== installed_rom3)
            $fatal(1,"slow RAM sweep changed native TEXT2 capability");
        if (vtw.acc_island_i.active) guest_cycles += guest_fold ? 2 : 1;
        if (map_test && guest_opcode && guest_addr==24'hE10000) begin
            if (!slow_calls) begin
                first_call_grant=host_resets;
                first_call_time=$realtime;
            end
            slow_calls++;
            slow_grants=host_resets-first_call_grant;
            if (slow_calls==128)
                $display("TIMING GS dispatcher physical=%b ns_per_call=%0.2f",physical_dispatch,
                         ($realtime-first_call_time)/127.0);
        end
        if (map_test && guest_addr[23:8]==16'h00F8 && vtw.acc_island_i.is_read) begin
            map_reads++;
            if (vtw.acc_island_i.free_hit) map_hits++;
        end
        expansion_line = expected_ram[guest_addr[23:3]];
        if (vtw.acc_island_i.local_q && guest_addr[23:17] != 0) begin
            seed_line(guest_addr[23:3]);
            if (vtw.acc_island_i.is_store)
                expected_ram[guest_addr[23:3]][8*guest_addr[2:0] +: 8] <= vtw.acc_island_i.wdata;
            else if (vtw.acc_island_i.msg_byte !== expansion_line[guest_addr[2:0]*8 +: 8])
                $fatal(1,"wrong local byte at %h got %h expect %h memory %h",guest_addr,
                       vtw.acc_island_i.msg_byte,expansion_line,psram[guest_addr[23:3]]);
        end
        if (guest_opcode && guest_addr==24'h000801) entered_block=1;
        if (!real_rom && !sizing && !floppy && run) begin
            if (vtw.acc_island_i.slow_q) begin
                if (!slow_seen) slow_start=$realtime;
                slow_seen=1;
                slow_cycles++;
                // A live change during a guest slowdown must wait for
                // the guest to restore the Fast bit.
                if (slow_cycles==5) live_divider <= 4;
                if (slow_cycles==32 && $realtime-slow_start<29500)
                    $fatal(1,"C036 slow request ignored");
            end else if (slow_seen && fast_cycles<32) begin
                if (!fast_cycles) fast_start=$realtime;
                fast_cycles++;
                if (fast_cycles==32 && $realtime-fast_start>20000)
                    $fatal(1,"C036 fast restore ignored");
                if (fast_cycles==32 && vtw.acc_island_i.pace_cost_q !== 9'd4)
                    $fatal(1,"C036 did not restore the new divider");
            end
        end
        if (vtw.acc_island_i.free_hit) begin
            local_hits++;
            if (guest_addr < 24'h00C000 && vtw.acc_island_i.vector_n) begin
                local_ram_hits++;
                if (guest_addr < 512) local_low_hits++;
                if (vtw.acc_island_i.l0_byte !== backing[guest_addr[1:0]*8 +: 8])
                    $fatal(1,"stale local RAM at %h aux=%b",guest_addr,read_aux);
            end else if (vtw.acc_island_i.rom_read) begin
                if (extended && (guest_addr[23:8]==16'hFF03 || guest_addr[23:8]==16'hFC03))
                    $fatal(1,"cached GS sizing page at %h",guest_addr);
                if (vtw.acc_island_i.l0_byte !==
                    (guest_addr[23:18]==6'h3F ? fixture_rom(guest_addr) :
                     rom_ff[guest_addr[15:0] ^ (vtw.acc_island_i.alt_rom ? 16'h4000 : 16'h0000)]))
                    $fatal(1,"wrong local ROM byte at %h",guest_addr);
                if (map_test && guest_addr[23:18]==6'h3F && guest_addr[15:0]==16'h1234)
                    high_hits[guest_addr[17:16]]=1;
            end else if (guest_addr >= 24'h020000 &&
                         guest_addr < (extended ? 24'hE00000 : 24'h800000)) begin
                if (dut.all_banks || !vtw.acc_island_i.vector_n ||
                    vtw.acc_island_i.l0_byte !== expansion_line[guest_addr[2:0]*8 +: 8])
                    $fatal(1,"expansion hit at %h got=%h backing=%h mapped=%b vector_n=%b",
                           guest_addr,vtw.acc_island_i.l0_byte,expansion_line,
                           dut.all_banks,vtw.acc_island_i.vector_n);
                if (guest_opcode) begin
                    expansion_opcodes++;
                    // Change speed in the hot loop without a FIFO miss,
                    // a CPU reset or a new takeover.
                    if (!real_rom && !sizing && !floppy) case (expansion_opcodes)
                        32, 96, 160: begin
                            pace_start=$realtime;
                            pace_cycle=guest_cycles;
                        end
                        64:  begin check_speed(30.0); live_divider <= 47; end
                        128: begin check_speed(352.5); live_divider <= 0; end
                        192: check_speed(7.5);
                        default: ;
                    endcase
                end
                else if (vtw.acc_island_i.vda) expansion_data++;
                if (guest_addr == 24'h800000) high_bank_hit=1;
                if (guest_addr == 24'h020105 && vtw.acc_island_i.l0_byte == 8'h76) updated_hit=1;
            end else $fatal(1,"invalid local read at %h",guest_addr);
        end
        if (vtw.acc_island_i.free_store || vtw.acc_island_i.tick_only)
            $fatal(1,"guest posted a GS store or Disk II tick");
        if (vtw.acc_island_i.free_idle) internal_cycles++;
        if (trace_fd && (vtw.acc_island_i.is_read || vtw.acc_island_i.is_store))
            $fdisplay(trace_fd,"%06h %b%b%b%b %02h",guest_addr,vtw.acc_island_i.rw,
                vtw.acc_island_i.vpa,vtw.acc_island_i.vda,vtw.acc_island_i.vector_n,
                vtw.acc_island_i.rw ? vtw.acc_island_i.accelerator_cpu.D_IN : vtw.acc_island_i.wdata);
        // Keep the guest trace in CPU bus order. Stop a bounded reset
        // trace at the last opcode even when it consumed an operand.
        if (guest_fold) begin
            check_operand();
            if (vtw.acc_island_i.rom_read) rom_folds++;
            else ram_folds++;
            if (trace_fd && (!real_rom || rom_fetches+1 < rom_goal))
                $fdisplay(trace_fd,"%06h 1101 %02h",operand_addr,operand);
        end
        if (guest_opcode) begin
            recent_pc[rom_fetches%16]=guest_addr;
            rom_fetches++;
            if (guest_addr[23:16]==8'hFF) watched_ff++;
            if (guest_addr[23:16]==8'hFE) watched_fe++;
        end
    end
    // Check the exported count against the CPU pins in every boot mode.
    // One fabric tick separates the CPU edge from the visible increment.
    bit was_running;
    int unsigned steps, expected_steps;
    always @(posedge clk) begin
        was_running <= run;
        if (!reset_n || (run && !was_running)) begin
            steps <= 0;
            expected_steps <= 0;
        end else begin
            expected_steps <= steps;
            if (run && vtw.acc_island_i.crst_n && vtw.acc_island_i.ce && vtw.acc_island_i.active)
                steps <= steps + (vtw.acc_island_i.accelerator_cpu.FOLD_ADDRESS ? 2 : 1);
        end
    end
    always @(negedge clk) if (reset_n && gs_retired_cycles !== expected_steps)
        $fatal(1,"GS retired cycles got %h expected %h at %h",gs_retired_cycles,expected_steps,guest_addr);

    task automatic pulse_start;
        @(negedge clk); start=1;
        @(negedge clk); start=0;
    endtask
    task automatic check_halt(input bit wai);
        logic [31:0] stopped;
        rom_ff['hF800] = wai ? 8'hCB : 8'hDB;
        pulse_start();
        repeat (300000) begin
            @(negedge clk);
            if (run && rom_fetches && !vtw.acc_island_i.active) begin
                repeat (3) @(negedge clk);
                stopped=gs_retired_cycles;
                repeat (3000) @(negedge clk);
                if (!stopped || !run || gs_retired_cycles!==stopped)
                    $fatal(1,"counter advanced in WAI/STP");
                stop=1;
                @(negedge clk); stop=0;
                repeat (500) @(negedge clk);
                if (run || gs_retired_cycles!==stopped) $fatal(1,"lost stopped count");
                pulse_start();
                repeat (70000) begin
                    @(negedge clk);
                    if (run) begin
                        @(negedge clk);
                        if (gs_retired_cycles!==0) $fatal(1,"stale count on takeover");
                        $display("PASS GS retired counter %s hold=%0d restart=0",wai ? "WAI" : "STP",stopped);
                        $finish;
                    end
                end
                $fatal(1,"no second takeover");
            end
        end
        $fatal(1,"CPU did not enter WAI/STP, status=%h PC=%h",status,last_fetch);
    endtask

    // Model the switches from retired CPU requests, independently of the
    // physical disk cycle and the early-reply state machine.
    bit motor, q7, select35;
    bit [4:0] latch_seen;
    always @(negedge clk) if (floppy && !native_floppy && ack && valid && active && vda) begin
        if (address[15:0]==16'hC031 && !rw) begin
            select35=wdata[6];
            if (select35) begin motor=0; q7=0; end
        end else if (!select35) case (address[15:0])
            16'hC0E9: motor=1;
            16'hC0E8: begin motor=0; q7=0; end
            16'hC0EF: q7=1;
            16'hC0EE: q7=0;
            default: ;
        endcase
        if (disk_status !== {28'h4744000, motor|q7, select35, q7, motor})
            $fatal(1,"wrong disk latch status %h after %h",disk_status,address);
        latch_seen[{select35,q7,motor}]=1;
    end

    // Count actual writes on the motherboard bus. The guest can finish
    // 32 cycles while the controller sees a much longer interval.
    task automatic check_floppy;
        int writes, previous, shifts, mode_changes;
        bit drive35;
        logic [7:0] expected;
        writes=0; shifts=0; mode_changes=0; drive35=0;
        if (!native_floppy) pulse_start();
        if (!native_floppy) begin
            // The native fixture starts from preloaded RAM. Give the
            // guest the same program after the cold-start clear.
            wait(dut.clearing);
            wait(!dut.clearing);
            @(negedge clk);
            for (int i='h800; i<'h1000; i+=4)
                vtw.shadow_i.mem_main[i>>2] = {main_ram[i+3],main_ram[i+2],main_ram[i+1],main_ram[i]};
        end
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
                    if (owns==native_floppy || disk_timing==native_floppy || (owns && a14_low_start) ||
                        byte_out!==expected || shifts!=writes)
                        $fatal(1,"floppy byte %0d data=%h shifts=%0d",writes,byte_out,shifts);
                    if (writes%65 && tick-previous!=32)
                        $fatal(1,"floppy byte %0d took %0d PHI0 cycles",writes,tick-previous);
                    // Simulate menu changes during each active stream.
                    // Even a switch to 1 MHz must not delay the next byte.
                    if (!native_floppy) case (writes%65)
                        5:  live_divider <= 4;
                        15: live_divider <= 47;
                        25: live_divider <= 130;
                        35: live_divider <= 19;
                        45: live_divider <= 3;
                        55: live_divider <= 0;
                        default: ;
                    endcase
                    previous=tick;
                    writes++;
                end
            end
            if ((native_floppy ? main_ram[16'h0302] : local_main[16'h0302])==8'h5A) begin
                if (!native_floppy && !(&latch_seen)) $fatal(1,"missing disk latch states %b",latch_seen);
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
        ram_mode=$test$plusargs("FAST14") ? 2 : 1;
        private_video=$test$plusargs("PRIVATE_VIDEO");
        video_rom01=$test$plusargs("VIDEO_ROM01");
        floppy=$test$plusargs("FLOPPY");
        native_floppy=floppy && $test$plusargs("NATIVE");
        pio=$test$plusargs("PIO");
        fault=$test$plusargs("SP_FAULT");
        full_copy=$test$plusargs("FULL_COPY");
        if (!full_copy) force dut.rom_loaded = 1;
        real_rom=$test$plusargs("ROM01");
        sizing_rom3=$test$plusargs("SIZE03");
        if (!full_copy) force dut.rom3 = installed_rom3;
        map_test=$test$plusargs("ROM_MAP");
        sizing=sizing_rom3 || $test$plusargs("SIZE01") || map_test;
        if ($test$plusargs("PHI975")) period=130;
        no_fold=$test$plusargs("NO_FOLD");
        if (no_fold) force vtw.acc_island_i.l0_next_valid = 1'b0;
        no_cross=$test$plusargs("NO_CROSS");
        if (no_cross) force vtw.acc_island_i.cross_valid_q = 1'b0;
        if ($test$plusargs("GUEST_TRACE")) begin
            if (map_test) trace_fd=$fopen("map.trace","w");
            else trace_fd=$fopen("guest.trace","w");
            if (!trace_fd) $fatal(1,"cannot open GS guest trace");
        end
        void'($value$plusargs("OPCODES%d",rom_goal));
        void'($value$plusargs("SKIP%d",trace_skip));
        foreach (main_ram[i]) begin
            main_ram[i]=0; aux_ram[i]=0; slow_ram[i]=0; expansion[i]=0;
            rom_ff[i]=8'hDB; rom_fe[i]=8'hDB;
        end
        $readmemh("GSBOOT.mem",main_ram,16'h2000);
        $readmemh("gs_vtw_slot.mem",gs_slot);
        $readmemh("smartport_a2retronet_style_c700.mem",cn);
        $readmemh("smartport_a2retronet_style_c800.mem",c8);
        $readmemh("prodos_block0.mem",block0);
        if (map_test) begin
            // Use preloaded lines here. The full boot test runs the copier.
            physical_dispatch=$test$plusargs("PHYSICAL_DISPATCH");
            if (!physical_dispatch) force dut.slow_copy=1;
            seed_line(24'hE10000>>3);
            seed_line(24'hE10312>>3);
            seed_line(24'hE01D22>>3);
            $readmemh("gs_rom_map_fixture.mem",rom_ff,16'hF400);
            rom_ff['hFFFC]=0; rom_ff['hFFFD]='hF4;
            rom_ff['hFB59]=video_rom01 ? 1 : 3;
            for (int i=0;i<256;i++) rom_ff['hF800+i]=i[7:0]^8'h5A;
            rom_ff['hC071]='h71; rom_ff['hC07F]='h7F;
            rom_ff['hC300]='h33; rom_ff['hC700]='h42; rom_ff['hC800]='h88;
            rom_ff['hD100]='hD1; rom_ff['h9100]='h91;
        end else if (sizing) begin
            // $FC and $FE share the second ROM array in this model.
            rom_ff['hFB59]=sizing_rom3 ? 3 : 1;
            rom_ff['hFFFC]=0; rom_ff['hFFFD]='hF8;
            if (sizing_rom3) begin
                $readmemh("size03.mem",rom_fe);
                $readmemh("size03_reset.mem",rom_ff,'hF800);
            end else $readmemh("size01.mem",rom_ff);
        end else if (real_rom) begin
            $readmemh("private_rom_ff.mem",rom_ff);
            $readmemh("private_rom_fe.mem",rom_fe);
        end else begin
            $readmemh("gs_boot_fixture.mem",rom_ff,16'hF800);
            if (video_rom01) rom_ff['hFB59]=1;
            for (int i=0;i<29;i++) rom_ff['h301+i]=8'hEA;
            rom_ff['h301]='hA9; rom_ff['h302]='h7F;
            rom_ff['h313]='hA9; rom_ff['h314]='h7F;
            rom_ff['h31B]='hA2; rom_ff['h31C]='h60; rom_ff['h31D]='h6B;
            for (int i=0;i<29;i++) rom_fe['h30A+i]=rom_ff['h301+i];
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
        if ($test$plusargs("TEST_WAI") || $test$plusargs("TEST_STP"))
            check_halt($test$plusargs("TEST_WAI"));
        pulse_start();
        fork
            begin
                if (map_test) begin
                    wait(local_main['h1628]==8'hA5);
                    // Only the first partial line needs a merge and writeback.
                    // Its L2 hits must leave both other dirty lines resident.
                    if (slow_calls!=128 || !slow_grants ||
                        (physical_dispatch ? (slow_bus!=774 || slow_lines!=0) :
                                             (slow_bus!=0 || slow_lines!=2 ||
                                              vtw.acc_island_i.cpu_ram_i.dirty !== 2'b11)))
                        $fatal(1,"dispatcher calls=%0d handbacks=%0d lines=%0d",slow_calls,slow_grants,slow_lines);
                    $display("PASS GS dispatcher calls=%0d handbacks=%0d PSRAM lines=%0d bus=%0d",slow_calls,slow_grants,slow_lines,slow_bus);
                    if (high_hits!==(installed_rom3 ? 4'hF : 4'h0))
                        $fatal(1,"wrong fixed ROM bank hits %b",high_hits);
                    if (map_reads!=768 || map_hits<480 || slot_reads!=4 || c8_reads!=4 || c3_reads!=1)
                        $fatal(1,"ROM traffic reads=%d L0=%d C7=%d C8=%d C3=%d",
                               map_reads,map_hits,slot_reads,c8_reads,c3_reads);
                    $display("PASS GS ROM map revision=%0d reads=%0d L0=%0d C7=%0d C8=%0d C3=%0d",
                             installed_rom3 ? 3 : 1,map_reads,map_hits,slot_reads,c8_reads,c3_reads);
                    // Each of the 256 iterations has two CMP operands
                    // in the opcode's word. Allow for cold fills and conflicts.
                    if (!no_fold && rom_folds - cross_rom < 500)
                        $fatal(1,"only %0d same-word ROM folds",rom_folds-cross_rom);
                    // LDA at FF/F40B reads its first operand from FF/F40C.
                    if (!no_fold && !no_cross && cross_rom < 240)
                        $fatal(1,"only %0d cross-word ROM folds",cross_rom);
                    $display("PASS GS folds ROM=%0d RAM=%0d cross_ROM=%0d cross_RAM=%0d cycles=%0d",
                             rom_folds,ram_folds,cross_rom,cross_ram,guest_cycles);
                    if (trace_fd) $fclose(trace_fd);
                    $finish;
                end else if (sizing) begin
                    wait(local_main['h1629]==8'hA5);
                    if ({local_main['h1625],local_main['h1624]} !== (extended ? 16'hDF : 16'h80) ||
                        {local_main['h1627],local_main['h1626]} !== (extended ? 16'h01 : 16'h60) ||
                        !line_ops || dut.fast_ram_i.rom3 !== sizing_rom3)
                        $fatal(1,"sizing result banks=%h X=%h",local_main['h1624],local_main['h1626]);
                    $display("PASS GS sizing ROM %02d banks=%h X=%h",sizing_rom3 ? 3 : 1,
                             local_main['h1624],local_main['h1626]);
                    $finish;
                end else if (real_rom) begin
                    wait(last_fetch=={8'd0,8'd0,rom_ff['hFFFD],rom_ff['hFFFC]});
                    wait(rom_fetches>=rom_goal && selectors>=3);
                    $display("TIMING ROM01 reset=%h%h last=%h opcode_fetches=%d selectors=%d",
                        rom_ff['hFFFD],rom_ff['hFFFC],recent_pc[(rom_fetches-1)%16],rom_fetches,selectors);
                    if (rom_goal>100) begin
                        $display("ROM01 last_io=%h banks FF/FE=%d/%d", last_io,watched_ff,watched_fe);
                        for (int i=0;i<16;i++) $display("PC %h",recent_pc[(rom_fetches+i)%16]);
                    end
                end else begin
                    wait(entered_block);
                    if (cross_commits != (pio ? 0 : 2)) $fatal(1,"missing cross-bank DMA");
                    if (private_video && cpu_scb!=203) $fatal(1,"CPU SCB count %0d",cpu_scb);
                    if (aux_commits != (pio ? 0 : 7) || aux_retries != (pio ? 0 : 1))
                        $fatal(1,"aux DMA completed %d retries %d",aux_commits,aux_retries);
                    $display("TIMING SmartPort CTRL to $0801 pio=%b fault=%b elapsed_ns=%0d",
                             pio,fault,$time-disk_start);
                    if (sp_busy || boot_dma_requests != (pio ? 0 : 1) ||
                        (!pio && sp_bytes != (fault ? 91 : 512)) ||
                        (pio || fault ? sp_commits!=0 || data_index!=512 : sp_commits!=1 ||
                         data_index!=0 || sp_bursts!=(private_video ? 0 : 8)))
                        $fatal(1,"SmartPort bytes=%0d commits=%0d pops=%0d",sp_bytes,sp_commits,data_index);
                    for (int i=0;i<512;i++) if (local_main['h800+i]!==block0[i])
                        $fatal(1,"boot block differs at %d",i);
                    if (direct_reads < 10 || direct_stores < 10 || !cpu_lines)
                        $fatal(1,"missing CPU RAM traffic: %d reads, %d stores, %d lines",
                               direct_reads,direct_stores,cpu_lines);
                    if (expansion_opcodes < 750 || !expansion_data || !updated_hit ||
                        high_bank_hit != extended)
                        $fatal(1,"expansion cache opcodes=%0d data=%0d updated=%b high=%b",
                               expansion_opcodes,expansion_data,updated_hit,high_bank_hit);
                    if (local_ram_hits < 20 || local_low_hits < 2 ||
                        slow_cycles < 32 || fast_cycles < 32)
                        $fatal(1,"RAM hits=%0d low=%0d slow=%0d fast=%0d",
                               local_ram_hits,local_low_hits,slow_cycles,fast_cycles);
                    if (video_local!=private_video || (private_video &&
                        (local_graphics!=1 || local_text!=1 || local_palette!=1 ||
                         // PIO retries the whole block after a partial DMA.
                         local_dma!=(video_rom01 ? 0 : fault ? 91+512 : 512) ||
                         slow_ram['h2400]!==0 || main_ram['h800]!==0)))
                        $fatal(1,"private video count mismatch gfx=%d text=%d palette=%d DMA=%d",
                               local_graphics,local_text,local_palette,local_dma);
                    if (!saved_block || fill_count!=1024 || fill_retired!=1024 ||
                        (!private_video && !fill_io) || extended!=(ram_mode==2) ||
                        test_ram_reads!=0 || !line_ops ||
                        expansion['hC037]!==0 || main_ram['hC037]!==0 || main_ram['h300]!==0 ||
                        aux_ram['hBFE0]!==8'hA9 || local_main['h300]!==1 || local_main['h301]!==1 ||
                        local_main['h320] !== (extended ? 8'hDE : 8'h7F) || nmi_reads!=2 ||
                        doc_stores!=7 || doc_acks!=7 || doc_reads!=35 || disk_commands!=1)
                        $fatal(1,"local RAM mode %d ceiling %h lines %d",ram_mode,local_main['h320],line_ops);
                    if (doc_pointer!==16'h12E0 || doc_control!==8'h05 || osc_control[0]!==1)
                        $fatal(1,"wrong Sound GLU state after guest boot");
                    $display("PASS GS fast RAM mode=%d lines=%d physical=%d expansion opcodes=%0d data=%0d",
                             ram_mode,line_ops,transfers,expansion_opcodes,expansion_data);
                    $display("TIMING Sound GLU: %0d writes, %0d acknowledgments, %0d guest data reads, pointer %h",
                        doc_stores,doc_acks,doc_reads,doc_pointer);
                end
                if (vector_reads!=2 || host_resets<2) $fatal(1,"missing vector or host handoff");
                if (trace_fd) begin
                    $fclose(trace_fd);
                    trace_fd=0;
                end
                if (full_copy && slow_writes!=3584) $fatal(1,"slow RAM copy %d",slow_writes);
                if (full_copy) $display("PASS GS installed ROM to PSRAM to guest, %0d lines",rom_writes);
                $display("TIMING guest ns=%0.2f cycles=%0d local_reads=%0d local_internal=%0d handoffs=%0d",
                    $realtime,guest_cycles,local_hits,internal_cycles,cache_handoffs);
                $display("TIMING GS ROM hits=%0d physical transfers=%0d",rom_hits,transfers);
                @(negedge clk); stop=1;
                @(negedge clk); stop=0;
                wait(finished);
                if (run || bus_out.assert_dma || write_cycle || status[7:5]) $fatal(1,"stop failed");
                if (trace_seen) check_boot_trace();
                pulse_start();
                wait(bus_out.wr_addr_rw_en);
                if (trace_count !== 0) $fatal(1,"guest restart did not clear trace");
                @(negedge clk); revoke=1;
                @(negedge clk);
                if (busy || status[7:5]!=4 || bus_out.assert_dma || write_cycle) $fatal(1,"grant loss");
                $display("PASS GS boot: vectors, cached reads, physical writes and handback");
                $finish;
            end
            begin
                // The $01/BDE1 block always falls back to a byte loop.
                // PIO adds six more blocks and the boot read. A failed
                // boot DMA retries one block. Budget in PHI0 periods.
                repeat(4000000+(rom_goal*16+30000+(full_copy ? 500000 : 0)+
                    (real_rom || sizing ? 0 : pio ? 8 : fault ? 2 : 1)*512*128)*period) @(posedge clk);
                $fatal(1,"timeout status=%h bus=%h/%h host=%h guest=%h fetch=%h count=%d irq=%h nmi=%h disk=%d byte=%d",
                    status,dma_bank,offset,host_address,address,last_fetch,transfers,main_ram['h300],main_ram['h301],disk_commands,data_index);
            end
        join
    end
endmodule
