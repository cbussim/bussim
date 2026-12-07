using System.Collections.Specialized;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;
using BusSim.Core;
using BusSim.Core.Model;
using BusSim.Core.Native;
using BusSim.Core.Wire;
using Microsoft.Win32;

namespace BusSim.App;

/// <summary>
/// プロジェクトの新規・開く・保存、イベント表の編集、
/// タイミングチャートの双方向編集（ドラッグで時刻変更、
/// 時間軸・目盛り、拡大縮小・スクロール、選択連動）、
/// 転送列の構築、ホスト実行、実機実行（DeviceClient 連携）、
/// 静的検証、シーケンス生成を接続した外枠
/// （r7：検証器・生成器の GUI 連携＋実機実行の画面配線）。
/// </summary>
public partial class MainWindow : Window
{
    private ProjectFile? _project;
    private SequenceModel? _currentSequence;
    private readonly Dictionary<SequenceModel, TreeViewItem> _seqNodes = new();

    // チャートの表示状態（左端時刻と拡大率）。モデルの保存形式には影響しない。
    private double _originUs;
    private double _usPerPixel = 1;
    private bool _viewFitted;

    // ドラッグ状態
    private EventModel? _dragEvent;
    private bool _panning;
    private double _dragStartX;
    private double _panStartOriginUs;

    public MainWindow()
    {
        InitializeComponent();
        // DLL 不在・ABI 不一致では、ネイティブ依存の機能を
        // 無効化して理由を示す（アプリは落とさない）
        if (!BussimNative.IsAvailable)
        {
            RunHostMenuItem.IsEnabled = false;
            ValidateMenuItem.IsEnabled = false;
            ValidateButton.IsEnabled = false;
            GenerateMenuItem.IsEnabled = false;
            ValidateSummaryText.Text =
                "bussim.dll が見つからないか、ABI 版数が一致しません" +
                "（VS-BUILD.md の手順で配置してください）。" +
                "検証・生成・ホスト実行は無効です。";
            RunResultText.Text = "bussim.dll が見つかりません";
        }
    }

    /// <summary>所見の一覧行。選択時にイベント表へ移動するための位置を持つ。</summary>
    private sealed class FindingRow
    {
        public required string Text;
        public uint EvIndex;
        public override string ToString() => Text;
    }

    private static string SevText(int sev)
        => sev switch { 0 => "ERROR", 1 => "WARNING", _ => "INFO" };

    private void ShowProject()
    {
        ProjectTree.Items.Clear();
        _seqNodes.Clear();
        if (_project == null)
        {
            StatusText.Text = "プロジェクト未読込";
            return;
        }
        var root = new TreeViewItem
        {
            Header = _project.Name,
            IsExpanded = true,
        };
        var seqNode = new TreeViewItem
        {
            Header = $"シーケンス ({_project.Sequences.Count})",
            IsExpanded = true,
        };
        foreach (var s in _project.Sequences)
        {
            var item = new TreeViewItem
            {
                Header = $"SEQ {s.SeqId}（{s.Events.Count} 件）",
                Tag = s,
            };
            seqNode.Items.Add(item);
            _seqNodes[s] = item;
            // 件数の即時更新とチャート再描画のため、列の変化を購読する
            s.Events.CollectionChanged += OnEventsChanged;
        }
        root.Items.Add(seqNode);
        root.Items.Add(new TreeViewItem
        {
            Header = $"領域 ({_project.Regions.Count})",
        });
        ProjectTree.Items.Add(root);
        _currentSequence = _project.Sequences.FirstOrDefault();
        EventGrid.ItemsSource = _currentSequence?.Events;
        StatusText.Text = $"読込済み: {_project.Name}";
        _viewFitted = false;
        DrawChart();
    }

    private void OnEventsChanged(object? sender,
                                 NotifyCollectionChangedEventArgs e)
    {
        UpdateTreeCounts();
        DrawChart();
    }

    /// <summary>ツリーの件数表示をモデルへ即時に追随させる。</summary>
    private void UpdateTreeCounts()
    {
        foreach (var (seq, node) in _seqNodes)
            node.Header = $"SEQ {seq.SeqId}（{seq.Events.Count} 件）";
    }

