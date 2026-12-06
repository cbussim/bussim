-- SPDX-License-Identifier: GPL-2.0-or-later
-- Copyright (C) 2026 BusSim
-- This Wireshark dissector is free software, distributed under the terms of the
-- GNU General Public License, version 2 or any later version (the same license as Wireshark).
--
-- bussim_seq.lua -- BusSim 転送プロトコルの Wireshark ディセクタ
--
-- フレーム形式 (fw-transfer/seqwire.h):
--   AA 55 | type 1B | 長さ u16 LE | 本体 | CRC16 2B
--   CRC16 は type から本体まで (CRC-16/CCITT, poly 0x1021, 初期値 0xFFFF)
-- EXECLOG 本体 (fw-transfer/seq_codec.c の seq_logrec 形式):
--   開始位置 u32 LE | 件数 u16 LE | 40バイト記録 × 件数
--   件数 0 は終端フレームで、開始位置の欄が総数を運ぶ。
--
-- 使い方: tshark -X lua_script:bussim_seq.lua -r capture.pcap
--         GUI では個人プラグインフォルダへ置く。

local p_bussim = Proto("bussim", "BusSim Transfer Protocol")

local frame_types = {
    [0x16] = "SEQ", [0x20] = "START", [0x21] = "STOP",
    [0x36] = "EXECLOG", [0x37] = "LOGSUM",
}
local seq_subs = {
    [1] = "BEGIN", [2] = "DATA", [3] = "RDATA", [4] = "END",
}
local ev_actions = {
    [1] = "PRESENT", [2] = "IRQ_SET", [3] = "WAIT_TIME",
    [4] = "WAIT_SERVED", [5] = "WAIT_SYNC", [6] = "BRANCH",
    [7] = "LOOP", [8] = "MARK", [9] = "END",
}

local f_sync  = ProtoField.bytes("bussim.sync", "Sync")
local f_type  = ProtoField.uint8("bussim.type", "Type", base.HEX, frame_types)
local f_len   = ProtoField.uint16("bussim.len", "Length")
local f_sub   = ProtoField.uint8("bussim.sub", "SEQ Subtype", base.HEX, seq_subs)
local f_start = ProtoField.uint32("bussim.execlog.start", "Chunk Start")
local f_count = ProtoField.uint16("bussim.execlog.count", "Record Count")
local f_ev    = ProtoField.uint32("bussim.rec.ev_id", "Event ID")
local f_seqid = ProtoField.uint8("bussim.rec.seq_id", "Sequence ID")
local f_act   = ProtoField.uint8("bussim.rec.action", "Action", base.DEC, ev_actions)
local f_res   = ProtoField.uint8("bussim.rec.result", "Result")
local f_prov  = ProtoField.uint8("bussim.rec.prov", "Provenance")
local f_sched = ProtoField.uint64("bussim.rec.scheduled", "Scheduled")
local f_exec  = ProtoField.uint64("bussim.rec.executed", "Executed")
local f_delay = ProtoField.int64("bussim.rec.delay", "Delay")
local f_src   = ProtoField.uint32("bussim.rec.src_ref", "Source Ref")
local f_flags = ProtoField.uint8("bussim.rec.flags", "Flags", base.HEX)
local f_crc   = ProtoField.uint16("bussim.crc", "CRC16", base.HEX)
local f_data  = ProtoField.bytes("bussim.data", "Payload")

p_bussim.fields = { f_sync, f_type, f_len, f_sub, f_start, f_count,
                    f_ev, f_seqid, f_act, f_res, f_prov, f_sched, f_exec,
                    f_delay, f_src, f_flags, f_crc, f_data }

local function bxor(a, b)
    -- Pure-arithmetic XOR: works on Lua 5.2 (Wireshark 4.2) and 5.3+.
    local r, p = 0, 1
    while a > 0 or b > 0 do
        local abit, bbit = a % 2, b % 2
        if abit ~= bbit then r = r + p end
        a = (a - abit) / 2
        b = (b - bbit) / 2
        p = p * 2
    end
    return r
end

local function crc16_ccitt(buf, first, last)
    local crc = 0xFFFF
    for i = first, last do
        crc = bxor(crc, buf(i, 1):uint() * 256)
        for _ = 1, 8 do
            if crc >= 0x8000 then
                crc = bxor((crc * 2) % 0x10000, 0x1021)
            else
                crc = (crc * 2) % 0x10000
            end
        end
    end
    return crc
end

function p_bussim.dissector(buf, pinfo, tree)
    local len = buf:len()
    if len < 7 then return end
    if buf(0, 1):uint() ~= 0xAA or buf(1, 1):uint() ~= 0x55 then return end

    pinfo.cols.protocol = "BUSSIM"
    local ftype = buf(2, 1):uint()
    local plen = buf(3, 2):le_uint()
    local subtree = tree:add(p_bussim, buf(), "BusSim Transfer Protocol")
    subtree:add(f_sync, buf(0, 2))
    subtree:add(f_type, buf(2, 1))
    subtree:add_le(f_len, buf(3, 2))

    local info = frame_types[ftype] or string.format("0x%02X", ftype)
    local payload = buf(5, plen)

    if ftype == 0x16 and plen >= 1 then
        local sub = payload(0, 1):uint()
        subtree:add(f_sub, payload(0, 1))
        subtree:add(f_data, payload(1, plen - 1))
        info = info .. " " .. (seq_subs[sub] or "?")
    elseif ftype == 0x36 and plen >= 6 then
        local start = payload(0, 4):le_uint()
        local count = payload(4, 2):le_uint()
        subtree:add_le(f_start, payload(0, 4))
        subtree:add_le(f_count, payload(4, 2))
        if count == 0 then
            info = string.format("EXECLOG terminator total=%d", start)
        else
            info = string.format("EXECLOG start=%d count=%d", start, count)
            local recs = subtree:add(p_bussim, payload(6, count * 40), "Records")
            for i = 0, count - 1 do
                local r = payload(6 + i * 40, 40)
                local rt = recs:add(p_bussim, r,
                    string.format("Record %d", start + i))
                rt:add_le(f_ev, r(0, 4))
                rt:add(f_seqid, r(4, 1))
                rt:add(f_act, r(5, 1))
                rt:add(f_res, r(6, 1))
                rt:add(f_prov, r(7, 1))
                rt:add_le(f_sched, r(8, 8))
                rt:add_le(f_exec, r(16, 8))
                rt:add_le(f_delay, r(24, 8))
                rt:add_le(f_src, r(32, 4))
                rt:add(f_flags, r(36, 1))
            end
        end
    else
        if plen > 0 then subtree:add(f_data, payload()) end
    end

    local crc_at = 5 + plen
    if len >= crc_at + 2 then
        local item = subtree:add(f_crc, buf(crc_at, 2))
        local ok, want = pcall(crc16_ccitt, buf, 2, crc_at - 1)
        if ok and want ~= buf(crc_at, 2):le_uint() then
            item:add_expert_info(PI_CHECKSUM, PI_WARN, "CRC16 mismatch")
            info = info .. " [CRC NG]"
        end
    end
    pinfo.cols.info = info
end

local udp_table = DissectorTable.get("udp.port")
udp_table:add(5000, p_bussim)
