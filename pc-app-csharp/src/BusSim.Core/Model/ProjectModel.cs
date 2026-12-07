using System.Collections.ObjectModel;
using System.Text.Json;
using System.Text.Json.Serialization;
using BusSim.Core.Native;
using BusSim.Core.Wire;

namespace BusSim.Core.Model;

/// <summary>バス信号の論理定義（第1層）。物理割当は Binding で分ける。</summary>
public sealed class SignalDef
{
    public string Name { get; set; } = "";
    public string Direction { get; set; } = "Out"; // In / Out
    public bool ActiveLow { get; set; }
    public int WidthBits { get; set; } = 1;
}

/// <summary>論理信号→ピンの割当（第2層）。</summary>
public sealed class Binding
{
    public string Signal { get; set; } = "";
    public string Pin { get; set; } = "";       // 例 "P509"
    public string Peripheral { get; set; } = ""; // GPIO / GPT / ICU ...
}

/// <summary>
/// 共通イベント（モデル側）。48バイトワイヤ記録と対応し、
/// ワイヤに無い Generation（提示世代）も保持する。
/// イベント表グリッドとタイミングチャートはこの列を共有する。
/// </summary>
public sealed class EventModel
{
    public uint EvId { get; set; }

    /// <summary>直近の実機実行で異常（result != 0）だった行の
    /// 表示用フラグ。プロジェクトには保存しない。</summary>
    [JsonIgnore]
    public bool Abnormal { get; set; }
    public TimeKind TimeKind { get; set; } = TimeKind.Abs;
    public EvAction Action { get; set; } = EvAction.Present;
    public EvCond Cond { get; set; } = EvCond.Always;
    public ulong Time { get; set; }
    public ushort Region { get; set; }
    public Prov Prov { get; set; } = Prov.Generated;
    public uint Offset { get; set; }
    public uint Length { get; set; }
    public uint Target { get; set; }
    public uint Aux { get; set; }
    public uint SrcRef { get; set; }
    public ulong CondVal { get; set; }
    public uint Generation { get; set; } = 1;

    public EventRecord ToRecord(byte seqId) => new()
    {
        EvId = EvId, SeqId = seqId, TimeKind = TimeKind, Action = Action,
        Cond = Cond, Time = Time, Region = Region, Prov = Prov,
        Offset = Offset, Length = Length, Target = Target, Aux = Aux,
        SrcRef = SrcRef, CondVal = CondVal,
    };

    /// <summary>ワイヤ記録からモデルへ戻す（ToRecord の逆変換）。</summary>
    public static EventModel FromRecord(EventRecord r) => new()
    {
        EvId = r.EvId, TimeKind = r.TimeKind, Action = r.Action,
        Cond = r.Cond, Time = r.Time, Region = r.Region, Prov = r.Prov,
        Offset = r.Offset, Length = r.Length, Target = r.Target,
        Aux = r.Aux, SrcRef = r.SrcRef, CondVal = r.CondVal,
    };
}

public sealed class SequenceModel
{
    public byte SeqId { get; set; }
    public byte ArbPrio { get; set; }
    public ulong BudgetMaxEvents { get; set; }
    public uint ProgressWindow { get; set; } = 1024;
    // グリッドとチャートが同じ列を観測して連動する
    public ObservableCollection<EventModel> Events { get; set; } = new();
}

public sealed class RegionModel
{
    public ushort RegionId { get; set; }
    public uint Generation { get; set; } = 1;
    public ObservableCollection<ushort> Words { get; set; } = new();
}

/// <summary>プロジェクト全体。JSON で保存・読込する。</summary>
public sealed class ProjectFile
{
    public int FormatVersion { get; set; } = 1;
    public string Name { get; set; } = "";
    public List<SignalDef> Signals { get; set; } = new();
    public List<Binding> Bindings { get; set; } = new();
    public List<SequenceModel> Sequences { get; set; } = new();
    public List<RegionModel> Regions { get; set; } = new();

    private static readonly JsonSerializerOptions JsonOpts = new()
    {
        WriteIndented = true,
        Converters = { new JsonStringEnumConverter() },
    };

    public void Save(string path) =>
        File.WriteAllText(path, JsonSerializer.Serialize(this, JsonOpts));

    public static ProjectFile Load(string path) =>
        JsonSerializer.Deserialize<ProjectFile>(
            File.ReadAllText(path), JsonOpts)
        ?? throw new InvalidDataException("empty project file");

    /// <summary>
    /// ワイヤ記録列＋記述子＋領域語からプロジェクトを復元する
    /// （生成器の出力をモデル化するための逆変換）。
    /// 記録は記述子の並び順に連結されている前提で、
    /// 記述子ごとの件数で分割する。語は領域 0 の内容とする
    /// （生成器の前提と同じ）。
    /// </summary>
    public static ProjectFile FromRecords(byte[] records,
        BussimNative.BsDesc[] descs, ushort[] words, string name)
    {
        if (records.Length % EventRecord.Size != 0)
            throw new InvalidDataException("記録列の長さが記録サイズの倍数でない");
        var p = new ProjectFile { Name = name };
        int at = 0;
        foreach (var d in descs)
        {
            var seq = new SequenceModel
            {
                SeqId = d.SeqId, ArbPrio = d.ArbPrio,
                BudgetMaxEvents = d.BudgetMaxEvents,
                ProgressWindow = d.ProgressWindow,
            };
            for (uint i = 0; i < d.NEvents; i++)
            {
                var rec = EventRecord.Unpack(
                    records.AsSpan(at, EventRecord.Size));
                seq.Events.Add(EventModel.FromRecord(rec));
                at += EventRecord.Size;
            }
            p.Sequences.Add(seq);
        }
        if (at != records.Length)
            throw new InvalidDataException("記述子の件数と記録列が一致しない");
        var region = new RegionModel { RegionId = 0 };
        foreach (var w in words) region.Words.Add(w);
        p.Regions.Add(region);
        return p;
    }

    /// <summary>生成器の出力をプロジェクトとして取り込む。</summary>
    public static ProjectFile FromGenerated(BussimNative.Generated g,
        string name)
        => FromRecords(g.Records, g.Descs, g.Words, name);
}
