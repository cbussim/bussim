#!/usr/bin/env python3
"""pcap から BusSim への投入フレーム列を取り出す変換器。

ベンチPCなどで記録した pcap (Wireshark / pktmon) を読み、装置宛
(既定 192.168.1.200, UDP 5000) の UDP ペイロードを記録順に連結して、
PCスタブ (stub_check_send) が読めるフレーム列ファイルにする。
装置からの返り (EXECLOG 方向) と無関係なパケットは取り除く。

使い方:
  pcap_to_frames.py <in.pcap> <out.bin> [--dst-ip IP] [--dst-port N]

要 Scapy (pip install scapy)。読み取りだけなので送信権限は要らない。
"""
import argparse
import sys

from scapy.all import IP, UDP, Raw, rdpcap


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("pcap")
    ap.add_argument("out")
    ap.add_argument("--dst-ip", default="192.168.1.200")
    ap.add_argument("--dst-port", type=int, default=5000)
    args = ap.parse_args()

    pkts = rdpcap(args.pcap)
    taken = 0
    skipped = 0
    out = bytearray()
    for p in pkts:
        if IP in p and UDP in p and Raw in p:
            ip, udp = p[IP], p[UDP]
            if ip.dst == args.dst_ip and udp.dport == args.dst_port:
                out += bytes(p[Raw].load)
                taken += 1
                continue
        skipped += 1

    with open(args.out, "wb") as f:
        f.write(out)
    print(f"packets: total={len(pkts)} taken={taken} skipped={skipped}")
    print(f"wrote {len(out)} bytes to {args.out}")
    if taken == 0:
        print("no device-bound packets found", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
