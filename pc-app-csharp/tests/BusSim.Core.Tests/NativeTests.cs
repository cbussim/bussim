using System.Runtime.InteropServices;
using BusSim.Core.Native;
using Xunit;
using Xunit.Abstractions;

namespace BusSim.Core.Tests;

/// <summary>
/// ネイティブ DLL（bussim）との一致試験。
/// DLL が配置されていない環境では実行系のみ読み飛ばす
/// （VS-BUILD.md の手順で DLL を配置した環境では、
/// 本当に実行されたことをテスト結果で確認すること）。
/// </summary>
public class NativeTests
{
    private readonly ITestOutputHelper _out;
    public NativeTests(ITestOutputHelper o) => _out = o;

    private bool Available()
    {
        bool ok = BussimNative.IsAvailable;
        if (!ok) _out.WriteLine("bussim.dll が無いため実行系を読み飛ばし");
        return ok;
    }

    [Fact]
    public void StructSizesMatchAbi()
    {
        // native/bussim_native.h の構造体サイズと一致すること
        Assert.Equal(24, Marshal.SizeOf<BussimNative.BsDesc>());
        Assert.Equal(48, Marshal.SizeOf<BussimNative.BsGenCfg>());
        Assert.Equal(64, Marshal.SizeOf<BussimNative.BsMetrics>());
        Assert.Equal(176, Marshal.SizeOf<BussimNative.BsFinding>());
        Assert.Equal(64, Marshal.SizeOf<BussimNative.BsValParams>());
        Assert.Equal(40, Marshal.SizeOf<BussimNative.BsValSummary>());
    }

    [Fact]
    public void CrcMatchesManaged()
    {
        if (!Available()) return;
        var data = System.Text.Encoding.ASCII.GetBytes("123456789");
        Assert.Equal((ushort)0x29B1, BussimNative.Crc16(data));
        Assert.Equal(0xCBF43926u, BussimNative.Crc32(data));
        Assert.Equal(Wire.Crc.Crc16(data), BussimNative.Crc16(data));
        Assert.Equal(Wire.Crc.Crc32(data), BussimNative.Crc32(data));
    }

    [Fact]
    public void Generate900MatchesBaseline()
    {
        if (!Available()) return;
        var g = BussimNative.Generate(new BussimNative.BsGenCfg
        {
            NTargets = 900, RepliesPer = 3, WordsPerMsg = 7,
            SweepEvery = 8, ScanUs = 4000000, SpacingUs = 60,
            SectorPeriodUs = 62500, HealthPeriodUs = 500000,
            Seed = 20261113, Dist = 0,
        });
        Assert.Equal(6213 * 48, g.Records.Length);
        Assert.Equal(21259, g.Words.Length);
        Assert.Equal(0x409117eau, g.TableCrc32);
        Assert.Equal(0xd8bc5957u, g.DataCrc32);
    }

    [Fact]
    public void Run900MatchesBaseline()
    {
        if (!Available()) return;
        var g = BussimNative.Generate(new BussimNative.BsGenCfg
        {
            NTargets = 900, RepliesPer = 3, WordsPerMsg = 7,
            SweepEvery = 8, ScanUs = 4000000, SpacingUs = 60,
            SectorPeriodUs = 62500, HealthPeriodUs = 500000,
            Seed = 20261113, Dist = 0,
        });
        var r = BussimNative.Run(g.Records, g.Descs, g.Words);
        Assert.Equal(3037u, r.Metrics.Presents);
        Assert.Equal(3030u, r.Metrics.Ok);
        Assert.Equal(7u, r.Metrics.Late);
        Assert.Equal(264, r.Metrics.MaxDelay);
        Assert.Equal(21259ul, r.Metrics.Served);
        Assert.Equal(6213, r.Log.Length);
    }

    [Fact]
    public void Validate900MatchesBaseline()
    {
        if (!Available()) return;
        var g = BussimNative.Generate(new BussimNative.BsGenCfg
        {
            NTargets = 900, RepliesPer = 3, WordsPerMsg = 7,
            SweepEvery = 8, ScanUs = 4000000, SpacingUs = 60,
            SectorPeriodUs = 62500, HealthPeriodUs = 500000,
            Seed = 20261113, Dist = 0,
        });
        var (_, sum) = BussimNative.Validate(g.Records, g.Descs,
            (uint)g.Words.Length, BussimNative.DefaultValParams());
        Assert.Equal(0u, sum.NErrors);
        Assert.Equal(1, sum.ModelValid);
        Assert.Equal(7u, sum.ModelLateCount);
        Assert.Equal(264, sum.ModelMaxDelay);
        Assert.Equal(6u, sum.ModelMaxQueue);
    }

    [Fact]
    public void SsrBindingsHaveTwoUnconfirmedWarnings()
    {
        if (!Available()) return;
        var (_, sum) = BussimNative.CheckSsrBindings();
        Assert.Equal(0u, sum.NErrors);
        Assert.Equal(2u, sum.NWarnings);
    }
}
