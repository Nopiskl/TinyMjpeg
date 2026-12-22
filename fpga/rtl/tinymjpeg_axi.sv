// SPDX-License-Identifier: Apache-2.0
// Single-clock, one-job-at-a-time DMA endpoint. One YUYV packet in, one
// bounded JPEG packet out. The low byte lane is first in memory.
module tinymjpeg_axi #(
    parameter integer DATA_WIDTH = 64,
    parameter integer MAX_WIDTH = 1920,
    parameter integer MAX_HEIGHT = 1080,
    parameter integer HUFF_BANKS = 4
) (
    input  wire clk, rst_n,
    input  wire [DATA_WIDTH-1:0] s_axis_tdata,
    input  wire [DATA_WIDTH/8-1:0] s_axis_tkeep,
    input  wire s_axis_tvalid, s_axis_tlast,
    output wire s_axis_tready,
    output reg  [DATA_WIDTH-1:0] m_axis_tdata,
    output reg  [DATA_WIDTH/8-1:0] m_axis_tkeep,
    output reg  m_axis_tvalid, m_axis_tlast,
    input  wire m_axis_tready,
    input  wire [5:0] s_axi_awaddr, s_axi_araddr,
    input  wire [2:0] s_axi_awprot, s_axi_arprot,
    input  wire s_axi_awvalid, s_axi_wvalid, s_axi_bready,
    output wire s_axi_awready, s_axi_wready,
    input  wire [31:0] s_axi_wdata,
    input  wire [3:0] s_axi_wstrb,
    output wire [1:0] s_axi_bresp,
    output wire s_axi_bvalid,
    input  wire s_axi_arvalid, s_axi_rready,
    output wire s_axi_arready,
    output wire [31:0] s_axi_rdata,
    output wire [1:0] s_axi_rresp,
    output wire s_axi_rvalid
);
    localparam integer LANES = DATA_WIDTH / 8;
    localparam integer PIXELS = DATA_WIDTH / 16;
    localparam integer LANE_W = $clog2(LANES);
    initial begin
        if (DATA_WIDTH != 16 && DATA_WIDTH != 32 && DATA_WIDTH != 64)
            $fatal(1, "DATA_WIDTH must be 16, 32 or 64");
    end

    // Store independent AW and W requests before routing either channel.
    // Only one write and one read can be outstanding at a time.
    reg have_aw, have_w, sending, sent_aw, sent_w, local_b;
    reg [5:0] awaddr;
    reg [31:0] wdata, capacity;
    reg [3:0] wstrb;
    reg [1:0] local_bresp;
    reg enabled, soft_reset;
    wire awready, wready, bvalid;
    wire [1:0] bresp;
    wire [31:0] write_mask = {{8{wstrb[3]}}, {8{wstrb[2]}},
                              {8{wstrb[1]}}, {8{wstrb[0]}}};
    assign s_axi_awready = !have_aw && !sending && !local_b;
    assign s_axi_wready = !have_w && !sending && !local_b;
    assign s_axi_bvalid = local_b || (sending && bvalid);
    assign s_axi_bresp = local_b ? local_bresp : bresp;
    always @(posedge clk) begin
        if (!rst_n) begin
            have_aw <= 0; have_w <= 0; sending <= 0;
            sent_aw <= 0; sent_w <= 0; local_b <= 0;
            local_bresp <= 0; enabled <= 0; soft_reset <= 0;
            capacity <= 0;
        end else begin
            if (s_axi_awready && s_axi_awvalid) begin
                awaddr <= s_axi_awaddr;
                have_aw <= 1;
            end
            if (s_axi_wready && s_axi_wvalid) begin
                wdata <= s_axi_wdata;
                wstrb <= s_axi_wstrb;
                have_w <= 1;
            end
            if (have_aw && have_w) begin
                have_aw <= 0; have_w <= 0;
                if (awaddr[5]) begin
                    local_b <= 1;
                    local_bresp <= 2'b10;
                    if (awaddr == 6'h24 && !enabled) begin
                        capacity <= (capacity & ~write_mask) | (wdata & write_mask);
                        local_bresp <= 0;
                    end
                end else begin
                    sending <= 1; sent_aw <= 0; sent_w <= 0;
                end
            end
            if (sending && awready) sent_aw <= 1;
            if (sending && wready) sent_w <= 1;
            if (sending && bvalid && awaddr[4:2] == 0 && wstrb[0]) begin
                enabled <= wdata[0];
                soft_reset <= wdata[1];
            end
            if (s_axi_bvalid && s_axi_bready) begin
                sending <= 0;
                local_b <= 0;
            end
        end
    end

    reg [31:0] packed_bytes, transferred, job_limit;
    reg started, input_done, sealed, done, overflow, keep_error;
    wire [31:0] flags = {28'd0, started, keep_error, overflow, done};
    wire arready, rvalid;
    wire [31:0] rdata;
    wire [1:0] rresp;
    reg local_r;
    reg [31:0] local_data;
    assign s_axi_arready = !local_r && arready;
    assign s_axi_rvalid = local_r || rvalid;
    assign s_axi_rdata = local_r ? local_data : rdata;
    assign s_axi_rresp = local_r ? 2'b00 : rresp;
    always @(posedge clk) begin
        if (!rst_n) begin
            local_r <= 0;
            local_data <= 0;
        end else if (s_axi_arvalid && s_axi_arready && s_axi_araddr[5]) begin
            local_r <= 1;
            case (s_axi_araddr[4:2])
                0: local_data <= 32'h544d4a01; // TMJ, ABI 1
                1: local_data <= capacity;
                2: local_data <= flags;
                3: local_data <= transferred;
                4: local_data <= DATA_WIDTH;
                default: local_data <= 0;
            endcase
        end else if (s_axi_rready) local_r <= 0;
    end

    // A complete MCU occupies 256 bytes, so every legal input packet is
    // an integral number of beats on all supported buses.
    reg [DATA_WIDTH-1:0] pixels;
    reg [LANE_W:0] remaining;
    reg packet_end;
    wire pixel_ready;
    wire pixel_valid = remaining != 0;
    wire pixel_last = packet_end && remaining == 1;
    wire take_pixel = pixel_valid && pixel_ready;
    wire clear_job = !rst_n || soft_reset;
    assign s_axis_tready = !clear_job && enabled && (started || capacity != 0) &&
                           !input_done && !keep_error && !sealed &&
                           (!pixel_valid || (remaining == 1 && pixel_ready));
    always @(posedge clk) begin
        if (clear_job) begin
            started <= 0; input_done <= 0; keep_error <= 0;
            remaining <= 0; packet_end <= 0; job_limit <= 0;
        end else if (s_axis_tvalid && s_axis_tready) begin
            if (!started) job_limit <= capacity;
            started <= 1;
            input_done <= s_axis_tlast;
            if (&s_axis_tkeep) begin
                pixels <= s_axis_tdata;
                remaining <= PIXELS;
                packet_end <= s_axis_tlast;
            end else begin
                remaining <= 0;
                keep_error <= 1;
            end
        end else if (take_pixel) begin
            pixels <= pixels >> 16;
            remaining <= remaining - 1'b1;
        end
    end

    // Stop accepting bytes at the limit, including during a downstream
    // stall. Send exactly one TLAST and never expose a truncated JPEG as OK.
    wire [7:0] jpg_data;
    wire jpg_valid, jpg_last;
    wire jpg_ready = started && !sealed && (!m_axis_tvalid || m_axis_tready);
    wire at_limit = (packed_bytes + 32'd1 == job_limit);
    wire [LANE_W-1:0] lane = packed_bytes[LANE_W-1:0];
    always @(posedge clk) begin
        if (clear_job) begin
            m_axis_tdata <= 0; m_axis_tkeep <= 0;
            m_axis_tvalid <= 0; m_axis_tlast <= 0;
            packed_bytes <= 0; transferred <= 0;
            sealed <= 0; done <= 0; overflow <= 0;
        end else begin
            if (m_axis_tvalid && m_axis_tready) begin
                m_axis_tvalid <= 0; m_axis_tlast <= 0;
                if (m_axis_tlast) begin
                    transferred <= packed_bytes;
                    done <= 1;
                end
            end
            if (jpg_valid && jpg_ready) begin
                m_axis_tdata[8*lane +: 8] <= jpg_data;
                m_axis_tkeep <= {LANES{1'b1}} >> (LANES-1-lane);
                packed_bytes <= packed_bytes + 32'd1;
                m_axis_tvalid <= (&lane) || jpg_last || at_limit;
                m_axis_tlast <= jpg_last || at_limit;
                sealed <= jpg_last || at_limit;
                overflow <= at_limit && !jpg_last;
            end
        end
    end

    mjpegzero_enc_top #(
        .IMG_WIDTH(MAX_WIDTH), .IMG_HEIGHT(MAX_HEIGHT), .LITE_MODE(0),
        .DMA_INPUT(1), .RGB_INPUT(0), .HUFF_BANKS(HUFF_BANKS)
    ) core (
        .clk(clk), .rst_n(rst_n),
        .s_axis_vid_tdata(pixels[15:0]), .s_axis_vid_tvalid(pixel_valid),
        .s_axis_vid_tready(pixel_ready), .s_axis_vid_tlast(pixel_last),
        .s_axis_vid_tuser(1'b0),
        .m_axis_jpg_tdata(jpg_data), .m_axis_jpg_tvalid(jpg_valid),
        .m_axis_jpg_tready(jpg_ready), .m_axis_jpg_tlast(jpg_last),
        .s_axi_awaddr(awaddr[4:0]), .s_axi_awvalid(sending && !sent_aw),
        .s_axi_awready(awready), .s_axi_wdata(wdata), .s_axi_wstrb(wstrb),
        .s_axi_wvalid(sending && !sent_w), .s_axi_wready(wready),
        .s_axi_bvalid(bvalid), .s_axi_bready(sending && s_axi_bready),
        .s_axi_bresp(bresp), .s_axi_araddr(s_axi_araddr[4:0]),
        .s_axi_arvalid(!local_r && !s_axi_araddr[5] && s_axi_arvalid),
        .s_axi_arready(arready), .s_axi_rvalid(rvalid), .s_axi_rdata(rdata),
        .s_axi_rready(s_axi_rready), .s_axi_rresp(rresp)
    );
endmodule
