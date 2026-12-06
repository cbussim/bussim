using System.Buffers.Binary;

namespace BusSim.Core.Wire;

// 列挙値は fw-engine/engine.h と同一に保つ。
public enum TimeKind : byte { Abs = 0, Rel = 1, None = 2 }

public enum EvAction : byte
{
    Present = 1, IrqSet = 2, WaitTime = 3, WaitServed = 4,
    WaitSync = 5, Branch = 6, Loop = 7, Mark = 8, End = 9,
}

public enum EvCond : byte { Always = 0, ServedGe = 1, TimeGe = 2 }

public enum Prov : byte
{
    Measured = 0, Configured = 1, Estimated = 2, Generated = 3,
}

/// <summary>
/// 共通イベントのワイヤ記録（48バイト、wire-record-spec と同一）。
/// Generation はワイヤに無い（領域単位で BEGIN が宣言する）ため
/// ここには含めない。モデル側（EventModel）が保持する。
/// </summary>
public struct EventRecord
{
    public const int Size = 48;

    public uint EvId;
    public byte SeqId;
    public TimeKind TimeKind;
    public EvAction Action;
    public EvCond Cond;
    public ulong Time;
    public ushort Region;
    public Prov Prov;
    public uint Offset;
    public uint Length;
    public uint Target;
    public uint Aux;
    public uint SrcRef;
    public ulong CondVal;

    public byte[] Pack()
    {
        var b = new byte[Size];
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(0), EvId);
        b[4] = SeqId;
        b[5] = (byte)TimeKind;
        b[6] = (byte)Action;
        b[7] = (byte)Cond;
        BinaryPrimitives.WriteUInt64LittleEndian(b.AsSpan(8), Time);
        BinaryPrimitives.WriteUInt16LittleEndian(b.AsSpan(16), Region);
        b[18] = (byte)Prov;
        b[19] = 0; // 予約
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(20), Offset);
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(24), Length);
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(28), Target);
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(32), Aux);
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(36), SrcRef);
        BinaryPrimitives.WriteUInt64LittleEndian(b.AsSpan(40), CondVal);
        return b;
    }

    public static EventRecord Unpack(ReadOnlySpan<byte> b)
    {
        if (b.Length < Size) throw new ArgumentException("short record");
        return new EventRecord
        {
            EvId = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(0)),
            SeqId = b[4],
            TimeKind = (TimeKind)b[5],
            Action = (EvAction)b[6],
            Cond = (EvCond)b[7],
            Time = BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(8)),
            Region = BinaryPrimitives.ReadUInt16LittleEndian(b.Slice(16)),
            Prov = (Prov)b[18],
            Offset = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(20)),
            Length = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(24)),
            Target = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(28)),
            Aux = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(32)),
            SrcRef = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(36)),
            CondVal = BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(40)),
        };
    }
}

/// <summary>実行記録（40バイト）。EXECLOG の復号に使う。</summary>
public struct ExecLogRecord
{
    public const int Size = 40;

    public uint EvId;
    public byte SeqId;
    public byte Action;
    public byte Result;
    public byte Prov;
    public ulong Scheduled;
    public ulong Executed;
    public long Delay;
    public uint SrcRef;
    /// <summary>記録フラグ（オフセット36。bit0 = 小セクタ窓内）。
    /// 旧版ファームは 0 を送る。</summary>
    public byte Flags;

    public const byte FlagPeakWindow = 1 << 0;

    public static ExecLogRecord Unpack(ReadOnlySpan<byte> b)
    {
        if (b.Length < Size) throw new ArgumentException("short record");
        return new ExecLogRecord
        {
            EvId = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(0)),
            SeqId = b[4],
            Action = b[5],
            Result = b[6],
            Prov = b[7],
            Scheduled = BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(8)),
            Executed = BinaryPrimitives.ReadUInt64LittleEndian(b.Slice(16)),
            Delay = BinaryPrimitives.ReadInt64LittleEndian(b.Slice(24)),
            SrcRef = BinaryPrimitives.ReadUInt32LittleEndian(b.Slice(32)),
            Flags = b[36],
        };
    }
}