    private void OnEventSelectionChanged(object sender,
                                         SelectionChangedEventArgs e)
        => DrawChart();

    private void OnChartSizeChanged(object sender, SizeChangedEventArgs e)
        => DrawChart();

    /// <summary>
    /// イベント表のセル編集が確定したらチャートへ即時に反映する。
    /// バインディングの更新後に描くため、BeginInvoke で遅らせる。
    /// </summary>
    private void OnCellEditEnding(object sender,
                                  DataGridCellEditEndingEventArgs e)
        => Dispatcher.BeginInvoke(new Action(DrawChart));

    // ===== タイミングチャート =====

    private void FitView(double w)
    {
        var seq = _currentSequence;
        if (seq == null) return;
        var timed = seq.Events.Where(e => e.TimeKind == TimeKind.Abs).ToList();
        ulong tMax = timed.Count == 0 ? 0 : timed.Max(e => e.Time);
        _originUs = 0;
        _usPerPixel = ChartScale.ClampUsPerPixel(
            tMax == 0 ? 1 : (double)tMax / Math.Max(40, w - 24));
        _viewFitted = true;
    }

    /// <summary>
    /// タイミングチャート：現在のシーケンスの絶対時刻イベントを
    /// 時間軸上に描く。目盛り（µs）と縦グリッドを持ち、PRESENT を
    /// 青、その他を灰、選択中のイベントを赤で示す。データは
    /// イベント表と同一の列であり、ドラッグで時刻を編集できる。
    /// </summary>
    private void DrawChart()
    {
        if (ChartCanvas == null) return;
        ChartCanvas.Children.Clear();
        var seq = _currentSequence;
        if (seq == null) return;
        double w = ChartCanvas.ActualWidth, h = ChartCanvas.ActualHeight;
        if (w < 40 || h < 40) return;
        if (!_viewFitted) FitView(w);

        double axisY = h - 22;           // 時間軸の Y
        double plotTop = 8;              // 描画域の上端
        var selected = EventGrid.SelectedItem as EventModel;

        // 目盛りと縦グリッド
        double step = ChartScale.NiceStepUs(_usPerPixel, 80);
        double first = Math.Floor(_originUs / step) * step;
        for (double t = first; ; t += step)
        {
            double x = 8 + ChartScale.XFromTime(t, _originUs, _usPerPixel);
            if (x > w - 4) break;
            if (x >= 4)
            {
                ChartCanvas.Children.Add(new Line
                {
                    X1 = x, X2 = x, Y1 = plotTop, Y2 = axisY,
                    Stroke = new SolidColorBrush(Color.FromRgb(0xE8, 0xE8, 0xE8)),
                    StrokeThickness = 1,
                });
                string text = ChartTickLabel.Format(t, step);
                // 右端の単位表示と重なるラベルだけを省略する
                // （グリッド線と軸は右端まで描く。判定は
                // ChartTickLabel.LabelVisible に集約し、
                // C-3 の桁数決定には触れない）
                if (ChartTickLabel.LabelVisible(text, x, w))
                {
                    var label = new TextBlock
                    {
                        Text = text,
                        FontSize = 9, Foreground = Brushes.Gray,
                    };
                    Canvas.SetLeft(label, x - 12);
                    Canvas.SetTop(label, axisY + 4);
                    ChartCanvas.Children.Add(label);
                }
            }
        }
        // 時間軸と単位
        ChartCanvas.Children.Add(new Line
        {
            X1 = 8, X2 = w - 8, Y1 = axisY, Y2 = axisY,
            Stroke = Brushes.Gray, StrokeThickness = 1,
        });
        var unit = new TextBlock
        {
            Text = "時刻 (µs)", FontSize = 9, Foreground = Brushes.Gray,
        };
        Canvas.SetLeft(unit, w - 56);
        Canvas.SetTop(unit, axisY + 4);
        ChartCanvas.Children.Add(unit);

        // イベント
        foreach (var ev in seq.Events.Where(e => e.TimeKind == TimeKind.Abs))
        {
            double x = 8 + ChartScale.XFromTime(ev.Time, _originUs, _usPerPixel);
            if (x < 4 || x > w - 4) continue;
            bool isSel = ReferenceEquals(ev, selected);
            ChartCanvas.Children.Add(new Line
            {
                X1 = x, X2 = x, Y1 = plotTop + (isSel ? 0 : 6), Y2 = axisY,
                Stroke = isSel ? Brushes.Red
                       : ev.Action == EvAction.Present ? Brushes.SteelBlue
                       : Brushes.Gray,
                StrokeThickness = isSel ? 2.5 : 1.2,
            });
        }
    }

