#!/usr/bin/env python3
"""フレーム列ファイルから試験用 pcap を作る (VM上の自己確認用)。

実キャプチャの代わりに、生成済みのフレーム列を Ethernet/IP/UDP の
形に包んで pcap にする。装置からの返りの向きのパケットと、無関係な
ポート宛のパケットも混ぜ、pcap_to_frames.py の振り分けを確認できる
ようにする。実ベンチでは使わない (実キャプチャが正)。

フレーム形式 (seqwire.h): AA 55, type 1B, 長さ u16 LE, 本体, CRC16 2B。
1フレーム = 長さ + 7 バイト。

使い方: frames_to_pcap.py [--reverse] <in.bin> <out.pcap>
  --reverse: 装置→PC の向きにする (EXECLOG の保存ファイルを包む場合)
"""
import struct
import sys

from scapy.all import IP, UDP, Ether, Raw, wrpcap

PC_IP, DEV_IP = "192.168.1.100", "192.168.1.200"
PC_PORT, DEV_PORT = 40000, 5000


def split_frames(buf: bytes) -> list[bytes]:
    frames = []
    off = 0
    while off < len(buf):
        if buf[off] != 0xAA or buf[off + 1] != 0x55:
            raise ValueError(f"sync lost at {off}")
        (plen,) = struct.unpack_from("<H", buf, off + 3)
        total = plen + 7
        frames.append(buf[off:off + total])
        off += total
    return frames


def main() -> int:
    argv = sys.argv[1:]
    reverse = "--reverse" in argv
    argv = [a for a in argv if a != "--reverse"]
    src, dst = argv[0], argv[1]
    frames = split_frames(open(src, "rb").read())
    s_ip, d_ip = (DEV_IP, PC_IP) if reverse else (PC_IP, DEV_IP)
    s_port, d_port = (DEV_PORT, PC_PORT) if reverse else (PC_PORT, DEV_PORT)
    pkts = []
    for i, fr in enumerate(frames):
        pkts.append(Ether() / IP(src=s_ip, dst=d_ip) /
                    UDP(sport=s_port, dport=d_port) / Raw(fr))
        if i == 0 and not reverse:
            # 装置からの返りの向き (取り除かれる側) と無関係な宛先
            pkts.append(Ether() / IP(src=DEV_IP, dst=PC_IP) /
                        UDP(sport=DEV_PORT, dport=PC_PORT) / Raw(b"\xaa\x55\x99"))
            pkts.append(Ether() / IP(src=PC_IP, dst=DEV_IP) /
                        UDP(sport=PC_PORT, dport=9999) / Raw(b"noise"))
    wrpcap(dst, pkts)
    print(f"{len(frames)} frames -> {len(pkts)} packets in {dst}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
