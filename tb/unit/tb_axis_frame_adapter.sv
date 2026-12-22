// SPDX-License-Identifier: Apache-2.0
// One 720p packet. Pause on the last pixel of every line, including EOF.
`timescale 1ns/1ps
module tb_axis_frame_adapter;
    localparam W = 1280, H = 720;
    reg clk = 0, rst_n = 0;
    reg packet_valid = 0, packet_last = 0, video_ready = 0;
    wire packet_ready, video_valid, video_sof, video_eol, frame_error;
    integer pixels = 0, starts = 0, lines = 0, ends = 0;
    integer x, y;
    always #5 clk = !clk;

    axis_frame_adapter dut (
        .clk(clk), .rst_n(rst_n), .cfg_width(16'd1280), .cfg_height(16'd720),
        .packet_valid(packet_valid), .packet_ready(packet_ready), .packet_last(packet_last),
        .video_valid(video_valid), .video_ready(video_ready),
        .video_sof(video_sof), .video_eol(video_eol), .frame_error(frame_error)
    );

    always @(posedge clk) begin
        if (rst_n && packet_valid) begin
            if (frame_error !== 1'b0 || packet_ready !== video_ready ||
                video_valid !== 1'b1 || video_sof !== (pixels == 0) ||
                video_eol !== (pixels % W == W-1))
                $fatal(1, "FAIL: unexpected framing at pixel %0d", pixels);
            if (video_ready) begin
                pixels = pixels + 1;
                starts = starts + video_sof;
                lines = lines + video_eol;
                ends = ends + packet_last;
            end
        end
    end

    initial begin
        repeat (4) @(negedge clk);
        rst_n = 1;
        packet_valid = 1;
        for (y = 0; y < H; y = y+1) begin
            for (x = 0; x < W; x = x+1) begin
                packet_last = (x == W-1 && y == H-1);
                if (x == W-1) begin
                    video_ready = 0;
                    repeat (3) @(negedge clk);
                end
                video_ready = 1;
                @(negedge clk);
            end
        end
        packet_valid = 0;
        $display("pixels=%0d SOF=%0d EOL=%0d TLAST=%0d", pixels, starts, lines, ends);
        if (pixels != W*H || starts != 1 || lines != H || ends != 1 || frame_error !== 0)
            $fatal(1, "FAIL: 720p transfer counts");
        $display("ALL TESTS PASSED");
        $finish;
    end
endmodule
