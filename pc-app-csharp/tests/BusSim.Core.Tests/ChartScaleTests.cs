using BusSim.Core;
using Xunit;

namespace BusSim.Core.Tests;

public class ChartScaleTests
{
    [Fact]
    public void RoundTrip_TimeXTime()
    {
        // 変換の往復が一致すること（表示の正しさの基礎）
        double origin = 500, scale = 2.5;
        foreach (ulong t in new ulong[] { 500, 1000, 12345, 900000 })
        {
            double x = ChartScale.XFromTime(t, origin, scale);
            Assert.Equal(t, ChartScale.TimeFromX(x, origin, scale));
        }
    }

    [Fact]
    public void TimeFromX_ClampsNegativeToZero()
        => Assert.Equal(0UL, ChartScale.TimeFromX(-10, 0, 1.0));

    [Fact]
    public void NiceStep_PicksOneTwoFive()
    {
        // 1 px = 10 µs、目標 80 px → 間隔は 1000 µs
        Assert.Equal(1000.0, ChartScale.NiceStepUs(10, 80));
        // 1 px = 0.3 µs、目標 80 px → 間隔は 50 µs
        Assert.Equal(50.0, ChartScale.NiceStepUs(0.3, 80));
    }
}

public class ChartTickLabelTests
{
    [Fact]
    public void Decimals_FollowStep()
    {
        Assert.Equal(0, ChartTickLabel.Decimals(1000));
        Assert.Equal(0, ChartTickLabel.Decimals(1));
        Assert.Equal(1, ChartTickLabel.Decimals(0.5));
        Assert.Equal(1, ChartTickLabel.Decimals(0.1));
        Assert.Equal(2, ChartTickLabel.Decimals(0.05));
    }

    [Fact]
    public void Labels_DistinctBelowOneMicrosecond()
    {
        // C-3 の不具合（800、800、800 の重複）の回帰防止
        double step = ChartScale.NiceStepUs(0.001, 80);
        Assert.Equal(0.1, step);
        var a = ChartTickLabel.Format(799.9, step);
        var b = ChartTickLabel.Format(800.0, step);
        var c = ChartTickLabel.Format(800.1, step);
        Assert.Equal("799.9", a);
        Assert.Equal("800.0", b);
        Assert.Equal("800.1", c);
    }

    [Fact]
    public void Labels_IntegerAtCoarseSteps()
    {
        Assert.Equal("1,000", ChartTickLabel.Format(1000, 200));
        Assert.Equal("800", ChartTickLabel.Format(800, 1));
    }

    [Fact]
    public void ZoomFloor_StepStaysAtTenthMicro()
    {
        // 最大倍率（0.001 µs/px）でも目盛りは 0.1 µs まで
        Assert.Equal(0.1, ChartScale.NiceStepUs(
            ChartScale.ClampUsPerPixel(0.0001), 80));
    }
}