    /// <summary>X 座標に最も近い絶対時刻イベント（±6 px 以内）を返す。</summary>
    private EventModel? HitEvent(double x)
    {
        var seq = _currentSequence;
        if (seq == null) return null;
        EventModel? best = null;
        double bestDist = 6;
        foreach (var ev in seq.Events.Where(e => e.TimeKind == TimeKind.Abs))
        {
            double ex = 8 + ChartScale.XFromTime(ev.Time, _originUs, _usPerPixel);
            double d = Math.Abs(ex - x);
            if (d <= bestDist) { bestDist = d; best = ev; }
        }
        return best;
    }

    private void OnChartMouseWheel(object sender, MouseWheelEventArgs e)
    {
        // カーソル位置の時刻を固定して拡大・縮小する
        double x = e.GetPosition(ChartCanvas).X - 8;
        double tAtCursor = _originUs + x * _usPerPixel;
        double factor = e.Delta > 0 ? 1.25 : 1 / 1.25;
        _usPerPixel = ChartScale.ClampUsPerPixel(_usPerPixel / factor);
        _originUs = Math.Max(0, tAtCursor - x * _usPerPixel);
        DrawChart();
        e.Handled = true;
    }

    private void OnChartMouseLeftDown(object sender, MouseButtonEventArgs e)
    {
        double x = e.GetPosition(ChartCanvas).X;
        var hit = HitEvent(x);
        if (hit != null)
        {
            // イベントのドラッグ開始。グリッド側の選択も合わせる
            _dragEvent = hit;
            EventGrid.SelectedItem = hit;
            EventGrid.ScrollIntoView(hit);
            ChartCanvas.CaptureMouse();
            StatusText.Text = $"ev {hit.EvId}: {hit.Time} µs（ドラッグで時刻変更）";
        }
        else
        {
            _panning = true;
            _dragStartX = x;
            _panStartOriginUs = _originUs;
            ChartCanvas.CaptureMouse();
        }
        if (e.ClickCount == 2)
        {
            _viewFitted = false;
            DrawChart();
        }
    }

    private void OnChartMouseMove(object sender, MouseEventArgs e)
    {
        if (_dragEvent != null && e.LeftButton == MouseButtonState.Pressed)
        {
            double x = e.GetPosition(ChartCanvas).X - 8;
            ulong t = ChartScale.TimeFromX(x, _originUs, _usPerPixel);
            if (t != _dragEvent.Time)
            {
                _dragEvent.Time = t;   // 内部データへ即時反映
                DrawChart();
                StatusText.Text = $"ev {_dragEvent.EvId}: {t} µs";
            }
        }
        else if (_panning && e.LeftButton == MouseButtonState.Pressed)
        {
            double dx = e.GetPosition(ChartCanvas).X - _dragStartX;
            _originUs = Math.Max(0, _panStartOriginUs - dx * _usPerPixel);
            DrawChart();
        }
    }

    private void OnChartMouseLeftUp(object sender, MouseButtonEventArgs e)
    {
        if (_dragEvent != null)
        {
            EventGrid.Items.Refresh();  // 表側へ確定値を反映する
            StatusText.Text = $"ev {_dragEvent.EvId}: {_dragEvent.Time} µs に変更";
            _dragEvent = null;
        }
        _panning = false;
        ChartCanvas.ReleaseMouseCapture();
    }

    // ===== プロジェクト操作 =====

