// SPDX-License-Identifier: GPL-2.0-only
// A 64-bit AXI stream master and sink for one guest-submitted job.
#include "Vtinymjpeg_axi.h"
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

static Vtinymjpeg_axi dut;
static unsigned cycles;

static void tick()
{
    if (++cycles > 15000000)
        throw std::runtime_error("RTL watchdog");
    dut.clk = 1;
    dut.eval();
    dut.clk = 0;
    dut.eval();
}

static void write_reg(unsigned addr, unsigned value)
{
    dut.s_axi_awaddr = addr;
    dut.s_axi_wdata = value;
    dut.s_axi_awvalid = dut.s_axi_wvalid = 1;
    dut.s_axi_wstrb = 15;
    dut.s_axi_bready = 1;
    do {
        dut.eval();
        const bool aw = dut.s_axi_awready, w = dut.s_axi_wready;
        tick();
        if (aw)
            dut.s_axi_awvalid = 0;
        if (w)
            dut.s_axi_wvalid = 0;
    } while (dut.s_axi_awvalid || dut.s_axi_wvalid);
    while (!dut.s_axi_bvalid)
        tick();
    if (dut.s_axi_bresp)
        throw std::runtime_error("AXI write failed");
    tick();
}

static unsigned read_reg(unsigned addr)
{
    dut.s_axi_araddr = addr;
    dut.s_axi_arvalid = dut.s_axi_rready = 1;
    dut.eval();
    while (!dut.s_axi_arready)
        tick();
    tick();
    dut.s_axi_arvalid = 0;
    while (!dut.s_axi_rvalid)
        tick();
    if (dut.s_axi_rresp)
        throw std::runtime_error("AXI read failed");
    const auto value = dut.s_axi_rdata;
    tick();
    return value;
}

int main(int argc, char **argv)
{
    if (argc != 5)
        return 1;
    const unsigned width = std::stoul(argv[1]), height = std::stoul(argv[2]);
    const unsigned quality = std::stoul(argv[3]), capacity = std::stoul(argv[4]);
    const unsigned size = width * height * 2;
    std::vector<uint8_t> raw(size), jpeg;
    if (fread(raw.data(), 1, size, stdin) != size || fgetc(stdin) != EOF)
        return 2;
    dut.rst_n = 0;
    dut.clk = 0;
    dut.s_axis_tvalid = dut.s_axi_awvalid = dut.s_axi_wvalid = dut.s_axi_arvalid = 0;
    dut.s_axi_arprot = dut.s_axi_awprot = 0;
    dut.m_axis_tready = 1;
    dut.eval();
    for (int i = 0; i < 8; i++)
        tick();
    dut.rst_n = 1;
    write_reg(0, 2);
    write_reg(0, 0);
    write_reg(4, 2);
    write_reg(0x18, height << 16 | width);
    write_reg(0x0c, quality);
    write_reg(0x10, 0);
    write_reg(0x24, capacity);
    write_reg(0, 1);
    unsigned pos = 0;
    bool last = false;
    dut.s_axis_tkeep = 0xff;
    while (!last) {
        dut.s_axis_tvalid = pos < size;
        dut.s_axis_tlast = pos + 8 == size;
        if (pos < size)
            std::memcpy(&dut.s_axis_tdata, &raw[pos], 8);
        dut.eval();
        if (dut.s_axis_tvalid && dut.s_axis_tready)
            pos += 8;
        if (dut.m_axis_tvalid) {
            last = dut.m_axis_tlast;
            unsigned keep = dut.m_axis_tkeep;
            if (!keep || (keep & (keep + 1)) || (!last && keep != 255))
                return 3;
            for (unsigned i = 0; keep; i++, keep >>= 1)
                jpeg.push_back(dut.m_axis_tdata >> (8 * i));
        }
        tick();
    }
    if (pos != size || jpeg.size() > capacity || read_reg(0x28) != 9 ||
        read_reg(0x14) != jpeg.size() || read_reg(0x2c) != jpeg.size())
        return 4;
    dut.final();
    return fwrite(jpeg.data(), 1, jpeg.size(), stdout) == jpeg.size() ? 0 : 5;
}
