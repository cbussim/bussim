using System.Buffers.Binary;
using System.Net;
using System.Net.Sockets;

namespace BusSim.Core.Wire;

/// <summary>
/// 実機（模擬RA8D）との UDP 通信クライアント（2026-11-15 追加）。
///
/// 役割分担：
///  - 転送列の構築は SequenceFrames（既存）が担い、本クラスは
///    「同じソケットで送受信する」ことだけを担う。装置側は
///    EXECLOG の送信先を SEQ BEGIN の送信元に固定するため、
///    送信と受信でソケットを分けてはならない。
///  - ポートの既定値 5000 は装置側シムの SHIM_UDP_PORT と同じ
///    仮置き値である。プロトコル自体はポートを定めていないため、
///    実機接続時は両側で一致させること（旧欠陥 F-01：GUI 50001 と
///    ファーム 5000 の不一致の再発防止）。
///
/// 本クラスはホスト模擬（ネイティブDLL）とは独立しており、
/// 呼び出し側が「実機実行」と「ホスト模擬」を明示的に選ぶ。
/// </summary>
public sealed class DeviceClient : IDisposable
{
    public const int DefaultPort = 5000;

    private readonly UdpClient _udp;
    private readonly IPEndPoint _device;

    public DeviceClient(string host, int port = DefaultPort)
    {
        _device = new IPEndPoint(IPAddress.Parse(host), port);
        _udp = new UdpClient();
        _udp.Connect(_device);
    }

    /// <summary>転送列（SEQ群。末尾の START は含まない前提でも、
    /// 含んでいてもそのまま送る）を順に送信する。</summary>
    public async Task SendFramesAsync(IEnumerable<byte[]> frames,
                                      CancellationToken ct = default)
    {
        foreach (var f in frames)
            await _udp.SendAsync(f, ct);
    }

    /// <summary>START フレーム単体を送信する（表 CRC の提示）。</summary>
    public async Task SendStartAsync(uint tableCrc, uint dataCrc,
                                     CancellationToken ct = default)
    {
        var payload = new byte[8];
        BinaryPrimitives.WriteUInt32LittleEndian(payload.AsSpan(0), tableCrc);
        BinaryPrimitives.WriteUInt32LittleEndian(payload.AsSpan(4), dataCrc);
        await _udp.SendAsync(FrameCodec.Build(FrameCodec.TypeStart, payload), ct);
    }

    /// <summary>STOP フレームを送信する。実行中でも受理される
    /// 唯一のフレーム（アプリ核の仕様）。</summary>
    public async Task SendStopAsync(CancellationToken ct = default)
    {
        await _udp.SendAsync(
            FrameCodec.Build(FrameCodec.TypeStop, ReadOnlySpan<byte>.Empty), ct);
    }

    /// <summary>1データグラムから EXECLOG 記録を取り出す
    /// （Span は非同期メソッドを跨げないため同期ヘルパに分離）。
    /// 集計フレーム（0x37）が混ざっていれば summary にも取り出す。</summary>
    private static bool ParseExecLogDatagram(
        byte[] datagram, Dictionary<uint, ExecLogRecord> byIndex,
        out uint terminatorTotal, ref LogSummary? summary)
    {
        terminatorTotal = uint.MaxValue;
        var span = datagram.AsSpan();
        bool terminated = false;
        while (span.Length > 0 &&
               FrameCodec.TryParse(span, out var type, out var payload,
                                   out int consumed))
        {
            span = span.Slice(consumed);
            if (type == FrameCodec.TypeLogSummary &&
                payload.Length >= LogSummary.Size)
            {
                summary = LogSummary.Unpack(payload);
                continue;
            }
            if (type != FrameCodec.TypeExecLog || payload.Length < 6)
                continue;
            uint idx = BinaryPrimitives.ReadUInt32LittleEndian(payload);
            ushort cnt = BinaryPrimitives.ReadUInt16LittleEndian(payload.Slice(4));
            if (cnt == 0) { terminatorTotal = idx; terminated = true; break; }
            for (int i = 0; i < cnt; i++)
            {
                int off = 6 + i * ExecLogRecord.Size;
                if (off + ExecLogRecord.Size > payload.Length) break;
                byIndex[idx + (uint)i] =
                    ExecLogRecord.Unpack(payload.Slice(off));
            }
        }
        return terminated;
    }

    /// <summary>
    /// EXECLOG を受信し、終端（件数0＝総件数をインデクスに持つ）
    /// まで集めてインデクス順に返す。装置は記録をインデクス付きで
    /// 送るため、到着順に依存しない。タイムアウト時は受信済み分を
    /// 返し、完了したかどうかを completed で示す。
    /// </summary>
    public async Task<(List<ExecLogRecord> Records, bool Completed)>
        ReceiveExecLogAsync(CancellationToken ct = default)
    {
        var (records, completed, _) =
            await ReceiveExecLogWithSummaryAsync(ct);
        return (records, completed);
    }

    /// <summary>
    /// EXECLOG に加えて集計（0x37）も受け取る。集計は終端の直後に
    /// 届くため、終端後も短時間（2秒）だけ待ち受ける。旧版
    /// ファームは集計を送らないため、その場合は Summary が
    /// null のまま戻る（異常ではない）。
    /// </summary>
    public async Task<(List<ExecLogRecord> Records, bool Completed,
                       LogSummary? Summary)>
        ReceiveExecLogWithSummaryAsync(CancellationToken ct = default)
    {
        var byIndex = new Dictionary<uint, ExecLogRecord>();
        LogSummary? summary = null;
        uint total = uint.MaxValue;
        while (!ct.IsCancellationRequested)
        {
            UdpReceiveResult r;
            try
            {
                r = await _udp.ReceiveAsync(ct);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            if (ParseExecLogDatagram(r.Buffer, byIndex, out uint term,
                                     ref summary))
            {
                total = term;
                break;
            }
        }
        if (total != uint.MaxValue && summary == null &&
            !ct.IsCancellationRequested)
        {
            using var grace = new CancellationTokenSource(
                TimeSpan.FromSeconds(2));
            using var linked = CancellationTokenSource.CreateLinkedTokenSource(
                ct, grace.Token);
            while (!linked.IsCancellationRequested)
            {
                UdpReceiveResult r;
                try
                {
                    r = await _udp.ReceiveAsync(linked.Token);
                }
                catch (OperationCanceledException)
                {
                    break;
                }
                ParseExecLogDatagram(r.Buffer, byIndex, out _,
                                     ref summary);
                if (summary != null) break;
            }
        }
        var list = new List<ExecLogRecord>();
        if (total != uint.MaxValue)
        {
            for (uint i = 0; i < total; i++)
                if (byIndex.TryGetValue(i, out var rec)) list.Add(rec);
            return (list, list.Count == (int)total, summary);
        }
        foreach (var kv in byIndex.OrderBy(kv => kv.Key)) list.Add(kv.Value);
        return (list, false, summary);
    }

    public void Dispose() => _udp.Dispose();
}