    private void OnNewProject(object sender, RoutedEventArgs e)
    {
        _project = new ProjectFile { Name = "untitled" };
        _project.Sequences.Add(new SequenceModel { SeqId = 1 });
        _project.Regions.Add(new RegionModel { RegionId = 0 });
        ShowProject();
    }

    private void OnOpenProject(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog
        {
            Filter = "BusSim project (*.json)|*.json",
        };
        if (dlg.ShowDialog() == true)
        {
            _project = ProjectFile.Load(dlg.FileName);
            ShowProject();
        }
    }

    private void OnSaveProject(object sender, RoutedEventArgs e)
    {
        if (_project == null) return;
        var dlg = new SaveFileDialog
        {
            Filter = "BusSim project (*.json)|*.json",
        };
        if (dlg.ShowDialog() == true)
        {
            _project.Save(dlg.FileName);
            StatusText.Text = $"保存: {dlg.FileName}";
        }
    }

    /// <summary>
    /// 現在のプロジェクトをネイティブ入力（48 バイト記録列、
    /// 記述子、総語数）へ変換する。ホスト実行と静的検証で
    /// 共通に使う。
    /// </summary>
    private (byte[] Records, BussimNative.BsDesc[] Descs, uint TotalWords)
        BuildNativeInput()
    {
        var descs = new List<BussimNative.BsDesc>();
        using var ms = new System.IO.MemoryStream();
        foreach (var s in _project!.Sequences)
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
        uint totalWords = (uint)_project.Regions.Sum(r => r.Words.Count);
        return (ms.ToArray(), descs.ToArray(), totalWords);
    }

    /// <summary>
    /// ホストエンジンでの実行（ネイティブ DLL 連携）。
    /// bussim.dll の bs_run で実行して結果を表示する。
    /// 領域は先頭の1領域（領域0の前提。転送仕様と同じ）。
    /// </summary>
    private void OnRunHost(object sender, RoutedEventArgs e)
    {
        if (_project == null) return;
        if (!BussimNative.IsAvailable)
        {
            RunResultText.Text = "bussim.dll が見つかりません" +
                "（VS-BUILD.md の手順で配置してください）";
            return;
        }
        var (records, descs, _) = BuildNativeInput();
        var region = _project.Regions.FirstOrDefault();
        ushort[] words = region?.Words.ToArray() ?? Array.Empty<ushort>();
        try
        {
            var r = BussimNative.Run(records, descs, words,
                region?.RegionId ?? 0, region?.Generation ?? 1);
            var m = r.Metrics;
            RunResultText.Text =
                $"提示 {m.Presents} / 適時 {m.Ok} / 遅延 {m.Late}\n" +
                $"最大遅延 {m.MaxDelay} µs / 読取 {m.Served} 語\n" +
                $"記録 {m.LogCount} 件 / 完了 {(m.AllDone != 0 ? "はい" : "いいえ")}";
            StatusText.Text = "ホスト実行が完了しました";
        }
        catch (InvalidOperationException ex)
        {
            RunResultText.Text = ex.Message;
        }
        catch (DllNotFoundException)
        {
            RunResultText.Text = "bussim.dll が見つかりません";
        }
    }

