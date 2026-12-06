using System.Buffers.Binary;
using System.Net;
using System.Net.Sockets;
using BusSim.Core.Wire;
using Xunit;

namespace BusSim.Core.Tests;

/// <summary>
/// DeviceClient のループバック試験。相手側は試験内の UDP
/// エンドポイントが模す（実機ではない）。実機との通信は
/// 実機試験の範囲であり、本試験はフレームの送受信と
/// EXECLOG の組立だけを担保する。
/// </summary>
public class DeviceClientTests
{
    private static byte[] RecordBytes(uint evId)
    {
        var b = new byte[ExecLogRecord.Size];
        BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(0), evId);
        b[4] = 1;   // SeqId
        return b;
    }

    [Fact]
    public async Task SendAndReceiveExecLog()
    {
        using var fake = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
        int port = ((IPEndPoint)fake.Client.LocalEndPoint!).Port;
        var received = new List<byte[]>();

        var server = Task.Run(async () =>
        {
            IPEndPoint? clientEp = null;
            for (int i = 0; i < 2; i++)
            {
                var r = await fake.ReceiveAsync();
                received.Add(r.Buffer);
                clientEp = r.RemoteEndPoint;
            }
            var payload = new byte[6 + ExecLogRecord.Size * 2];
            BinaryPrimitives.WriteUInt32LittleEndian(payload.AsSpan(0), 0);
            BinaryPrimitives.WriteUInt16LittleEndian(payload.AsSpan(4), 2);
            RecordBytes(100).CopyTo(payload.AsSpan(6));
            RecordBytes(101).CopyTo(payload.AsSpan(6 + ExecLogRecord.Size));
            await fake.SendAsync(
                FrameCodec.Build(FrameCodec.TypeExecLog, payload), clientEp!);
            var term = new byte[6];
            BinaryPrimitives.WriteUInt32LittleEndian(term.AsSpan(0), 2);
            BinaryPrimitives.WriteUInt16LittleEndian(term.AsSpan(4), 0);
            await fake.SendAsync(
                FrameCodec.Build(FrameCodec.TypeExecLog, term), clientEp!);
        });

        using var client = new DeviceClient("127.0.0.1", port);
        var f1 = FrameCodec.Build(FrameCodec.TypeSeq,
                                  new byte[] { FrameCodec.SubBegin, 1, 2, 3 });
        var f2 = FrameCodec.Build(FrameCodec.TypeSeq,
                                  new byte[] { FrameCodec.SubEnd, 4, 5 });
        await client.SendFramesAsync(new[] { f1, f2 });
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(10));
        var (records, completed) = await client.ReceiveExecLogAsync(cts.Token);
        await server;

        Assert.Equal(2, received.Count);
        Assert.True(completed);
        Assert.Equal(2, records.Count);
        Assert.Equal(100u, records[0].EvId);
        Assert.Equal(101u, records[1].EvId);
    }

    [Fact]
    public async Task ReceiveExecLogWithSummary()
    {
        using var fake = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
        int port = ((IPEndPoint)fake.Client.LocalEndPoint!).Port;

        var server = Task.Run(async () =>
        {
            var r = await fake.ReceiveAsync();
            var clientEp = r.RemoteEndPoint;
            var payload = new byte[6 + ExecLogRecord.Size];
            BinaryPrimitives.WriteUInt32LittleEndian(payload.AsSpan(0), 0);
            BinaryPrimitives.WriteUInt16LittleEndian(payload.AsSpan(4), 1);
            RecordBytes(100).CopyTo(payload.AsSpan(6));
            await fake.SendAsync(
                FrameCodec.Build(FrameCodec.TypeExecLog, payload), clientEp!);
            var term = new byte[6];
            BinaryPrimitives.WriteUInt32LittleEndian(term.AsSpan(0), 1);
            BinaryPrimitives.WriteUInt16LittleEndian(term.AsSpan(4), 0);
            await fake.SendAsync(
                FrameCodec.Build(FrameCodec.TypeExecLog, term), clientEp!);
            // 集計（148バイト）：total=1, abnormal=1, dropped=3, tier3
            var sum = new byte[LogSummary.Size];
            BinaryPrimitives.WriteUInt32LittleEndian(sum.AsSpan(0), 1);
            BinaryPrimitives.WriteUInt32LittleEndian(sum.AsSpan(4), 1);
            BinaryPrimitives.WriteInt64LittleEndian(sum.AsSpan(8), 270);
            BinaryPrimitives.WriteUInt32LittleEndian(sum.AsSpan(52), 3);
            sum[140] = 2;   // tier3
            await fake.SendAsync(
                FrameCodec.Build(FrameCodec.TypeLogSummary, sum), clientEp!);
        });

        using var client = new DeviceClient("127.0.0.1", port);
        await client.SendFramesAsync(new[]
        {
            FrameCodec.Build(FrameCodec.TypeSeq,
                             new byte[] { FrameCodec.SubBegin }),
        });
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(10));
        var (records, completed, summary) =
            await client.ReceiveExecLogWithSummaryAsync(cts.Token);
        await server;

        Assert.True(completed);
        Assert.Single(records);
        Assert.NotNull(summary);
        Assert.Equal(1u, summary!.Value.Total);
        Assert.Equal(1u, summary.Value.AbnormalTotal);
        Assert.Equal(270, summary.Value.MaxDelay);
        Assert.Equal(3u, summary.Value.AbnormalDetailDropped);
        Assert.True(summary.Value.Tier3Mode);
        Assert.True(summary.Value.EvidenceInsufficient);
    }

    [Fact]
    public async Task StopFrameHasStopType()
    {
        using var fake = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
        int port = ((IPEndPoint)fake.Client.LocalEndPoint!).Port;
        var server = fake.ReceiveAsync();
        using var client = new DeviceClient("127.0.0.1", port);
        await client.SendStopAsync();
        var r = await server;
        Assert.True(FrameCodec.TryParse(r.Buffer, out var type, out _, out _));
        Assert.Equal(FrameCodec.TypeStop, type);
    }
}
