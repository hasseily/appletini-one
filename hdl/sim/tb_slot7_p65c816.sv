`timescale 1ns/1ps

// Execute the production slot ROM from reset on Multitini's IIgs CPU.
// The fixture supplies motherboard registers and records actual CPU writes.
module tb_slot7_p65c816;
    logic clk = 0, reset_n = 0, counters_running, onboard_accelerator;
    always #5 clk = !clk;
    logic [7:0] memory [0:65535];
    wire [23:0] address;
    wire [7:0] data_out;
    logic [7:0] data_in;
    wire write_n, vda;
    int ticks, commands, switch_writes;
    logic [7:0] initial_state, switch_bits;
    logic state_replayed;
    localparam logic [7:0] EXPECTED [0:8] =
        '{8'h01, 8'h24, 8'h28, 8'h01, 8'hE1, 8'h10, 8'hF5, 8'h27, 8'hF6};
    localparam logic [7:0] PROMPT [0:10] =
        '{8'hC1,8'hBA,8'hC1,8'hD0,8'hD0,8'hCC,8'hC5,8'hD4,8'hC9,8'hCE,8'hC9};
    localparam logic [7:0] SWITCH_BASE [0:7] =
        '{8'h5E, 8'h56, 8'h52, 8'h50, 8'h0E, 8'h0C, 8'h0A, 8'h00};

    P65C816 cpu (
        .CLK(clk), .RST_N(reset_n), .CE(1'b1), .RDY_IN(1'b1),
        .NMI_N(1'b1), .IRQ_N(1'b1), .ABORT_N(1'b1),
        .D_IN(data_in), .D_OUT(data_out), .A_OUT(address), .WE(write_n),
        .VDA(vda), .VPA(), .RDY_OUT(), .MLB(), .VPB(), .I_FLAG()
    );
    always_comb begin
        data_in = memory[address[15:0]];
        case (address[15:0])
            16'hC02E: data_in = counters_running ? 8'h80 + ticks / 130 : 0;
            16'hC02F: data_in = counters_running ?
                {1'((ticks / 65) % 2), 7'((ticks % 65) == 0 ? 0 : 63 + ticks % 65)} : 0;
            16'hC068: data_in = initial_state;
            16'hC046: data_in = {2'b0,switch_bits[0],5'b0};
            16'hC01D: data_in = {switch_bits[1],7'b0};
            16'hC01B: data_in = {switch_bits[2],7'b0};
            16'hC01A: data_in = {switch_bits[3],7'b0};
            16'hC01E: data_in = {switch_bits[4],7'b0};
            16'hC01F: data_in = {switch_bits[5],7'b0};
            16'hC017: data_in = {switch_bits[6],7'b0};
            16'hC018: data_in = {switch_bits[7],7'b0};
            16'hC022: data_in = 8'h01;
            16'hC029: data_in = 8'hE1;
            16'hC02B: data_in = 8'h10;
            16'hC034: data_in = 8'hF5;
            16'hC02D: data_in = 8'hF6;
            16'hC0F0: data_in = 0;
            16'hC0F2: data_in = {onboard_accelerator, 7'b0};
            default: ;
        endcase
    end
    always @(posedge clk) begin
        if (reset_n) begin
            ticks <= ticks + 1;
            if (vda && !write_n) begin
                memory[address[15:0]] <= data_out;
                if (address == 'hC0F0) begin
                    if (counters_running && commands < 9 && data_out !== EXPECTED[commands])
                        $fatal(1, "report byte %0d was %h", commands, data_out);
                    if (!counters_running && commands == 1 && data_out !== 8'h20)
                        $fatal(1, "inconclusive 65816 reported %h", data_out);
                    commands++;
                end
                if (address == 'hC068) begin
                    if (commands != 2 || data_out !== initial_state) $fatal(1, "State replay");
                    state_replayed = 1;
                end
                if (commands == 2 && state_replayed && address[15:8] == 8'hC0 &&
                    address != 'hC068) begin
                    if (switch_writes >= 8 ||
                        address[7:0] !== SWITCH_BASE[switch_writes] + switch_bits[switch_writes])
                        $fatal(1, "switch %0d at %h", switch_writes, address);
                    switch_writes++;
                end
            end
        end
    end
    task automatic boot(input bit overlay, input bit known, input logic [7:0] switches,
                        input bit accelerator = 0);
        reset_n = 0;
        repeat (8) @(negedge clk);
        $readmemh("boot_menu_slot7.mem", memory, 'hC700, 'hC7FF);
        if (overlay) $readmemh("vtw_c8.mem", memory, 'hC800, 'hC9FF);
        else $readmemh("boot_menu_slot7_c8.mem", memory, 'hC800, 'hC9FF);
        memory['hFFFC] = 0; memory['hFFFD] = 'hC7;
        foreach (PROMPT[i]) memory['h07ED + i] = 0;
        memory['h07EA] = 8'hB1; // final digit of "ROM Version 01"
        ticks = 0; commands = 0; switch_writes = 0; state_replayed = 0;
        counters_running = known;
        onboard_accelerator = accelerator;
        switch_bits = switches;
        initial_state = switches[0] ? 'h10 : 0;
        reset_n = 1;
        repeat (40000) begin
            @(negedge clk);
            if (memory['h07ED] === 8'hC1) begin
                if (memory['h07EA] !== 8'hB1) $fatal(1, "overwrote ROM version");
                foreach (PROMPT[i])
                    if (memory['h07ED + i] !== PROMPT[i]) $fatal(1, "prompt byte %0d", i);
                if (commands != (accelerator ? 1 : known ? 9 : 2) ||
                    switch_writes != ((known && !accelerator) ? 8 : 0) ||
                    state_replayed != (known && !accelerator))
                    $fatal(1, "prompt before report completed");
                return;
            end
        end
        $fatal(1, "no prompt, PC=%h commands=%d", address, commands);
    endtask
    initial begin
        for (int image = 0; image < 2; image++) begin
            boot(image[0], 1, 0);
            boot(image[0], 1, 'hFF);
            for (int bitnum = 0; bitnum < 8; bitnum++)
                boot(image[0], 1, 8'h01 << bitnum);
            boot(image[0], 0, 0);
            boot(image[0], 1, 'hFF, 1); // already-identified host, noisy counters
        end
        $display("PASS P65C816 executed both slot ROMs, GS replay, unknown CPU host and prompt");
        $finish;
    end
endmodule