    /// <summary>
    /// 実機実行（DeviceClient 連携、未完了 No.7 の画面配線。
    /// WPF DeviceClient 連携実装仕様 2026-11-15 §2-3）。
    /// CLI device モードと同一手順・同一順序で、転送列の構築
    /// （末尾に START を含む）→ 同一ソケットでの送信 →
    /// タイムアウト付き EXECLOG 受信を行う。START は転送列の
    /// 末尾に含まれるため、SendStartAsync は別途呼ばない。
    /// ホスト実行（DLL）とは別経路である。実行中は当該メニュー
    /// 項目を無効化して二重送信を防ぎ、例外時も finally で
    /// 操作状態を復旧する。実機通信の成否判定はここでは行わない
    /// （実機手順書の手順5で判定する）。
    /// </summary>
    private async void OnRunDevice(object sender, RoutedEventArgs e)
    {
        if (_project == null) return;
        var dlg = new DeviceDialog { Owner = this };
        if (dlg.ShowDialog() != true) return;
        RunDeviceMenuItem.IsEnabled = false;
        try
        {
            var frames = SequenceFrames.BuildTransfer(_project,
                out uint tcrc, out uint dcrc);
            StatusText.Text =
                $"実機 {dlg.Host}:{dlg.Port} へ送信中... " +
                $"表CRC {tcrc:X8}, データCRC {dcrc:X8}";
            using var client = new DeviceClient(dlg.Host, dlg.Port);
            await client.SendFramesAsync(frames);
            using var cts = new CancellationTokenSource(
                TimeSpan.FromSeconds(dlg.TimeoutSec));
            var (records, completed, summary) =
                await client.ReceiveExecLogWithSummaryAsync(cts.Token);
            // 異常のあったイベント行を表で黄色にする（evid で紐付け）
            if (_currentSequence is { } cur)
            {
                var bad = new HashSet<uint>(
                    records.Where(r => r.SeqId == cur.SeqId && r.Result != 0)
                           .Select(r => r.EvId));
                foreach (var ev in cur.Events)
                    ev.Abnormal = bad.Contains(ev.EvId);
                EventGrid.Items.Refresh();
            }
            var sb = new StringBuilder();
            sb.AppendLine(
                $"EXECLOG {records.Count} 件 / " +
                $"完了 {(completed ? "はい" : "いいえ")}");
            foreach (var r in records.Take(5))
                sb.AppendLine(
                    $"seq={r.SeqId} ev={r.EvId} result={r.Result} " +
                    $"delay={r.Delay} flags={r.Flags}");
            if (summary is { } sm)
            {
                sb.AppendLine(
                    $"集計: 全件 {sm.Total} / 異常 {sm.AbnormalTotal} / " +
                    $"最大遅延 {sm.MaxDelay} µs");
                sb.AppendLine(
                    $"集計: 詳細 ピーク {sm.PeakDetailRecorded} / " +
                    $"異常 {sm.AbnormalDetailRecorded} / " +
                    $"欠落 {sm.AbnormalDetailDropped}");
                if (sm.EvidenceInsufficient)
                    sb.AppendLine(
                        "判定不能（異常の詳細が欠落しており、" +
                        "証跡が不足している）");
            }
            RunResultText.Text = sb.ToString().TrimEnd();
            StatusText.Text =
                $"実機実行: 表CRC {tcrc:X8}, データCRC {dcrc:X8}";
        }
        catch (Exception ex)
        {
            // 形式不正なホスト文字列、SocketException 等。
            // OnRunHost の例外処理と同じ流儀で、結果欄へ
            // メッセージを出すだけにし、アプリは落とさない
            RunResultText.Text = $"実機通信エラー: {ex.Message}";
            StatusText.Text = "実機実行でエラーが発生しました";
        }
        finally
        {
            RunDeviceMenuItem.IsEnabled = true;
        }
    }

    /// <summary>
    /// 静的検証（ネイティブ DLL 連携）。編集中プロジェクトを
    /// 検証し、要約と所見を検証結果パネルへ表示する。
    /// バインディング検査はシーケンス検証と区別して別欄へ出す。
    /// </summary>
    private void OnValidate(object sender, RoutedEventArgs e)
    {
        if (_project == null) return;
        if (!BussimNative.IsAvailable)
        {
            ValidateSummaryText.Text = "bussim.dll が見つかりません" +
                "（VS-BUILD.md の手順で配置してください）";
            return;
        }
        try
        {
            var (records, descs, totalWords) = BuildNativeInput();
            var p = BussimNative.DefaultValParams();
            var (finds, sum) = BussimNative.Validate(
                records, descs, totalWords, p);
            ValidateSummaryText.Text =
                $"エラー {sum.NErrors} / 警告 {sum.NWarnings}\n" +
                $"モデル {(sum.ModelValid != 0 ? "有効" : "無効")} / " +
                $"最大キュー {sum.ModelMaxQueue}\n" +
                $"最大遅延 {sum.ModelMaxDelay} µs / " +
                $"遅延 {sum.ModelLateCount} 件";
            FindingsList.Items.Clear();
            foreach (var f in finds)
            {
                string evText = f.EvIndex == uint.MaxValue
                    ? "-" : f.EvIndex.ToString();
                FindingsList.Items.Add(new FindingRow
                {
                    Text = $"{SevText(f.Sev)} {f.RuleText} " +
                           $"ev {evText}: {f.DetailText}",
                    EvIndex = f.EvIndex,
                });
            }
            // バインディング検査（参考）。V-205 はマニュアル照合で
            // 決着済みだが検証器側が未更新である旨を明示する
            var (bf, _) = BussimNative.CheckSsrBindings();
            BindingsList.Items.Clear();
            foreach (var f in bf)
            {
                string note = f.RuleText == "V-205"
                    ? " ※既知の未更新警告（マニュアル照合で決着済み。" +
                      "検証器の判定は次回更新まで現行のまま）"
                    : "";
                BindingsList.Items.Add(
                    $"{SevText(f.Sev)} {f.RuleText}: {f.DetailText}{note}");
            }
            StatusText.Text = "静的検証が完了しました";
        }
        catch (InvalidOperationException ex)
        {
            ValidateSummaryText.Text = ex.Message;
        }
        catch (DllNotFoundException)
        {
            ValidateSummaryText.Text = "bussim.dll が見つかりません";
        }
    }

