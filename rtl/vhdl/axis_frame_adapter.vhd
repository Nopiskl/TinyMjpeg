-- SPDX-License-Identifier: Apache-2.0
-- One DMA packet per YUYV frame. The pixel bus passes through unchanged.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity axis_frame_adapter is
    port (
        clk          : in  std_logic;
        rst_n        : in  std_logic;
        cfg_width    : in  std_logic_vector(15 downto 0);
        cfg_height   : in  std_logic_vector(15 downto 0);
        packet_valid : in  std_logic;
        packet_ready : out std_logic;
        packet_last  : in  std_logic;
        video_valid  : out std_logic;
        video_ready  : in  std_logic;
        video_sof    : out std_logic;
        video_eol    : out std_logic;
        frame_error  : out std_logic
    );
end entity;

architecture rtl of axis_frame_adapter is
    signal x, y : unsigned(15 downto 0) := (others => '0');
    signal last_x, last_y : unsigned(15 downto 0) := (others => '1');
    signal cfg_last_x, cfg_last_y : unsigned(15 downto 0);
    signal sof, eol, expected_last, mismatch, ready_i : std_logic;
    signal error_r : std_logic := '0';
begin
    sof <= '1' when x = 0 and y = 0 else '0';
    eol <= '1' when x = last_x else '0';
    expected_last <= eol when y = last_y else '0';
    mismatch <= packet_last xor expected_last;

    ready_i <= rst_n and not error_r and video_ready;
    packet_ready <= ready_i;
    video_valid <= rst_n and not error_r and packet_valid and not mismatch;
    video_sof <= sof;
    video_eol <= eol;
    frame_error <= error_r;

    process (clk)
    begin
        if rising_edge(clk) then
            -- Match input_buffer's configuration latency. FRAME_DIM is
            -- sanitized to at least 16x8 before it reaches this block.
            cfg_last_x <= unsigned(cfg_width) - 1;
            cfg_last_y <= unsigned(cfg_height) - 1;
            if rst_n = '0' then
                x <= (others => '0');
                y <= (others => '0');
                last_x <= (others => '1');
                last_y <= (others => '1');
                error_r <= '0';
            elsif packet_valid = '1' and ready_i = '1' then
                if mismatch = '1' then
                    -- Drop the malformed beat and wait for a datapath reset.
                    error_r <= '1';
                else
                    if sof = '1' then
                        last_x <= cfg_last_x;
                        last_y <= cfg_last_y;
                    end if;
                    if eol = '1' then
                        x <= (others => '0');
                        if expected_last = '1' then
                            y <= (others => '0');
                        else
                            y <= y + 1;
                        end if;
                    else
                        x <= x + 1;
                    end if;
                end if;
            end if;
        end if;
    end process;
end architecture;
