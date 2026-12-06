using System.Buffers.Binary;

namespace BusSim.Core.Wire;

/// <summary>
/// v0.5 フレーム形式（seqwire.h と同一）：
/// AA 55 | 種別(1) | 長さ(2, LE) | ペイロード | CRC16(2, LE)。
/// CRC16 の対象は種別からペイロード末尾まで。
/// </summary>
public static class FrameCodec
{
    public const int MaxPayload = 4096;
    public const int Overhead = 7;

    public const byte TypeSeq = 0x16;
    public const byte TypeStart = 0x20;
    public const byte TypeStop = 0x21;
    public const byte TypeExecLog = 0x36;
    public const byte TypeLogSummary = 0x37;

    public const byte SubBegin = 0x01;
    public const byte SubData = 0x02;
    public const byte SubRData = 0x03;
    public const byte SubEnd = 0x04;

    public static byte[] Build(byte type, ReadOnlySpan<byte> payload)
    {
        if (payload.Length > MaxPayload)
            throw new ArgumentOutOfRangeException(nameof(payload));
        var f = new byte[Overhead + payload.Length];
        f[0] = 0xAA;
        f[1] = 0x55;
        f[2] = type;
        BinaryPrimitives.WriteUInt16LittleEndian(f.AsSpan(3), (ushort)payload.Length);
        payload.CopyTo(f.AsSpan(5));
        ushort crc = Crc.Crc16(f.AsSpan(2, 3 + payload.Length));
        BinaryPrimitives.WriteUInt16LittleEndian(
            f.AsSpan(5 + payload.Length), crc);
        return f;
    }

    /// <summary>先頭の1フレームを検証して取り出す。</summary>
    public static bool TryParse(ReadOnlySpan<byte> buf, out byte type,
                                out ReadOnlySpan<byte> payload,
                                out int consumed)
    {
        type = 0;
        payload = default;
        consumed = 0;
        if (buf.Length < Overhead) return false;
        if (buf[0] != 0xAA || buf[1] != 0x55) return false;
        int plen = BinaryPrimitives.ReadUInt16LittleEndian(buf.Slice(3));
        if (plen > MaxPayload || buf.Length < Overhead + plen) return false;
        ushort expect = Crc.Crc16(buf.Slice(2, 3 + plen));
        ushort actual = BinaryPrimitives.ReadUInt16LittleEndian(
            buf.Slice(5 + plen));
        if (expect != actual) return false;
        type = buf[2];
        payload = buf.Slice(5, plen);
        consumed = Overhead + plen;
        return true;
    }
}