    /// <summary>所見を選ぶと、対応するイベント表の行へ移動する。</summary>
    private void OnFindingSelected(object sender,
                                   SelectionChangedEventArgs e)
    {
        if (FindingsList.SelectedItem is not FindingRow row) return;
        if (_project == null || row.EvIndex == uint.MaxValue) return;
        uint at = row.EvIndex;
        foreach (var s in _project.Sequences)
        {
            if (at < (uint)s.Events.Count)
            {
                if (ReferenceEquals(s, _currentSequence))
                {
                    var ev = s.Events[(int)at];
                    EventGrid.SelectedItem = ev;
                    EventGrid.ScrollIntoView(ev);
                    StatusText.Text =
                        $"所見の対象イベント ev {ev.EvId} へ移動しました";
                }
                else
                {
                    StatusText.Text =
                        $"所見の対象は SEQ {s.SeqId}（表示中ではありません）";
                }
                return;
            }
            at -= (uint)s.Events.Count;
        }
    }

    /// <summary>
    /// シーケンス生成（ネイティブ DLL 連携）。パラメータを
    /// 入力し、生成結果を未保存の新規プロジェクトとして開く。
    /// 既存プロジェクトは上書きしない。
    /// </summary>
    private void OnGenerate(object sender, RoutedEventArgs e)
    {
        if (!BussimNative.IsAvailable)
        {
            StatusText.Text = "bussim.dll が見つかりません" +
                "（VS-BUILD.md の手順で配置してください）";
            return;
        }
        var dlg = new GenerateDialog { Owner = this };
        if (dlg.ShowDialog() != true) return;
        try
        {
            var g = BussimNative.Generate(dlg.Config);
            _project = ProjectFile.FromGenerated(g, "generated");
            ShowProject();
            StatusText.Text =
                $"生成（未保存）: {g.Records.Length / EventRecord.Size} イベント / " +
                $"{g.Words.Length} 語 / 表CRC {g.TableCrc32:X8} / " +
                $"データCRC {g.DataCrc32:X8}";
        }
        catch (InvalidOperationException ex)
        {
            StatusText.Text = ex.Message;
        }
        catch (DllNotFoundException)
        {
            StatusText.Text = "bussim.dll が見つかりません";
        }
    }

    private void OnBuildTransfer(object sender, RoutedEventArgs e)
    {
        if (_project == null) return;
        var dlg = new SaveFileDialog
        {
            Filter = "Frame stream (*.bin)|*.bin",
        };
        if (dlg.ShowDialog() != true) return;
        var frames = SequenceFrames.BuildTransfer(_project,
            out uint tcrc, out uint dcrc);
        using (var fs = System.IO.File.Create(dlg.FileName))
            foreach (var f in frames) fs.Write(f, 0, f.Length);
        StatusText.Text =
            $"転送列: {frames.Count} フレーム, 表CRC {tcrc:X8}, データCRC {dcrc:X8}";
    }
}
