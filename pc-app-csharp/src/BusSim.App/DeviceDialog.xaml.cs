using System.Net;
using System.Windows;
using System.Windows.Controls;
using BusSim.Core.Wire;

namespace BusSim.App;

/// <summary>
/// 実機接続パラメータの入力ダイアログ（WPF DeviceClient 連携
/// 実装仕様 2026-11-15 §2-2）。入力値の検証と保持だけを行い、
/// 送受信そのものは呼び出し側（MainWindow.OnRunDevice）が
/// CLI device モードと同一手順で行う。
/// </summary>
public partial class DeviceDialog : Window
{
    public string Host { get; private set; } = "";
    public int Port { get; private set; } = DeviceClient.DefaultPort;
    public int TimeoutSec { get; private set; } = 30;

    public DeviceDialog()
    {
        InitializeComponent();
    }

    private void OnOk(object sender, RoutedEventArgs e)
    {
        string host = TbHost.Text.Trim();
        if (!IPAddress.TryParse(host, out _))
        {
            ErrorText.Text = "ホスト は IP アドレスで入力してください";
            TbHost.Focus();
            return;
        }
        if (!int.TryParse(TbPort.Text, out int port) ||
            port < 1 || port > 65535)
        {
            ErrorText.Text = "ポート は 1〜65535 の整数で入力してください";
            TbPort.Focus();
            return;
        }
        if (!int.TryParse(TbTimeout.Text, out int timeout) || timeout <= 0)
        {
            ErrorText.Text = "タイムアウト は 1 以上の整数（秒）で入力してください";
            TbTimeout.Focus();
            return;
        }
        Host = host;
        Port = port;
        TimeoutSec = timeout;
        DialogResult = true;
    }
}
