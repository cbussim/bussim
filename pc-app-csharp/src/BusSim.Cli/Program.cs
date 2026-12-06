using BusSim.Core.Model;
using BusSim.Core.Wire;

// BusSim.Cli - Core の動作確認用コンソール（最小構成）
// 小さなプロジェクトを作り、保存→読込→転送列構築→CRC 表示を
// 行う。C 側との一致確認は、生成した転送列を C 側 rx_run /
// app_run へ流して実行できることで担保する（黄金データ照合）。
//
// 使い方: BusSim.Cli [project.json] [frames.bin]
// 実機モード: BusSim.Cli device <host> <project.json> [port] [timeoutSec]
//             [verify-stage6min]
//   プロジェクトの転送列を実機へ UDP 送信し、EXECLOG を受信して
//   件数と要約を表示する。ホスト模擬（DLL）とは経路が別である。
//   verify-stage6min を付けると、工程6最小シーケンスの期待値
//   （EXECLOG 3件、ev_id 1/2/3、action 1/2/9、result 0、終端の
//   成立）を照合し、不一致なら終了コード 3 で終わる。
//   装置が集計（0x37）を送る場合は全件集計も表示する。異常の
//   詳細が欠落している（dropped > 0）場合は証跡不足のため
//   「判定不能」として終了コード 4 で終わる。

if (args.Length >= 3 && args[0] == "device")
{
    string host = args[1];
    string proj = args[2];
    int port = args.Length > 3 ? int.Parse(args[3]) : DeviceClient.DefaultPort;
    int timeoutSec = args.Length > 4 ? int.Parse(args[4]) : 30;
    bool verifyStage6Min = args.Length > 5 && args[5] == "verify-stage6min";

    var dp = ProjectFile.Load(proj);
    var dframes = SequenceFrames.BuildTransfer(dp, out uint dtcrc, out uint ddcrc);
    Console.WriteLine($"device {host}:{port}: {dframes.Count} frames, " +
                      $"table_crc32={dtcrc:X8} data_crc32={ddcrc:X8}");
    using var client = new DeviceClient(host, port);
    await client.SendFramesAsync(dframes);
    Console.WriteLine("transfer + START sent; waiting for EXECLOG...");
    using var cts = new CancellationTokenSource(
        TimeSpan.FromSeconds(timeoutSec));
    var (records, completed, summary) =
        await client.ReceiveExecLogWithSummaryAsync(cts.Token);
    Console.WriteLine($"execlog: {records.Count} records, " +
                      $"completed={completed}");
    int peakRecs = records.Count(
        r => (r.Flags & ExecLogRecord.FlagPeakWindow) != 0);
    if (peakRecs > 0)
        Console.WriteLine($"execlog: peak-window records={peakRecs}");
    foreach (var r in records.Take(5))
        Console.WriteLine($"  seq={r.SeqId} ev={r.EvId} result={r.Result} " +
                          $"delay={r.Delay} flags={r.Flags}");
    if (summary is { } sm)
    {
        Console.WriteLine(
            $"logsummary: total={sm.Total} abnormal={sm.AbnormalTotal} " +
            $"max_delay={sm.MaxDelay} (ev={sm.MaxDelayEvId})");
        Console.WriteLine(
            $"logsummary: detail peak={sm.PeakDetailRecorded} " +
            $"abnormal={sm.AbnormalDetailRecorded} " +
            $"in_peak={sm.AbnormalDetailInPeak} " +
            $"dropped={sm.AbnormalDetailDropped} " +
            $"tier3={sm.Tier3Mode} overflow={sm.DetailOverflow}");
        if (sm.EvidenceInsufficient)
        {
            Console.WriteLine(
                "logsummary: 判定不能（異常の詳細が欠落しており、" +
                "証跡が不足している）");
            return 4;
        }
    }
    if (verifyStage6Min)
    {
        // 工程6最小シーケンスの期待値照合:
        // PRESENT(1) → IRQ_SET(2) → END(9)、すべて result=0
        byte[] expectedActions = { 1, 2, 9 };
        bool ok = completed && records.Count == expectedActions.Length;
        for (int i = 0; i < expectedActions.Length && i < records.Count; i++)
        {
            var r = records[i];
            bool rowOk = r.EvId == (uint)(i + 1) &&
                         r.Action == expectedActions[i] &&
                         r.Result == 0;
            Console.WriteLine($"verify-stage6min: ev={r.EvId} " +
                $"action={r.Action} result={r.Result} " +
                $"{(rowOk ? "OK" : "MISMATCH")}");
            ok = ok && rowOk;
        }
        Console.WriteLine($"verify-stage6min: {(ok ? "PASS" : "FAIL")}");
        return ok ? 0 : 3;
    }
    return completed ? 0 : 2;
}

string projPath = args.Length > 0 ? args[0] : "demo-project.json";
string framesPath = args.Length > 1 ? args[1] : "demo-frames.bin";

// CRC 検証値（C 側 seq_codec の自己テストと同一）
var check = System.Text.Encoding.ASCII.GetBytes("123456789");
Console.WriteLine($"crc16 check: {Crc.Crc16(check):X4} (expect 29B1)");
Console.WriteLine($"crc32 check: {Crc.Crc32(check):X8} (expect CBF43926)");

var p = new ProjectFile { Name = "demo" };
p.Signals.Add(new SignalDef { Name = "DATA", Direction = "Out", WidthBits = 16 });
p.Signals.Add(new SignalDef { Name = "NOTIFY", Direction = "Out" });
p.Signals.Add(new SignalDef { Name = "RD", Direction = "In", ActiveLow = true });
p.Bindings.Add(new Binding { Signal = "NOTIFY", Pin = "P509", Peripheral = "GPIO" });

var region = new RegionModel { RegionId = 0, Generation = 1 };
for (ushort i = 0; i < 14; i++) region.Words.Add((ushort)(0xC000 + i));
p.Regions.Add(region);

var seq = new SequenceModel { SeqId = 1, ArbPrio = 1 };
seq.Events.Add(new EventModel
{
    EvId = 1, Action = EvAction.Present, TimeKind = TimeKind.Abs,
    Time = 1000, Region = 0, Offset = 0, Length = 7,
});
seq.Events.Add(new EventModel
{
    EvId = 2, Action = EvAction.WaitServed, TimeKind = TimeKind.None,
    CondVal = 7,
});
seq.Events.Add(new EventModel
{
    EvId = 3, Action = EvAction.Present, TimeKind = TimeKind.Abs,
    Time = 5000, Region = 0, Offset = 7, Length = 7,
});
seq.Events.Add(new EventModel
{
    EvId = 4, Action = EvAction.WaitServed, TimeKind = TimeKind.None,
    CondVal = 14,
});
seq.Events.Add(new EventModel { EvId = 5, Action = EvAction.End, TimeKind = TimeKind.None });
p.Sequences.Add(seq);

p.Save(projPath);
var loaded = ProjectFile.Load(projPath);
Console.WriteLine($"project saved/reloaded: {loaded.Name}, " +
                  $"{loaded.Sequences.Count} seq, {loaded.Regions.Count} region");

var frames = SequenceFrames.BuildTransfer(loaded, out uint tcrc, out uint dcrc);
using (var fs = File.Create(framesPath))
    foreach (var f in frames) fs.Write(f, 0, f.Length);
Console.WriteLine($"transfer: {frames.Count} frames, " +
                  $"table_crc32={tcrc:X8} data_crc32={dcrc:X8} -> {framesPath}");
Console.WriteLine("feed the frames file to fw-transfer rx_run/app_run " +
                  "to verify against the C implementation.");
return 0;
