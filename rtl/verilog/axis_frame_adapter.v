// SPDX-License-Identifier: Apache-2.0
// One DMA packet per YUYV frame, one pixel per transfer. Data passes through
// unchanged. Only the video framing signals are generated here.
module axis_frame_adapter (
    input  wire        clk,
    input  wire        rst_n,
    input  wire [15:0] cfg_width,
    input  wire [15:0] cfg_height,
    input  wire        packet_valid,
    output wire        packet_ready,
    input  wire        packet_last,
    output wire        video_valid,
    input  wire        video_ready,
    output wire        video_sof,
    output wire        video_eol,
    output reg         frame_error
);
    reg [15:0] x, y;
    reg [15:0] last_x, last_y;
    reg [15:0] cfg_last_x, cfg_last_y;

    // Match the one-cycle configuration pipeline in input_buffer. The
    // dimensions are always at least 16x8 after FRAME_DIM sanitization.
    always @(posedge clk) begin
        cfg_last_x <= cfg_width  - 16'd1;
        cfg_last_y <= cfg_height - 16'd1;
    end

    assign video_sof = (x == 0) && (y == 0);
    assign video_eol = (x == last_x);
    wire expected_last = video_eol && (y == last_y);
    wire mismatch = packet_last != expected_last;

    // Consume a malformed beat without forwarding it. Block further input
    // until reset so a truncated packet cannot complete a partial image.
    assign packet_ready = rst_n && !frame_error && video_ready;
    assign video_valid = rst_n && !frame_error && packet_valid && !mismatch;

    always @(posedge clk) begin
        if (!rst_n) begin
            x <= 0;
            y <= 0;
            last_x <= 16'hffff;
            last_y <= 16'hffff;
            frame_error <= 1'b0;
        end else if (packet_valid && packet_ready) begin
            if (mismatch) begin
                frame_error <= 1'b1;
            end else begin
                if (video_sof) begin
                    last_x <= cfg_last_x;
                    last_y <= cfg_last_y;
                end
                if (video_eol) begin
                    x <= 0;
                    y <= expected_last ? 16'd0 : y + 16'd1;
                end else begin
                    x <= x + 16'd1;
                end
            end
        end
    end
endmodule
