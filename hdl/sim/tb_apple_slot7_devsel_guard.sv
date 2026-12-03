`timescale 1ns / 1ps
module tb_apple_slot7_devsel_guard;
    logic confirmed_gs;
    globals::AppleBus_read ab_read_in, ab_read_out;
    apple_slot7_cycle_guard dut (.*);
    initial begin
        ab_read_in = '0;
        ab_read_in.addr = 16'hC0F0;
        ab_read_in.sss_en = 1;
        ab_read_in.serve_en = 1;
        ab_read_in.data_en = 1;
        for (int pins = 0; pins < 8; pins++) begin
            {confirmed_gs, ab_read_in.m2sel, ab_read_in.devsel_n} = pins[2:0];
            #1;
            if ({ab_read_out.sss_en, ab_read_out.serve_en, ab_read_out.data_en}
                !== {3{!(confirmed_gs && ab_read_in.m2sel)}})
                $fatal(1, "slot-7 phases for pins %b", pins[2:0]);
        end
        $display("APPLE SLOT7 DEVSEL GUARD PASS");
        $finish;
    end
endmodule
