using System.Runtime.InteropServices;
using System.Text;
using BusSim.Core.Wire;

namespace BusSim.Core.Native;

/// <summary>
/// bussim.dll（C ABI ラッパ）への P/Invoke 宣言と、
/// 使いやすい形への変換。構造体のレイアウトは
/// native/bussim_native.h と一致させること
/// （サイズは NativeTests で照合する）。
/// </summary>
public static class BussimNative
{
    private const string Lib = "bussim";

    public const int ErrArg = -1;
    public const int ErrCapacity = -2;
    public const int ErrGenerate = -3;
    public const int ErrBuild = -4;
    public const int ErrRun = -5;

    [StructLayout(LayoutKind.Sequential)]
    public struct BsDesc
    {
        public byte SeqId;
        public byte ArbPrio;
        public uint NEvents;
        public ulong BudgetMaxEvents;
        public uint ProgressWindow;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BsGenCfg
    {
        public uint NTargets;
        public uint RepliesPer;
        public uint WordsPerMsg;
        public uint SweepEvery;
        public uint ScanUs;
        public uint SpacingUs;
        public uint SectorPeriodUs;
        public uint HealthPeriodUs;
        public ulong Seed;
        public int Dist; // 0=EMS6, 1=一様
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BsMetrics
    {
        public uint Presents, Ok, Late, Contention, Other, Underrun;
        public long MaxDelay;
        public ulong Served;
        public int AllDone;
        public ulong EndT;
        public uint LogCount;
        public uint ValidateErrors;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BsFinding
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)]
        public byte[] Rule;
        public int Sev; // 0=ERROR 1=WARNING 2=INFO
        public uint EvIndex;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 160)]
        public byte[] Detail;

        public string RuleText => Decode(Rule);
        public string DetailText => Decode(Detail);
        private static string Decode(byte[] b)
        {
            int n = Array.IndexOf(b, (byte)0);
            return Encoding.ASCII.GetString(b, 0, n < 0 ? b.Length : n);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BsValParams
    {
        public uint ResidentEventCap;
        public uint StreamRegionBytes;
        public int StreamingSupported;
        public uint StreamWindowWords;
        public double StreamRateWordsPerUs;
        public uint ProfileSetupUs;
        public uint BackendMinIntervalUs;
        public uint ArmLeadUs;
        public double PeerRateWordsPerUs;
        public uint PeerResponseDelayUs;
        public uint StepUs;
        public uint LateTolUs;
        public uint ScanUs;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct BsValSummary
    {
        public uint NErrors;
        public uint NWarnings;
        public int ModelValid;
        public uint ModelMaxQueue;
        public long ModelMaxDelay;
        public uint ModelLateCount;
        public ulong ModelTotalWait;
    }

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint bs_abi_version();

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern void bs_default_val_params(out BsValParams p);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern ushort bs_crc16(byte[] data, uint len);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern uint bs_crc32(byte[] data, uint len);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern int bs_generate(in BsGenCfg cfg,
        byte[]? recordsOut, uint recordsCapBytes,
        ushort[]? wordsOut, uint wordsCap,
        [Out] BsDesc[]? descsOut,
        out uint nEvents, out uint nWords,
        out uint tableCrc32, out uint dataCrc32);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern int bs_run(byte[] records,
        BsDesc[] descs, uint nDescs,
        ushort[] words, uint nWords,
        ushort regionId, uint generation,
        double rateWordsPerUs, ulong tLimit,
        byte[]? logOut, uint logCapBytes,
        out BsMetrics metrics);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern int bs_validate(byte[] records,
        BsDesc[] descs, uint nDescs, uint totalWords,
        in BsValParams p,
        [Out] BsFinding[]? findings, uint outCap,
        out BsValSummary summary);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    private static extern int bs_check_ssr_bindings(
        [Out] BsFinding[]? findings, uint outCap,
        out BsValSummary summary);

    // ---------- 使いやすい形 ----------

    public static bool IsAvailable
    {
        get
        {
            try { return bs_abi_version() == 0x00010000u; }
            catch (DllNotFoundException) { return false; }
            catch (EntryPointNotFoundException) { return false; }
        }
    }

    public static ushort Crc16(byte[] data) => bs_crc16(data, (uint)data.Length);
    public static uint Crc32(byte[] data) => bs_crc32(data, (uint)data.Length);

    public static BsValParams DefaultValParams()
    {
        bs_default_val_params(out var p);
        return p;
    }

    public sealed class Generated
    {
        public required byte[] Records;
        public required ushort[] Words;
        public required BsDesc[] Descs;
        public required uint TableCrc32;
        public required uint DataCrc32;
    }

    public static Generated Generate(BsGenCfg cfg)
    {
        int rc = bs_generate(in cfg, null, 0, null, 0, null,
            out uint ne, out uint nw, out _, out _);
        if (rc != 0) throw new InvalidOperationException($"bs_generate sizing: {rc}");
        var records = new byte[ne * EventRecord.Size];
        var words = new ushort[nw];
        var descs = new BsDesc[3];
        rc = bs_generate(in cfg, records, (uint)records.Length,
            words, (uint)words.Length, descs,
            out ne, out nw, out uint tcrc, out uint dcrc);
        if (rc != 0) throw new InvalidOperationException($"bs_generate: {rc}");
        return new Generated
        {
            Records = records, Words = words, Descs = descs,
            TableCrc32 = tcrc, DataCrc32 = dcrc,
        };
    }

    public sealed class RunResult
    {
        public required BsMetrics Metrics;
        public required ExecLogRecord[] Log;
    }

    public static RunResult Run(byte[] records, BsDesc[] descs,
        ushort[] words, ushort regionId = 0, uint generation = 1,
        double rateWordsPerUs = 0.14, ulong tLimit = 6000000)
    {
        uint total = 0;
        foreach (var d in descs) total += d.NEvents;
        var logBuf = new byte[total * ExecLogRecord.Size];
        int rc = bs_run(records, descs, (uint)descs.Length,
            words, (uint)words.Length, regionId, generation,
            rateWordsPerUs, tLimit, logBuf, (uint)logBuf.Length,
            out var m);
        if (rc != 0)
            throw new InvalidOperationException(
                rc == ErrBuild ? "bs_run: 表の構築に失敗（CRC照合等）"
                               : $"bs_run: {rc}");
        var log = new ExecLogRecord[m.LogCount];
        for (int i = 0; i < log.Length; i++)
            log[i] = ExecLogRecord.Unpack(
                logBuf.AsSpan(i * ExecLogRecord.Size, ExecLogRecord.Size));
        return new RunResult { Metrics = m, Log = log };
    }

    public static (BsFinding[] Findings, BsValSummary Summary) Validate(
        byte[] records, BsDesc[] descs, uint totalWords, BsValParams p,
        uint cap = 256)
    {
        var finds = new BsFinding[cap];
        int nf = bs_validate(records, descs, (uint)descs.Length,
            totalWords, in p, finds, cap, out var sum);
        if (nf < 0) throw new InvalidOperationException($"bs_validate: {nf}");
        Array.Resize(ref finds, Math.Min(nf, (int)cap));
        return (finds, sum);
    }

    public static (BsFinding[] Findings, BsValSummary Summary)
        CheckSsrBindings(uint cap = 64)
    {
        var finds = new BsFinding[cap];
        int nf = bs_check_ssr_bindings(finds, cap, out var sum);
        if (nf < 0) throw new InvalidOperationException($"bs_check_ssr_bindings: {nf}");
        Array.Resize(ref finds, Math.Min(nf, (int)cap));
        return (finds, sum);
    }
}
