#!/usr/bin/env python3
"""Mode S メッセージのデコード確認ツール (pyModeS を利用)。

テストデータの作成と検証の層で使う。実データや公開資料に基づく
Mode S メッセージ (16進文字列) を読み、pyModeS でデコードして
要点を表示する。BusSim のバス上のワード列は内部形式であり、
このツールはその中身になるメッセージそのものの確認を担う。

使い方:
  modes_decode.py [--uplink] [file]     1行1メッセージの16進を読む
                                        (file 省略時は標準入力)
  modes_decode.py --json [--uplink] [file]
                                        デコード結果を JSON Lines で出す
  modes_decode.py --selftest            公開資料の例題で自己確認する

要 pyModeS (requirements.txt)。終了コード: 0 = 全行デコードできた、
1 = デコードできない行があった、2 = 使い方の誤り。
"""
import json
import sys

try:
    from pyModeS import decode
except ImportError:
    sys.stderr.write("pyModeS が入っていません: "
                     "pip install -r requirements.txt\n")
    sys.exit(2)


def summarize(r: dict) -> str:
    crc = "OK" if r.get("crc_valid") else "NG"
    if "df" in r:
        parts = [f"DF{r['df']}", f"icao={r.get('icao')}"]
        if "typecode" in r:
            parts.append(f"typecode={r['typecode']}")
        if r.get("callsign"):
            parts.append(f"callsign={r['callsign']}")
        if "altitude" in r:
            parts.append(f"alt={r['altitude']}")
    else:
        parts = [f"UF{r['uf']}", f"icao={r.get('icao')}"]
        if "interrogator_code" in r:
            parts.append(f"interrogator={r['interrogator_code']}")
        if "probability_of_reply" in r:
            parts.append(f"pr={r['probability_of_reply']}")
    parts.append(f"crc={crc}")
    return " ".join(parts)


def run(lines, uplink: bool, as_json: bool) -> int:
    errors = 0
    for raw in lines:
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        msg = "".join(line.split())
        try:
            r = decode(msg, uplink=uplink)
        except Exception as e:  # 長さ不正などは行単位で報告して続ける
            sys.stderr.write(f"ERROR: {line}: {type(e).__name__}: {e}\n")
            errors += 1
            continue
        if as_json:
            print(json.dumps(r, ensure_ascii=False, default=str))
        else:
            print(summarize(r))
    return 1 if errors else 0


def selftest() -> int:
    ok = True

    def check(name, cond):
        nonlocal ok
        print(f"{'PASS' if cond else 'FAIL'}: {name}")
        ok = ok and cond

    # 公開資料 The 1090 Megahertz Riddle (Junzi Sun) の例題メッセージ
    r = decode("8D4840D6202CC371C32CE0576098")
    check("DF17 example df=17", r.get("df") == 17)
    check("DF17 example icao=4840D6", r.get("icao") == "4840D6")
    check("DF17 example callsign=KLM1023", r.get("callsign") == "KLM1023")
    check("DF17 example crc valid", r.get("crc_valid") is True)

    # 質問信号 (UF) の経路: 先頭5ビットが 01011 (UF11) の112ビット
    u = decode("5800000000000000000000000000", uplink=True)
    check("UF example uf=11", u.get("uf") == 11)
    check("UF example has interrogator_code", "interrogator_code" in u)

    print("selftest:", "ALL PASS" if ok else "FAILURES")
    return 0 if ok else 1


def main() -> int:
    args = sys.argv[1:]
    if "--selftest" in args:
        return selftest()
    uplink = "--uplink" in args
    as_json = "--json" in args
    files = [a for a in args if not a.startswith("--")]
    if len(files) > 1:
        sys.stderr.write(__doc__)
        return 2
    if files:
        with open(files[0], encoding="utf-8") as f:
            return run(f, uplink, as_json)
    return run(sys.stdin, uplink, as_json)


if __name__ == "__main__":
    sys.exit(main())
