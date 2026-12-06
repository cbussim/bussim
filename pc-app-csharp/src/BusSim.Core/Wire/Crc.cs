namespace BusSim.Core.Wire;

/// <summary>
/// CRC-16/CCITT（多項式 0x1021、初期値 0xFFFF）と
/// CRC-32/IEEE（zlib と同一の外部表現）。
/// C 側 seq_codec と同一の結果になること
/// （検証値："123456789" → CRC16 0x29B1、CRC32 0xCBF43926）。
/// </summary>
public static class Crc
{
    public static ushort Crc16(ReadOnlySpan<byte> data)
    {
        ushort crc = 0xFFFF;
        foreach (byte b in data)
        {
            crc ^= (ushort)(b << 8);
            for (int i = 0; i < 8; i++)
                crc = (crc & 0x8000) != 0
                    ? (ushort)((crc << 1) ^ 0x1021)
                    : (ushort)(crc << 1);
        }
        return crc;
    }

    private static readonly uint[] Table32 = BuildTable32();

    private static uint[] BuildTable32()
    {
        var t = new uint[256];
        for (uint i = 0; i < 256; i++)
        {
            uint c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }

    /// <summary>外部表現の CRC 値を引き継いで更新する（初期値 0）。</summary>
    public static uint Crc32Update(uint crc, ReadOnlySpan<byte> data)
    {
        uint c = ~crc;
        foreach (byte b in data)
            c = Table32[(c ^ b) & 0xFF] ^ (c >> 8);
        return ~c;
    }

    public static uint Crc32(ReadOnlySpan<byte> data) => Crc32Update(0, data);
}
