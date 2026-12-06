using System.Buffers.Binary;
using BusSim.Core.Model;
using BusSim.Core.Wire;
using Xunit;

namespace BusSim.Core.Tests;

/// <summary>
/// C 実装とのバイト単位一致試験。黄金データは
/// tests/golden/README.md の手順で C 側から生成したもの。
/// </summary>
public class WireTests
{
    private static string Golden(string name) =>
        File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "golden", name)).Trim();

    [Fact]
    public void CrcCheckValues()
    {
        var data = System.Text.Encoding.ASCII.GetBytes("123456789");
        Assert.Equal((ushort)0x29B1, Crc.Crc16(data));
        Assert.Equal(0xCBF43926u, Crc.Crc32(data));
    }

    [Fact]
    public void EventRecordMatchesC()
    {
        var rec = new EventRecord
        {
            EvId = 0x11223344, SeqId = 0xAB, TimeKind = TimeKind.Rel,
            Action = EvAction.Present, Cond = EvCond.ServedGe,
            Time = 0x0102030405060708, Region = 0x3344, Prov = (Prov)2,
            Offset = 0x11223344, Length = 7, Target = 0x55667788,
            Aux = 0x99AABBCC, SrcRef = 0x0BADF00D,
            CondVal = 0xFEDCBA9876543210,
        };
        Assert.Equal(Golden("event-record.hex"),
                     Convert.ToHexString(rec.Pack()));
    }

    [Fact]
    public void ExecLogRecordMatchesC()
    {
        var bytes = Convert.FromHexString(Golden("execlog-record.hex"));
        var lg = ExecLogRecord.Unpack(bytes);
        Assert.Equal(0x11223344u, lg.EvId);
        Assert.Equal((byte)0xAB, lg.SeqId);
        Assert.Equal(0x0102030405060708ul, lg.Scheduled);
        Assert.Equal(0x1112131415161718ul, lg.Executed);
        Assert.Equal(-123456789L, lg.Delay);
        Assert.Equal(0x0BADF00Du, lg.SrcRef);
    }

    /// <summary>
    /// C 側 pc_send のフレーム列を解析してモデルへ戻し、
    /// BuildTransfer の再構築がバイト単位で一致すること。
    /// </summary>
    [Fact]
    public void TransferRoundTripMatchesC()
    {
        byte[] original = File.ReadAllBytes(Path.Combine(
            AppContext.BaseDirectory, "golden", "frames-250-c.bin"));
        var p = new ProjectFile();
        var records = new List<EventRecord>();
        int pos = 0;
        while (pos < original.Length)
        {
            Assert.True(FrameCodec.TryParse(original.AsSpan(pos),
                out byte type, out var payload, out int consumed));
            pos += consumed;
            if (type == FrameCodec.TypeSeq && payload.Length > 0)
            {
                switch (payload[0])
                {
                    case FrameCodec.SubBegin:
                        ParseBegin(payload, p);
                        break;
                    case FrameCodec.SubData:
                    {
                        int cnt = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(5));
                        for (int i = 0; i < cnt; i++)
                            records.Add(EventRecord.Unpack(
                                payload.Slice(7 + i * EventRecord.Size,
                                              EventRecord.Size)));
                        break;
                    }
                    case FrameCodec.SubRData:
                    {
                        ushort rid = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(1));
                        int cnt = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(7));
                        var region = p.Regions.First(r => r.RegionId == rid);
                        for (int i = 0; i < cnt; i++)
                            region.Words.Add(BinaryPrimitives
                                .ReadUInt16LittleEndian(payload.Slice(9 + i * 2)));
                        break;
                    }
                }
            }
        }
        // 記述子の区画どおりにイベントを割り当てる
        int idx = 0;
        foreach (var s in p.Sequences)
        {
            int n = s.Events.Count; // ParseBegin で件数だけ入れてある
            s.Events.Clear();
            for (int i = 0; i < n; i++)
            {
                var r = records[idx++];
                s.Events.Add(new EventModel
                {
                    EvId = r.EvId, TimeKind = r.TimeKind, Action = r.Action,
                    Cond = r.Cond, Time = r.Time, Region = r.Region,
                    Prov = r.Prov, Offset = r.Offset, Length = r.Length,
                    Target = r.Target, Aux = r.Aux, SrcRef = r.SrcRef,
                    CondVal = r.CondVal,
                });
            }
        }
        var frames = SequenceFrames.BuildTransfer(p, out _, out _);
        byte[] rebuilt = frames.SelectMany(f => f).ToArray();
        Assert.Equal(original, rebuilt);
    }

    private static void ParseBegin(ReadOnlySpan<byte> payload, ProjectFile p)
    {
        int o = 1;
        o += 4 + 4; // total events / words
        int nSeq = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(o)); o += 2;
        int nReg = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(o)); o += 2;
        o += 4 + 4; // CRCs
        var counts = new List<int>();
        for (int i = 0; i < nSeq; i++)
        {
            var s = new SequenceModel
            {
                SeqId = payload[o],
                ArbPrio = payload[o + 1],
                BudgetMaxEvents = BinaryPrimitives.ReadUInt64LittleEndian(payload.Slice(o + 6)),
                ProgressWindow = BinaryPrimitives.ReadUInt32LittleEndian(payload.Slice(o + 14)),
            };
            counts.Add((int)BinaryPrimitives.ReadUInt32LittleEndian(payload.Slice(o + 2)));
            p.Sequences.Add(s);
            o += 18;
        }
        for (int i = 0; i < nSeq; i++)
            for (int k = 0; k < counts[i]; k++)
                p.Sequences[i].Events.Add(new EventModel()); // 件数の仮置き
        for (int i = 0; i < nReg; i++)
        {
            p.Regions.Add(new RegionModel
            {
                RegionId = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(o)),
                Generation = BinaryPrimitives.ReadUInt32LittleEndian(payload.Slice(o + 6)),
            });
            o += 10;
        }
    }
}
