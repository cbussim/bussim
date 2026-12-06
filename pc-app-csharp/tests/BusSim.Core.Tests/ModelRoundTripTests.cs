using BusSim.Core.Model;
using BusSim.Core.Native;
using BusSim.Core.Wire;
using Xunit;

namespace BusSim.Core.Tests;

/// <summary>
/// 記録列とプロジェクトモデルの往復一致（生成器 GUI 連携の土台）。
/// DLL 不要の往復と、DLL がある場合の生成→モデル化→再記録化を固定する。
/// </summary>
public class ModelRoundTripTests
{
    private static ProjectFile SampleProject()
    {
        var p = new ProjectFile { Name = "roundtrip" };
        var s1 = new SequenceModel
        {
            SeqId = 1, ArbPrio = 2, BudgetMaxEvents = 5000,
            ProgressWindow = 2048,
        };
        s1.Events.Add(new EventModel
        {
            EvId = 1, TimeKind = TimeKind.Abs, Action = EvAction.Present,
            Cond = EvCond.Always, Time = 1000, Region = 0,
            Prov = Prov.Generated, Offset = 0, Length = 7,
            Target = 11, Aux = 22, SrcRef = 33, CondVal = 0,
        });
        s1.Events.Add(new EventModel
        {
            EvId = 2, TimeKind = TimeKind.None,
            Action = EvAction.WaitServed, Cond = EvCond.ServedGe,
            Time = 0, Region = 0, Prov = Prov.Generated,
            CondVal = 7,
        });
        s1.Events.Add(new EventModel
        {
            EvId = 3, TimeKind = TimeKind.Rel, Action = EvAction.Mark,
            Cond = EvCond.TimeGe, Time = 500, SrcRef = 99,
        });
        p.Sequences.Add(s1);
        var s2 = new SequenceModel { SeqId = 2, ArbPrio = 0 };
        s2.Events.Add(new EventModel
        {
            EvId = 1, TimeKind = TimeKind.Abs, Action = EvAction.IrqSet,
            Time = 42, Target = 3,
        });
        p.Sequences.Add(s2);
        var region = new RegionModel { RegionId = 0 };
        foreach (var w in new ushort[] { 4096, 4097, 4098 })
            region.Words.Add(w);
        p.Regions.Add(region);
        return p;
    }

    private static (byte[] Records, BussimNative.BsDesc[] Descs) Pack(
        ProjectFile p)
    {
        var descs = new List<BussimNative.BsDesc>();
        using var ms = new MemoryStream();
        foreach (var s in p.Sequences)
        {
            descs.Add(new BussimNative.BsDesc
            {
                SeqId = s.SeqId, ArbPrio = s.ArbPrio,
                NEvents = (uint)s.Events.Count,
                BudgetMaxEvents = s.BudgetMaxEvents,
                ProgressWindow = s.ProgressWindow,
            });
            foreach (var ev in s.Events)
                ms.Write(ev.ToRecord(s.SeqId).Pack());
        }
        return (ms.ToArray(), descs.ToArray());
    }

    [Fact]
    public void Records_Model_Records_AreIdentical()
    {
        var src = SampleProject();
        var (records, descs) = Pack(src);
        var words = src.Regions[0].Words.ToArray();
        var back = ProjectFile.FromRecords(records, descs, words, "rt");
        var (records2, _) = Pack(back);
        Assert.Equal(records, records2);
        Assert.Equal(words, back.Regions[0].Words.ToArray());
        Assert.Equal(2, back.Sequences.Count);
        Assert.Equal(3, back.Sequences[0].Events.Count);
    }

    [Fact]
    public void Generated_Standard900_RoundTripsToBaseline()
    {
        if (!BussimNative.IsAvailable) return; // DLL の無い環境では読み飛ばす
        var g = BussimNative.Generate(new BussimNative.BsGenCfg
        {
            NTargets = 900, RepliesPer = 3, WordsPerMsg = 7,
            SweepEvery = 8, ScanUs = 4000000, SpacingUs = 60,
            SectorPeriodUs = 62500, HealthPeriodUs = 500000,
            Seed = 20261113, Dist = 0,
        });
        var p = ProjectFile.FromGenerated(g, "gen900");
        var (records, _) = Pack(p);
        Assert.Equal(g.Records, records);
        Assert.Equal(6213, p.Sequences.Sum(s => s.Events.Count));
        Assert.Equal(21259, p.Regions[0].Words.Count);
    }
}

public class ChartLabelVisibilityTests
{
    [Fact]
    public void RightmostLabel_HiddenByUnitReserve()
    {
        // 全体表示（幅 600、最大目盛り 1000 が右端 x=592）の再現
        string text = ChartTickLabel.Format(1000, 200);
        Assert.False(ChartTickLabel.LabelVisible(text, 592, 600));
    }

    [Fact]
    public void MiddleLabels_Visible()
    {
        Assert.True(ChartTickLabel.LabelVisible(
            ChartTickLabel.Format(400, 200), 244, 600));
        Assert.True(ChartTickLabel.LabelVisible(
            ChartTickLabel.Format(800, 200), 476, 600));
    }

    [Fact]
    public void FineLabels_AlsoRespectReserve()
    {
        // 最大拡大（小数1桁）でも右端のラベルは予約域を避ける
        string text = ChartTickLabel.Format(800.1, 0.1);
        Assert.False(ChartTickLabel.LabelVisible(text, 596, 600));
        Assert.True(ChartTickLabel.LabelVisible(text, 300, 600));
    }
}
