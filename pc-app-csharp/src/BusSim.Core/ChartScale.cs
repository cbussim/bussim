namespace BusSim.Core;

/// <summary>
/// タイミングチャートの時刻⇔画素の変換と、目盛り間隔の
/// 選択（表示専用の純粋計算。モデルの保存形式には影響しない）。
/// originUs は表示左端の時刻、usPerPixel は拡大率。
/// </summary>
public static class ChartScale
{
    /// <summary>時刻（µs）を X 座標へ変換する。</summary>
    public static double XFromTime(double timeUs, double originUs,
                                   double usPerPixel)
        => (timeUs - originUs) / usPerPixel;

    /// <summary>X 座標を時刻（µs）へ変換する。負値は 0 に丸める。</summary>
    public static ulong TimeFromX(double x, double originUs,
                                  double usPerPixel)
    {
        double t = originUs + x * usPerPixel;
        if (t <= 0) return 0;
        return (ulong)Math.Round(t);
    }

    /// <summary>
    /// 目盛り間隔（µs）を 1・2・5×10^n から選ぶ。
    /// 目標の画素間隔（targetPx）に最も近い、粗すぎない間隔を返す。
    /// </summary>
    public static double NiceStepUs(double usPerPixel, double targetPx)
    {
        double want = usPerPixel * targetPx; // 目標間隔（µs）
        double pow = Math.Pow(10, Math.Floor(Math.Log10(want)));
        foreach (double m in new[] { 1.0, 2.0, 5.0, 10.0 })
        {
            double step = m * pow;
            if (step >= want) return step;
        }
        return 10 * pow;
    }

    /// <summary>ズーム後の拡大率を範囲内に収める。</summary>
    public static double ClampUsPerPixel(double usPerPixel)
        => Math.Min(1e6, Math.Max(0.001, usPerPixel));
}

/// <summary>目盛りラベルの書式（目盛り間隔に応じて小数桁を決める）。</summary>
public static class ChartTickLabel
{
    /// <summary>
    /// 目盛り間隔（µs）から表示小数桁数を決める。間隔が
    /// 1・2・5×10^n のため、桁数は -floor(log10(step)) で足りる
    /// （例：間隔1→0桁、0.5→1桁、0.1→1桁、0.05→2桁）。
    /// </summary>
    public static int Decimals(double stepUs)
    {
        if (stepUs >= 1) return 0;
        int d = (int)Math.Ceiling(-Math.Log10(stepUs));
        return Math.Min(6, Math.Max(1, d));
    }

    /// <summary>
    /// 目盛りラベルを整形する。隣接目盛りが必ず区別できる
    /// 桁数で返す（整数書式で丸めて重複させる不具合の対策）。
    /// </summary>
    public static string Format(double t, double stepUs)
        => t.ToString($"N{Decimals(stepUs)}",
                      System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>単位表示（時刻 (µs)）のために予約する右端の幅（px）。</summary>
    public const double UnitReservePx = 68;

    /// <summary>
    /// 目盛りラベルが右端の単位表示と重ならないかを判定する。
    /// ラベルは線の位置から左へ 12 px の位置に左寄せで描かれ、
    /// 幅は 9 pt で 1 文字あたり約 5.4 px と見積もる。
    /// グリッド線そのものはこの判定の対象外（線は右端まで描く）。
    /// </summary>
    public static bool LabelVisible(string text, double x, double plotWidth)
    {
        double labelRight = x - 12 + text.Length * 5.4;
        return labelRight <= plotWidth - UnitReservePx;
    }
}
