#!/usr/bin/env python3
"""UDP 異常注入リレー（段階5の実機試験準備）

PC と装置の間に入り、PC→装置方向のデータグラムに対して
欠落（--drop N）・重複（--dup N）・順序入替（--swap N）を
注入する。N は PC→装置方向のデータグラム通し番号（1始まり）。
装置→PC 方向は素通しする。

--family inet を選べば実 UDP で使える（ベンチ LAN 用）。
このサンドボックスでは UDP 送信が禁止されているため、
ホスト検証は --family unix（AF_UNIX データグラム、
udp_io の代替と同じパス規則）で行う。
"""
import argparse
import os
import select
import socket
import sys


def addr(family, host, port):
    if family == 'unix':
        return '/tmp/muse-udpio-%d.sock' % port
    return (host, port)


def bind(family, host, port):
    if family == 'unix':
        path = addr(family, host, port)
        try:
            os.unlink(path)
        except OSError:
            pass
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        s.bind(path)
        return s
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((host, port))
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--family', choices=['unix', 'inet'], default='unix')
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--listen', type=int, required=True)
    ap.add_argument('--target', type=int, required=True)
    ap.add_argument('--drop', type=int, default=0)
    ap.add_argument('--dup', type=int, default=0)
    ap.add_argument('--swap', type=int, default=0)
    ap.add_argument('--drop-back', type=int, default=0,
                    help='drop the Nth device->pc datagram (EXECLOG loss)')
    ap.add_argument('--seconds', type=int, default=30)
    a = ap.parse_args()

    pc_side = bind(a.family, a.host, a.listen)     # PC と話す口
    dev_side = bind(a.family, a.host, a.listen + 500)  # 装置と話す口
    dev_addr = addr(a.family, a.host, a.target)
    pc_peer = None
    count = 0
    back_count = 0
    held = None            # swap 用に保持したデータグラム

    import time
    deadline = time.time() + a.seconds
    while time.time() < deadline:
        r, _, _ = select.select([pc_side, dev_side], [], [], 0.5)
        for s in r:
            data, src = s.recvfrom(65536)
            if s is pc_side:
                pc_peer = src
                count += 1
                if count == a.drop:
                    print('relay: DROP pc->dev #%d (%d bytes)'
                          % (count, len(data)), flush=True)
                    continue
                if held is not None:
                    dev_side.sendto(data, dev_addr)   # 後着を先に送る
                    dev_side.sendto(held, dev_addr)
                    held = None
                    continue
                if count == a.swap:
                    held = data
                    print('relay: SWAP pc->dev #%d/#%d'
                          % (count, count + 1), flush=True)
                    continue
                dev_side.sendto(data, dev_addr)
                if count == a.dup:
                    dev_side.sendto(data, dev_addr)
                    print('relay: DUP pc->dev #%d' % count, flush=True)
            else:
                back_count += 1
                if back_count == a.drop_back:
                    print('relay: DROP dev->pc #%d (%d bytes)'
                          % (back_count, len(data)), flush=True)
                    continue
                if pc_peer is not None:
                    pc_side.sendto(data, pc_peer)
    print('relay: done (pc->dev forwarded count=%d)' % count)
    return 0


if __name__ == '__main__':
    sys.exit(main())
