// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
using System.Text.Json;

namespace S2Arm.Launcher.Protocol;

/// <summary>
/// 安卓出包结果页的选法（成功页、装机失败页；同 Mac launchers/macos/frontend/Sources/NX2Apple/AndroidResult.swift）。安卓结果单独一种写法，
/// 不复用 iPhone 的「导出…」/ 签名那一套：每款是手机上一个独立 App（包名 org.s2arm.game.t&lt;程序号小写&gt;），包是 APK 加单独的游戏资源，
/// 只能由启动器经 USB 调试装。文案都在共享体验表 launcher.items（export.done.android.* / export.fail.android.*）。
/// </summary>
public static class AndroidResult
{
    /// <summary>装机失败码（作业层 pack/targets/android/adapter.py：只在请求带 installSerial、且确实是装机那步失败时出）</summary>
    public const string InstallFailedCode = "android_install_failed";
    private static readonly string[] Reasons = ["rejected", "unauthorized", "offline", "storage", "signature", "other"];

    /// <summary>这一步是不是安卓（编排作业 step.platform）</summary>
    public static bool IsAndroid(string? platform) => platform == "android";

    /// <summary>状态行「· 平台」用哪个名字：安卓写安卓，其余照旧 iPhone / iPad</summary>
    public static string PlatformKey(string? platform) => IsAndroid(platform) ? "export.platform.android" : "export.platform.ios";

    /// <summary>「复制错误摘要」按哪个作业取记录：安卓 = android（pack/jobs/android_export.py），其余照旧 ipa</summary>
    public static string ReportOperation(string? platform) => IsAndroid(platform) ? "android" : "ipa";

    /// <summary>成功页副标题：装上了 →「已装到你的安卓手机」（认得出型号就带型号）；没装 →「安卓包出好了」</summary>
    public static (string Key, string? Model) Subtitle(string? installedSerial, IEnumerable<(string Serial, string Model)> phones)
    {
        if (string.IsNullOrEmpty(installedSerial)) return ("export.done.android.built", null);
        var model = phones.FirstOrDefault(p => p.Serial == installedSerial).Model;
        return string.IsNullOrEmpty(model) ? ("export.done.android.installed", null) : ("export.done.android.installedModel", model);
    }

    /// <summary>装机失败页按 facts.reason 给的下一步；没有 reason（作业层没给 facts）或认不出按 other</summary>
    public static string ReasonKey(string? reason) => "export.fail.android.reason." + (Reasons.Contains(reason) ? reason : "other");

    /// <summary>失败诊断里最后一条 error 的机读事实 facts.reason / facts.serial / facts.apk（pack/jobs/core.py describe_failure 带进诊断）；没有为 null</summary>
    public static (string? Reason, string? Serial, string? Apk) InstallFacts(JsonElement diagnostics)
    {
        if (diagnostics.ValueKind != JsonValueKind.Array) return (null, null, null);
        JsonElement? facts = null;
        foreach (var d in diagnostics.EnumerateArray())
            if (d.ValueKind == JsonValueKind.Object && d.TryGetProperty("severity", out var s) && s.ValueKind == JsonValueKind.String && s.GetString() == "error")
                facts = d.TryGetProperty("facts", out var f) && f.ValueKind == JsonValueKind.Object ? f : null;
        if (facts is not { } x) return (null, null, null);
        static string? Text(JsonElement e, string k) => e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String && v.GetString() is { Length: > 0 } t ? t : null;
        return (Text(x, "reason"), Text(x, "serial"), Text(x, "apk"));
    }

    /// <summary>装机失败页「APK 在哪」：作业层 facts.apk（本次出包开始后写出的最新 game.apk 绝对路径）非空就直接用；
    /// 为 null / 没这个字段时退回按出包目录找（LatestApk）；再找不到 null（页面写「在游戏库的 Android 文件夹里」）</summary>
    public static string? FailedApk(string? factsApk, string? library, string? gameId) =>
        string.IsNullOrEmpty(factsApk) ? LatestApk(library, gameId) : factsApk;

    /// <summary>装机失败时 APK 在哪（退路）：失败结果没给 facts.apk 时，按出包目录（&lt;游戏库&gt;/Android/&lt;程序号&gt;/android-releases/&lt;随机目录&gt;/game.apk，
    /// pack/targets/android/adapter.py 的 out、package.py 的 releases）找最新的一份；找不到 null</summary>
    public static string? LatestApk(string? library, string? gameId)
    {
        if (string.IsNullOrEmpty(library) || string.IsNullOrEmpty(gameId)) return null;
        var releases = Path.Combine(library, "Android", gameId, "android-releases");
        try
        {
            return Directory.Exists(releases)
                ? Directory.EnumerateDirectories(releases).Select(d => Path.Combine(d, "game.apk")).Where(File.Exists)
                    .OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault()
                : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }
}
