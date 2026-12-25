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
    int rom_hits, ram_hits, expansion_hits, expansion_data_hits, test_ram_reads;
    int cache_handoffs;
    bit probe_read, update_on_handback, foreign_dma;
    int quiet_returns, foreign_returns;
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
    int fill_count;
    realtime fill_start;
    globals::gs_ram_map_t gs_ram_map;
    wire gs_line_req, gs_line_ack;
    wire [63:0] gs_cpu_wline;
    wire fast, extended, sh_en, sh_we, sh_word_we, line_valid, line_rw;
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
    int delay_count, line_ops;
    always @(posedge clk) begin
        line_accept <= 0;
        line_done <= 0;
        if (delay_count > 0) begin
            delay_count--;
            if (!delay_count) line_done <= 1;
        end else if (line_valid) begin
            if (!fast || line_addr[2:0] || line_addr < 24'h020000 ||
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
    int sp_bytes, sp_bursts, sp_commits;
    time disk_start, dma_start;
    wire [7:0] sp_bank;
    wire sp_request, sp_grant, sp_bank_valid, sp_copy, sp_busy, sp_finished, sp_step, sp_success, sp_write;
    wire video_ready = sp_copy || phase == 0 || phase > 4;
    wire local_fill = video_valid && video_ready && video_addr[16:10]==7'h08;
    wire physical_fill = owns && phase==period-1 && write_cycle && dma_bank==0 &&
                         offset[15:10]==6'h08;
    always @(posedge clk) if (run && fast && !real_rom && !sizing && !floppy) begin
        if (dut.capture && !rw && address==24'h002000) fill_start=$realtime;
        if (local_fill || physical_fill) begin
            if (local_fill!=private_video || physical_fill==private_video ||
                (local_fill ? video_addr[9:0] : offset[9:0]) !== {fill_count[1:0],fill_count[9:2]} ||
                (local_fill ? video_data : byte_out) !== fill_count[9:2])
                $fatal(1,"wrong HGR destination, address or byte at %0d",fill_count);
            fill_count++;
        end
        if (ack && !rw && address==24'h0023FF)
            $display("TIMING HGR 1024 stores private=%b ns=%0.2f",private_video,$realtime-fill_start);
    end
    wire [7:0] sp_wdata, sp_byte;
    globals::AppleBus_write sp_bus;
    wire sp_poll = bus_in.serve_en && slot && mem_rw && offset == 16'hCFF5;
    apple_gs_smartport_dma dma (
        .clk, .rstn(reset_n), .allowed(allowed && run), .bus_in, .data_tick(phase==period-2),
        .guest(busy), .guest_bank_valid(sp_bank_valid), .guest_bank(sp_bank), .guest_grant(sp_grant),
        .guest_local(fast), .guest_byte(sh_rdata), .guest_extended(extended),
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
        else if (fast && selected==8'hFC) memory_data=rom_fe[offset];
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
        bus_in.b1_dma_quiet=owns && !foreign_dma;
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
    vtw_core_top vtw (
        .gs_pace_divider(live_divider),
        .clk(clk), .rstn(reset_n),
        .enable(1'b0), .core_run(1'b0), .cpu_65c02(1'b0), .virtual_motherboard(1'b0),
        .pause(1'b0), .assert_apple_res(1'b0), .host_is_iiplus(1'b0),
        .ab_read(bus_in), .ab_write(normal_bus), .gs_test_run(run), .gs_boot_run(run), .gs_retired_cycles,
        .gs_disk_timing(disk_timing),
        .gs_guest_slow(guest_slow), .gs_ram_fill(ram_fill), .gs_ram_flush(ram_flush),
        .gs_ram_map, .gs_line_req, .gs_line_ack, .gs_cpu_wline,
        .gs_extended(extended), .gs_ram_line(line_wdata),
        .sh_en, .sh_we, .sh_word_we, .sh_addr({1'b0,sh_addr}), .sh_wdata,
        .sh_wdata32(32'b0), .sh_rdata,
        .gs_vector_n(vector_n), .gs_test_valid(valid), .gs_test_addr(address),
        .gs_test_wdata(wdata), .gs_test_rw(rw), .gs_test_vda(vda),
        .gs_test_vpa(vpa), .gs_test_active(active), .gs_test_ack(ack), .gs_test_rdata(rdata)
    );
    // PHI0 is high for eight clocks in the short period.
    apple_gs_boot_master #(.A14_DELAY(6'd2)) dut (
        .ram_mode, .fast_enabled(fast), .fast_extended(extended),
        .guest_slow, .ram_fill, .ram_flush,
        .private_video, .video_local, .video_valid, .video_addr, .video_data, .video_ready,
        .sp_to_ram,
        .sh_en, .sh_we, .sh_word_we, .sh_addr, .sh_wdata, .sh_rdata,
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
                if (!sp_success || sp_bytes!=512 || sp_bursts!=(fast ? 0 : 9))
                    $fatal(1,"cross-bank DMA bytes=%0d bursts=%0d",sp_bytes,sp_bursts);
                cross_commits++;
            end else if (aux_block) begin
                if (sp_base == 16'hBDE1) begin
                    if (sp_success || sp_bytes || sp_bursts) $fatal(1,"DMA touched the handoff loop");
                    aux_retries++;
                end else begin
                    if (!sp_success || sp_bytes!=512 || sp_bursts!=8 ||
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
                if (!sp_success || sp_bytes!=512 || sp_bursts!=8 || local_main['h1000]!==8'h5C ||
                    local_main['h1040]!==8'h81 || local_main['h11FF]!==8'hDA)
                    $fatal(1,"private block save failed");
                saved_block=1;
            end
            $display("TIMING SmartPort DMA bytes=%0d bursts=%0d success=%b elapsed_ns=%0d",
                     sp_bytes,sp_bursts,sp_success,$time-dma_start);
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
        if (sp_copy && fast && phase==period-2 &&
            (!sh_en || sh_addr !== {dma_bank[0],offset} || sh_we != sp_to_ram ||
             (sp_to_ram && sh_wdata !== block0[sp_bytes])))
            $fatal(1,"bad private DMA port at %h:%h, %h",dma_bank,offset,sh_addr);
        if (sp_bus.assert_dma || sp_bus.wr_addr_rw_en) $fatal(1,"second GS master");
        if (bus_out.wr_addr_rw_en && !owns) $fatal(1,"drive without ownership");
        if (normal_bus.assert_dma || normal_bus.wr_addr_rw_en) $fatal(1,"legacy vTW drove bus");
        if (dut.state==dut.DISPATCH && dut.grant_cycles[7]) cache_handoffs++;
        if (dut.state==dut.CACHE_LOOKUP && valid && dut.cache_hit) begin
            if (dut.fixed_rom) rom_hits++;
            else if (dut.low_bank) ram_hits++;
            else if (vpa && !address[23]) expansion_hits++;
            else if (vda && rw && vector_n && !fast && !address[23]) expansion_data_hits++;
            else $fatal(1,"unexpected cache hit at %h",address);
        end
        if (!real_rom && owns && phase==period-1 && bus_out.wr_addr_rw_en && mem_rw &&
            selected==0 && offset==16'h1234) test_ram_reads++;
        if (start || (dut.state==dut.YIELD_BUS && dut.fall)) foreign_dma<=0;
        if (start) begin
            probe_read=0;
            update_on_handback=0;
            quiet_returns=0;
            foreign_returns=0;
        end
        if (run && dut.state==dut.PARK_IN && dut.parked && dut.fall) begin
            if (foreign_dma) begin
                if (!dut.flush_return) $fatal(1,"kept RAM after another master wrote it");
                foreign_returns++;
            end else if (dut.quiet_return) quiet_returns++;
        end
        // Entering bank 02 no longer needs the native helper. Wait for
        // the physical data read, then use the first grant on the way out.
        if (!real_rom && !fast && owns && phase==period-1 && bus_out.wr_addr_rw_en &&
            mem_rw && selected==2 && offset==16'h1234) probe_read=1;
        if (probe_read && !owns && !update_on_handback) begin
            // Another master writes while the accelerator is off the bus.
            // Record its grant even when the slot cannot see the address.
            foreign_dma<=1;
            main_ram['h1234]<=8'h94;
            update_on_handback=1;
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
                              (fast && byte_out==8'hD2 && sp_base==16'h1000)))
                            $fatal(1,"invalid slot ROM setup");
                        sp_base_bank <= sp_bank;
                        aux_video=0;
                        dma_scb=0;
                        sp_bytes <= 0;
                        sp_bursts=0;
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
            if (!shadow[6] && dma_bank!=8'hFF) $fatal(1,"wrong physical vector bank");
        end
        if (phase==period-1 && owns && bus_out.wr_addr_rw_en && io) last_io<=offset;
        if (irq_n==0 && (fast ? local_main[16'h0300] : main_ram[16'h0300])!=0) irq_n<=1;
    end
    // Count CPU completions, including the cycles that need no FIFO request.
    // Trace only valid bus cycles. The sample includes data and vector pulls.
    int trace_fd, guest_cycles, local_hits, internal_cycles;
    int expansion_opcodes, expansion_data;
    bit high_bank_hit, updated_hit;
    // Without request capture neither cache may perform a read. This
    // includes an empty queue, backpressure and CPU-local RAM cycles.
    logic [14:0] prev_rom;
    logic [29:0] prev_line;
    logic check_hold = 0;
    always @(posedge clk) begin
        if (run && check_hold && (dut.rom_q !== prev_rom || dut.line_q !== prev_line))
            $fatal(1,"GS cache read without request capture");
        check_hold <= run && !dut.capture;
        prev_rom <= dut.rom_q;
        prev_line <= dut.line_q;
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
    always @(posedge clk) if (run && vtw.acc_island_i.crst_n && vtw.acc_island_i.ce) begin
        guest_cycles++;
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
        if (!real_rom && !sizing && !floppy && fast) begin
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
            if (fast && guest_addr < 24'h00C000 && vtw.acc_island_i.vector_n) begin
                local_ram_hits++;
                if (guest_addr < 512) local_low_hits++;
                if (vtw.acc_island_i.l0_byte !== backing[guest_addr[1:0]*8 +: 8])
                    $fatal(1,"stale local RAM at %h aux=%b",guest_addr,read_aux);
            end else if (fast && guest_addr >= 24'h020000 &&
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
            end else if (!vtw.acc_island_i.vector_n || guest_addr[23:17] != 7'h7F ||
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
                steps <= steps+1;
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
                repeat (5000) begin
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

    // Execute out of a different bank from the direct page. After one
    // warmup pass only the 64 physical counter stores should reach RAM.
    task automatic check_motherboard_loop(input logic [7:0] code_bank);
        logic [7:0] program_bytes[0:8];
        int visits, cycles, start_cycle, start_transfers, start_returns, start_resets;
        int start_hits, start_retired;
        bit data_loop;
        realtime t0;
        data_loop=$test$plusargs("DATA_LOOP");
        // SEI, CLD, LDX #$FF, TXS, JML bank:$8200
        program_bytes='{'h78,'hD8,'hA2,'hFF,'h9A,'h5C,0,'h82,code_bank};
        foreach (program_bytes[i]) main_ram['h8000+i]=program_bytes[i];
        rom_ff['hF800]='h4C; rom_ff['hF801]=0; rom_ff['hF802]='h80;
        // LDA $50, CLC, ADC #1, STA $50, BRA back
        program_bytes='{'hA5,'h50,'h18,'h69,1,'h85,'h50,'h80,'hF7};
        if (data_loop) begin
            // Prepend LDA $03/8345 to bank 02 code. Five more cycles
            // per pass, with no extra physical reads after warmup.
            expansion['h8200]='hAF; expansion['h8201]='h45;
            expansion['h8202]='h83; expansion['h8203]='h03;
            expansion['h8345]='h6C;
            program_bytes[8]='hF3;
        end
        foreach (program_bytes[i]) begin
            if (code_bank==1) aux_ram['h8200+i]=program_bytes[i];
            else expansion[(data_loop ? 'h8204 : 'h8200)+i]=program_bytes[i];
        end
        pulse_start();
        repeat (300000) begin
            @(posedge clk);
            if (run && vtw.acc_island_i.crst_n && vtw.acc_island_i.ce) begin
                cycles++;
                if (guest_opcode && guest_addr=={code_bank,16'h8200}) begin
                    visits++;
                    if (visits==2) begin
                        start_cycle=cycles;
                        start_retired=gs_retired_cycles;
                        start_hits=expansion_data_hits;
                        start_transfers=transfers;
                        start_returns=quiet_returns;
                        start_resets=host_resets;
                        t0=$realtime;
                    end
                    if (visits==66) begin
                        if (fast || live_divider!=0 || main_ram['h50]!==65 ||
                            cycles-start_cycle!=64*(data_loop ? 18 : 13) ||
                            gs_retired_cycles-start_retired!=cycles-start_cycle ||
                            expansion_data_hits-start_hits!=(data_loop ? 64 : 0) ||
                            transfers-start_transfers!=64 || quiet_returns==start_returns ||
                            host_resets-start_resets!=quiet_returns-start_returns)
                            $fatal(1,"bank %h counter %h cycles %d transfers %d quiet returns %d resets %d",
                                   code_bank,main_ram['h50],cycles-start_cycle,transfers-start_transfers,
                                   quiet_returns-start_returns,host_resets-start_resets);
                        $display("PASS GS motherboard loop bank=%h cycles=%0d stores=64 data_hits=%0d retired=%0d MHz=%0.5f",
                                 code_bank,cycles-start_cycle,expansion_data_hits-start_hits,
                                 gs_retired_cycles-start_retired,(gs_retired_cycles-start_retired)*1000.0/($realtime-t0));
                        $finish;
                    end
                end
            end
        end
        $fatal(1,"bank %h loop timed out at %h status=%h",code_bank,last_fetch,status);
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
        if (ram_mode!=0) begin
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
            if ((fast ? local_main[16'h0302] : main_ram[16'h0302])==8'h5A) begin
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
        ram_mode=$test$plusargs("FAST14") ? 2 : $test$plusargs("FAST8") ? 1 : 0;
        private_video=$test$plusargs("PRIVATE_VIDEO");
        video_rom01=$test$plusargs("VIDEO_ROM01");
        floppy=$test$plusargs("FLOPPY");
        native_floppy=floppy && $test$plusargs("NATIVE");
        pio=$test$plusargs("PIO");
        fault=$test$plusargs("SP_FAULT");
        real_rom=$test$plusargs("ROM01");
        sizing_rom3=$test$plusargs("SIZE03");
        sizing=sizing_rom3 || $test$plusargs("SIZE01");
        if ($test$plusargs("PHI975")) period=130;
        if ($test$plusargs("GUEST_TRACE")) trace_fd=$fopen("guest.trace","w");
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
        if (sizing) begin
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
            if (ram_mode!=0) begin
                $readmemh("gs_fast_fixture.mem",rom_ff,16'hF800);
                if (video_rom01) rom_ff['hFB59]=1;
                for (int i=0;i<29;i++) rom_ff['h301+i]=8'hEA;
                rom_ff['h301]='hA9; rom_ff['h302]='h7F;
                rom_ff['h313]='hA9; rom_ff['h314]='h7F;
                rom_ff['h31B]='hA2; rom_ff['h31C]='h60; rom_ff['h31D]='h6B;
                for (int i=0;i<29;i++) rom_fe['h30A+i]=rom_ff['h301+i];
            end else $readmemh("gs_boot_fixture.mem",rom_ff,16'hF800);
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
        if ($test$plusargs("BANK_LOOP"))
            check_motherboard_loop($test$plusargs("AUX_CODE") ? 8'h01 : 8'h02);
        pulse_start();
        fork
            begin
                if (sizing) begin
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
                    if (aux_commits != (pio ? 0 : fast ? 7 : 4) || aux_retries != (pio ? 0 : 1))
                        $fatal(1,"aux DMA completed %d retries %d",aux_commits,aux_retries);
                    $display("TIMING SmartPort CTRL to $0801 pio=%b fault=%b elapsed_ns=%0d",
                             pio,fault,$time-disk_start);
                    if (sp_busy || (pio ? sp_bytes!=0 : fault ? sp_bytes!=91 : sp_bytes!=512) ||
                        (pio || fault ? sp_commits!=0 || data_index!=512 : sp_commits!=1 ||
                         data_index!=0 || sp_bursts!=8))
                        $fatal(1,"SmartPort bytes=%0d commits=%0d pops=%0d",sp_bytes,sp_commits,data_index);
                    for (int i=0;i<512;i++) if ((fast ? local_main['h800+i] : main_ram['h800+i])!==block0[i])
                        $fatal(1,"boot block differs at %d",i);
                    if (ram_mode!=0) begin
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
                             local_dma!=(video_rom01 ? 0 : 512) ||
                             slow_ram['h2400]!==0 || main_ram['h800]!==0)))
                            $fatal(1,"private video count mismatch gfx=%d text=%d palette=%d DMA=%d",
                                   local_graphics,local_text,local_palette,local_dma);
                        if (!fast || !saved_block || fill_count!=1024 || extended!=(ram_mode==2) ||
                            test_ram_reads!=0 || !line_ops ||
                            expansion['hC037]!==0 || main_ram['hC037]!==0 || main_ram['h300]!==0 ||
                            aux_ram['hBFE0]!==8'hA9 || local_main['h300]!==1 || local_main['h301]!==1 ||
                            local_main['h320] !== (extended ? 8'hDE : 8'h7F) || nmi_reads!=2 ||
                            doc_stores!=7 || doc_acks!=7 || doc_reads!=35 || disk_commands!=1)
                            $fatal(1,"local RAM mode %d ceiling %h lines %d",ram_mode,local_main['h320],line_ops);
                        $display("PASS GS fast RAM mode=%d lines=%d physical=%d expansion opcodes=%0d data=%0d",
                                 ram_mode,line_ops,transfers,expansion_opcodes,expansion_data);
                        $finish;
                    end
                    if (expansion['hC037]!=8'h79 || aux_ram['hBFE0]!=8'hA9 ||
                        main_ram['hC037]!=8'h40 || main_ram['h300]!=1 || main_ram['h301]!=1 ||
                        nmi_reads!=2 || disk_commands!=1)
                        $fatal(1,"expansion=%h helper=%h flat=%h irq=%h nmi=%h vectors=%d disk=%d",
                            expansion['hC037],aux_ram['hBFE0],main_ram['hC037],
                            main_ram['h300],main_ram['h301],nmi_reads,disk_commands);
                    if (doc_stores!=7 || doc_acks!=7 || doc_reads!=35 ||
                        doc_pointer!==16'h12E0 || doc_control!==8'h05 ||
                        osc_control[0]!==1 || osc_control[1]!==1 ||
                        expansion['hC03C]!==8'h79 || main_ram['hC03E]!==8'h40)
                        $fatal(1,"Sound GLU sequence count %d/%d/%d pointer %h control %h",
                            doc_stores,doc_acks,doc_reads,doc_pointer,doc_control);
                    if (!quiet_returns || foreign_returns!=1)
                        $fatal(1,"missing quiet or foreign handback %0d/%0d",quiet_returns,foreign_returns);
                    $display("TIMING motherboard RAM quiet returns=%0d foreign=%0d",quiet_returns,foreign_returns);
                    if (local_hits==0 || internal_cycles==0 || ram_hits==0 || expansion_hits==0 || cache_handoffs==0 ||
                        test_ram_reads!=3 || !update_on_handback)
                        $fatal(1,"local/ROM/RAM hits=%d/%d/%d, physical test reads=%d",local_hits,rom_hits,ram_hits,test_ram_reads);
                    $display("TIMING Sound GLU: %0d writes, %0d acknowledgments, %0d guest data reads, pointer %h",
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
                repeat(4000000+(rom_goal*16+30000+
                    (real_rom || sizing ? 0 : pio ? 8 : fault ? 2 : 1)*512*128)*period) @(posedge clk);
                $fatal(1,"timeout status=%h bus=%h/%h host=%h guest=%h fetch=%h count=%d irq=%h nmi=%h disk=%d byte=%d",
                    status,dma_bank,offset,host_address,address,last_fetch,transfers,main_ram['h300],main_ram['h301],disk_commands,data_index);
            end
        join
    end
endmodule
