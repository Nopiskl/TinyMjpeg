// SPDX-License-Identifier: Apache-2.0
`timescale 1ns/1ps
module tb_tinymjpeg_axi;
    localparam W = `TEST_WIDTH, N = W/8, P = W/16;
    reg clk = 0, rst_n = 0;
    always #5 clk = !clk;
    reg [W-1:0] si;
    reg [N-1:0] keep;
    reg valid = 0, last = 0, ready = 0;
    wire accept, vo, lo;
    wire [N-1:0] ko;
    wire [W-1:0] dout;
    reg [5:0] aw, ar;
    reg [31:0] wd;
    reg [3:0] strb;
    reg av = 0, wv = 0, br = 0, arv = 0, rr = 0;
    wire aok, wok, bv, arok, rv;
    wire [1:0] resp, rresp;
    wire [31:0] rd;
    reg [15:0] pixels [0:511];
    tinymjpeg_axi #(.DATA_WIDTH(W), .MAX_WIDTH(64), .MAX_HEIGHT(16)) dut (
        .clk(clk), .rst_n(rst_n),
        .s_axis_tdata(si), .s_axis_tvalid(valid), .s_axis_tkeep(keep),
        .s_axis_tlast(last), .s_axis_tready(accept),
        .m_axis_tdata(dout), .m_axis_tkeep(ko), .m_axis_tlast(lo),
        .m_axis_tvalid(vo), .m_axis_tready(ready),
        .s_axi_awaddr(aw), .s_axi_awprot(3'b0), .s_axi_awvalid(av), .s_axi_awready(aok),
        .s_axi_wdata(wd), .s_axi_wstrb(strb), .s_axi_wvalid(wv), .s_axi_wready(wok),
        .s_axi_bvalid(bv), .s_axi_bready(br), .s_axi_bresp(resp),
        .s_axi_araddr(ar), .s_axi_arprot(3'b0), .s_axi_arvalid(arv), .s_axi_arready(arok),
        .s_axi_rdata(rd), .s_axi_rvalid(rv), .s_axi_rready(rr), .s_axi_rresp(rresp)
    );

    task automatic wr(input [5:0] addr, input [31:0] data,
                      input [3:0] mask = 15, input [1:0] status = 0);
        fork
            begin
                if (data[0]) repeat (2) @(negedge clk);
                @(negedge clk); aw = addr; av = 1;
                do @(posedge clk); while (!aok);
                @(negedge clk); av = 0;
            end
            begin
                if (!data[0]) repeat (2) @(negedge clk);
                @(negedge clk); wd = data; strb = mask; wv = 1;
                do @(posedge clk); while (!wok);
                @(negedge clk); wv = 0;
            end
        join
        wait (bv);
        repeat (3) begin
            @(posedge clk);
            if (!bv || resp !== status) $fatal(1,"B response %h",addr);
        end
        @(negedge clk); br = 1;
        @(negedge clk); br = 0;
    endtask

    task automatic check(input [5:0] addr, input [31:0] expected);
        @(negedge clk); ar = addr; arv = 1;
        do @(posedge clk); while (!arok);
        @(negedge clk); arv = 0;
        wait (rv);
        repeat (2) begin
            @(posedge clk);
            if (!rv || rresp !== 0 || rd !== expected)
                $fatal(1,"read %h got %h expected %h",addr,rd,expected);
        end
        @(negedge clk); rr = 1;
        @(negedge clk); rr = 0;
    endtask

    task automatic start_frame(input integer limit, input integer height = 8,
                               input integer quality = 95);
        wr('h00,2);
        wr('h00,0);
        check('h28,0);
        check('h2c,0);
        wr('h18,(height << 16) | 64);
        wr('h0c,quality);
        wr('h24,limit);
        wr('h00,1);
        wr('h24,0,15,2);
        check('h24,limit);
    endtask

    task automatic send_frame(input bit mark_end = 1);
        integer i, j;
        for (i = 0; i < 512; i = i + P) begin
            if (i%11 == 0) repeat (2) @(negedge clk);
            @(negedge clk);
            for (j = 0; j < P; j = j+1) si[16*j +: 16] = pixels[i+j];
            valid = 1; keep = '1; last = mark_end && i + P == 512;
            do @(posedge clk); while (!accept);
            @(negedge clk); valid = 0;
        end
    endtask

    reg stalled = 0;
    reg [W+N:0] held;
    always @(posedge clk) begin
        if (stalled && (!vo || {lo,ko,dout} !== held)) $fatal(1,"unstable output");
        stalled <= vo && !ready;
        held <= {lo,ko,dout};
    end

    task automatic encode(input integer limit, input string path);
        integer fd, count, i, cycle, size;
        reg finished;
        start_frame(limit);
        size = limit < 861 ? limit : 861;
        fd = $fopen(path,"wb");
        if (!fd) $fatal(1,"open output");
        count = 0; cycle = 0; finished = 0;
        fork
            send_frame();
            begin
                while (!finished) begin
                    @(negedge clk);
                    cycle = cycle + 1;
                    ready = cycle%13 > 4;
                    if (vo && lo) begin
                        ready = 0;
                        check('h28,limit < 861 ? 10 : 8);
                        check('h2c,0);
                        if (limit >= 861) check('h14,861);
                        ready = 1;
                    end
                    @(posedge clk);
                    if (vo && ready) begin
                        if (ko !== ({N{1'b1}} >> (size-count < N ? N-(size-count) : 0)))
                            $fatal(1,"incorrect keep at %d",count);
                        for (i = 0; i < N; i = i+1) if (ko[i]) begin
                            $fwrite(fd,"%c",dout[8*i +: 8]);
                            count = count + 1;
                        end
                        if (lo !== (count == size)) $fatal(1,"TLAST at %d",count);
                        finished = lo;
                    end
                end
                @(negedge clk); ready = 0;
            end
        join
        $fclose(fd);
        check('h28,limit < 861 ? 11 : 9);
        check('h2c,size);
        if (vo || accept) $fatal(1,"unexpected second packet");
    endtask
    // The Linux guest submits one actual 64x8 frame per simulation.
    // Count accepted lanes independently of both hardware byte counters.
    task automatic guest_frame(input integer quality, input integer capacity);
        integer fd, count, i;
        reg finished;
        start_frame(capacity,8,quality);
        fd = $fopen("capture.jpg","wb");
        if (!fd) $fatal(1,"open capture");
        count = 0; finished = 0;
        fork
            send_frame();
            begin
                while (!finished) begin
                    @(negedge clk); ready = 1;
                    @(posedge clk);
                    if (vo) begin
                        if (ko == 0 || (!lo && !(&ko)) || (ko & (ko + 1'b1)) != 0)
                            $fatal(1,"invalid TKEEP");
                        for (i = 0; i < N; i = i+1) if (ko[i]) begin
                            $fwrite(fd,"%c",dout[8*i +: 8]);
                            count = count + 1;
                        end
                        finished = lo;
                    end
                end
                @(negedge clk); ready = 0;
            end
        join
        $fclose(fd);
        check('h28,9);
        check('h14,count);
        check('h2c,count);
        $display("GUEST FRAME OK %0d",count);
    endtask
    integer guest_quality, guest_limit;
    initial begin
        $readmemh("yuyv_input.hex",pixels);
        repeat (8) @(negedge clk);
        rst_n = 1;
        if ($value$plusargs("guest_quality=%d",guest_quality)) begin
            if (!$value$plusargs("guest_limit=%d",guest_limit))
                $fatal(1,"missing output capacity");
            guest_frame(guest_quality,guest_limit);
            $finish;
        end
        check('h20,'h544d4a01);
        check('h30,W);
        check('h1c,'h00100040);
        wr('h24,'h11223344);
        wr('h24,'haabbccdd,5);
        check('h24,'h11bb33dd);
        start_frame(0);
        if (accept) $fatal(1,"zero capacity");
        start_frame(1024);
        @(negedge clk); valid = 1; keep = 0;
        @(negedge clk); valid = 0;
        check('h28,12);
        if (accept) $fatal(1,"bad TKEEP");
        start_frame(1024);
        @(negedge clk); valid = 1; keep = '1; last = 1; si = 0;
        @(negedge clk); valid = 0;
        repeat (12) @(posedge clk);
        check('h04,4);
        // An early overflow can block TX before the second MCU row arrives.
        // Do not wait for input TLAST before reporting it to software.
        start_frame(3,16);
        send_frame(0);
        ready = 1;
        do @(posedge clk); while (!(vo && lo));
        @(negedge clk); ready = 0;
        check('h28,11);
        check('h2c,3);
        if (accept) $fatal(1,"accepted input after overflow");
        encode(1024,"normal.jpg");
        encode(856,"full-beat.bin");
        encode(857,"short.bin");
        encode(861,"exact.jpg");
        $display("ALL TESTS PASSED");
        $finish;
    end
    initial #2000000 $fatal(1,"WATCHDOG");
endmodule
