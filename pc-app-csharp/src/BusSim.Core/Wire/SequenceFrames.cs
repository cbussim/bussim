using System.Buffers.Binary;
using BusSim.Core.Model;

namespace BusSim.Core.Wire;

/// <summary>
/// プロジェクトから v0.5 転送列（SEQ BEGIN/DATA/RDATA/END ＋
/// START）を構築する。C 側 seq_sender と同じ意味論だが、
/// シーケンス数・領域数は一般化してある（C 送信側の
/// 3件・1領域前提を引き継がない。受信側 table_builder は
/// もともと一般形を受ける）。
/// 表 CRC32 は全イベントのワイヤ記録列、データ CRC32 は
/// 全領域の語バイト列（領域の並び順）に対するもの。
/// </summary>
public static class SequenceFrames
{
    // 1フレームはイーサネットの1フレーム（MTU 1500）に収める。
    // 装置側（FreeRTOS+TCP）は IP フラグメントを再構成しないため、
    // 上限を超えたフレームは丸ごと届かない（2026-12-08 実機で確認:
    // 33件以上のシーケンスが無言でタイムアウトした）。
    // DATA: フレーム全長 = 14 + 48*N <= 1472 → N <= 30。
    // RDATA: フレーム全長 = 16 + 2*N <= 1472 → N <= 728（余裕を見て 725）。
    // 件数そのものの上限は装置側の表容量（6400件）であり、本分割は
    // それとは独立に、任意の件数を複数フレームで送るためのもの。
    public const int DataMaxRecs = 30;
    public const int RDataMaxWords = 725;

    public static List<byte[]> BuildTransfer(ProjectFile p,
        out uint tableCrc, out uint dataCrc)
    {
        var frames = new List<byte[]>();

        // ---- CRC の事前計算 ----
        tableCrc = 0;
        foreach (var s in p.Sequences)
            foreach (var e in s.Events)
                tableCrc = Crc.Crc32Update(tableCrc, e.ToRecord(s.SeqId).Pack());
        dataCrc = 0;
        var wb = new byte[1024];
        foreach (var r in p.Regions)
        {
            int done = 0;
            while (done < r.Words.Count)
            {
                int chunk = Math.Min(512, r.Words.Count - done);
                for (int i = 0; i < chunk; i++)
                    BinaryPrimitives.WriteUInt16LittleEndian(
                        wb.AsSpan(i * 2), r.Words[done + i]);
                dataCrc = Crc.Crc32Update(dataCrc, wb.AsSpan(0, chunk * 2));
                done += chunk;
            }
        }

        uint totalEvents = (uint)p.Sequences.Sum(s => s.Events.Count);
        uint totalWords = (uint)p.Regions.Sum(r => r.Words.Count);

        // ---- BEGIN ----
        using (var ms = new MemoryStream())
        {
            var w = new BinaryWriter(ms);
            w.Write(FrameCodec.SubBegin);
            w.Write(totalEvents);
            w.Write(totalWords);
            w.Write((ushort)p.Sequences.Count);
            w.Write((ushort)p.Regions.Count);
            w.Write(tableCrc);
            w.Write(dataCrc);
            foreach (var s in p.Sequences)
            {
                w.Write(s.SeqId);
                w.Write(s.ArbPrio);
                w.Write((uint)s.Events.Count);
                w.Write(s.BudgetMaxEvents);
                w.Write(s.ProgressWindow);
            }
            foreach (var r in p.Regions)
            {
                w.Write(r.RegionId);
                w.Write((uint)r.Words.Count);
                w.Write(r.Generation);
            }
            w.Flush();
            frames.Add(FrameCodec.Build(FrameCodec.TypeSeq, ms.ToArray()));
        }

        // ---- DATA（全シーケンスのイベントを順に） ----
        var all = new List<(byte SeqId, EventModel E)>();
        foreach (var s in p.Sequences)
            foreach (var e in s.Events)
                all.Add((s.SeqId, e));
        for (int idx = 0; idx < all.Count;)
        {
            int cnt = Math.Min(DataMaxRecs, all.Count - idx);
            using var ms = new MemoryStream();
            var w = new BinaryWriter(ms);
            w.Write(FrameCodec.SubData);
            w.Write((uint)idx);
            w.Write((ushort)cnt);
            for (int i = 0; i < cnt; i++)
                w.Write(all[idx + i].E.ToRecord(all[idx + i].SeqId).Pack());
            w.Flush();
            frames.Add(FrameCodec.Build(FrameCodec.TypeSeq, ms.ToArray()));
            idx += cnt;
        }

        // ---- RDATA（領域ごと） ----
        foreach (var r in p.Regions)
        {
            for (int off = 0; off < r.Words.Count;)
            {
                int cnt = Math.Min(RDataMaxWords, r.Words.Count - off);
                using var ms = new MemoryStream();
                var w = new BinaryWriter(ms);
                w.Write(FrameCodec.SubRData);
                w.Write(r.RegionId);
                w.Write((uint)off);
                w.Write((ushort)cnt);
                for (int i = 0; i < cnt; i++) w.Write(r.Words[off + i]);
                w.Flush();
                frames.Add(FrameCodec.Build(FrameCodec.TypeSeq, ms.ToArray()));
                off += cnt;
            }
        }

        // ---- END ----
        using (var ms = new MemoryStream())
        {
            var w = new BinaryWriter(ms);
            w.Write(FrameCodec.SubEnd);
            w.Write(totalEvents);
            w.Write(totalWords);
            w.Flush();
            frames.Add(FrameCodec.Build(FrameCodec.TypeSeq, ms.ToArray()));
        }

        // ---- START（確定 CRC の提示。8バイト＝簡易モード） ----
        var start = new byte[8];
        BinaryPrimitives.WriteUInt32LittleEndian(start.AsSpan(0), tableCrc);
        BinaryPrimitives.WriteUInt32LittleEndian(start.AsSpan(4), dataCrc);
        frames.Add(FrameCodec.Build(FrameCodec.TypeStart, start));

        return frames;
    }
}
