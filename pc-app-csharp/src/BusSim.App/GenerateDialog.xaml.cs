using System.Windows;
using System.Windows.Controls;
using BusSim.Core.Native;

namespace BusSim.App;

/// <summary>
/// シーケンス生成パラメータの入力ダイアログ。
/// BussimNative.BsGenCfg への変換だけを行い、生成そのものは
/// 呼び出し側（MainWindow）が行う。
/// </summary>
public partial class GenerateDialog : Window
{
    public BussimNative.BsGenCfg Config { get; private set; }

    public GenerateDialog()
    {
        InitializeComponent();
    }

    private bool TryUInt(TextBox tb, string name, out uint v)
    {
        if (uint.TryParse(tb.Text, out v)) return true;
        ErrorText.Text = $"{name} は 0 以上の整数で入力してください";
        tb.Focus();
        return false;
    }

    private void OnOk(object sender, RoutedEventArgs e)
    {
        if (!TryUInt(TbNTargets, "対象数", out var nTargets)) return;
        if (!TryUInt(TbRepliesPer, "1対象の応答数", out var replies)) return;
        if (!TryUInt(TbWordsPerMsg, "1応答の語数", out var words)) return;
        if (!TryUInt(TbSweepEvery, "スイープ間引き", out var sweep)) return;
        if (!TryUInt(TbScanUs, "スキャン周期", out var scan)) return;
        if (!TryUInt(TbSpacingUs, "間隔", out var spacing)) return;
        if (!TryUInt(TbSectorPeriodUs, "セクタ周期", out var sector)) return;
        if (!TryUInt(TbHealthPeriodUs, "ヘルス周期", out var health)) return;
        if (!ulong.TryParse(TbSeed.Text, out var seed))
        {
            ErrorText.Text = "種 は 0 以上の整数で入力してください";
            TbSeed.Focus();
            return;
        }
        Config = new BussimNative.BsGenCfg
        {
            NTargets = nTargets, RepliesPer = replies,
            WordsPerMsg = words, SweepEvery = sweep,
            ScanUs = scan, SpacingUs = spacing,
            SectorPeriodUs = sector, HealthPeriodUs = health,
            Seed = seed, Dist = CbDist.SelectedIndex,
        };
        DialogResult = true;
    }
}
