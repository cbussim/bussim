using System.Buffers.Binary;

namespace BusSim.Core.Wire;

/// <summary>
/// 実行記録の集計（148バイト、種別 0x37）。EXECLOG の終端直後に
/// 装置が1フレーム送る。詳細記録に残らなかった分も含む全件の
/// 集計であり、能力判定の証跡はこちらを正とする。配置は
/// C 側 seqwire.h の SEQ_LOGSUM_SIZE の注記と一致させる。
/// 旧版ファームは送らないため、受信できなくても異常ではない。
/// </summary>
public struct LogSummary
{
    public const int Size = 148;

    public uint Total;
    public uint AbnormalTotal;
    public long MaxDelay;
    public ulong MaxDelayTime;
    public ulong FirstAbnormalTime;
    public ulong LastAbnormalTime;
    public uint MaxDelayEvId;
    public uint AbnormalDetailRecorded;
    public uint AbnormalDetailInPeak;
    public uint AbnormalDetailDropped;
    public uint PeakDetailRecorded;
    public uint[] PerResult;          // RES_* 別（10）
    public uint[] AbnormalPerResult;  // RES_* 別・異常分（10）
    public bool DetailOverflow;
    public bool Tier3Mode;

    /// <summary>異常の詳細が欠落している＝証跡不足で判定不能。</summary>
    public bool EvidenceInsufficient => AbnormalDetailDropped > 0;

    public static LogSummary Unpack(ReadOnlySpan<byte> b)
    {
        if (b.Length < Size) throw new ArgumentException("short summary");
        var s = new LogSummary
        {
            Total = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(0)),
            AbnormalTotal =
                BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(4)),
            MaxDelay = BinaryPrimitives.ReadInt64LittleEndian(b.Slice(8)),
            MaxDelayTime =
                BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(16)),
            FirstAbnormalTime =
                BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(24)),
            LastAbnormalTime =
                BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(32)),
            MaxDelayEvId =
                BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(40)),
            AbnormalDetailRecorded =
                BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(44)),
            AbnormalDetailInPeak =
                BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(48)),
            AbnormalDetailDropped =
                BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(52)),
            PeakDetailRecorded =
                BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(56)),
            PerResult = new uint[10],
            AbnormalPerResult = new uint[10],
        };
        for (int i = 0; i < 10; i++)
        {
            s.PerResult[i] = BinaryPrimitives.ReadUInt32LittleEndian(
                b.Slice(60 + i * 4));
            s.AbnormalPerResult[i] =
                BinaryPrimitives.ReadUInt32LittleEndian(
                    b.Slice(100 + i * 4));
        }
        s.DetailOverflow = (b[140] & 1) != 0;
        s.Tier3Mode = (b[140] & 2) != 0;
        return s;
    }
}
