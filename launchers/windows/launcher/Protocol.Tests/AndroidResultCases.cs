// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
using System.Text.Json;
using S2Arm.Launcher.Protocol;

// 安卓出包结果页的选法（AndroidResult）：期望值按作业层接口手写（pack/targets/android/adapter.py 成功结果、android_install_failed 的 facts），不跑被测实现推导。
public static class AndroidResultCases
{
    private static JsonElement Json(string text) => JsonDocument.Parse(text).RootElement.Clone();

    public static void Run(Action<bool, string> check)
    {
        // 成功结局：安卓三个字段读得到；iPhone 结局这三个为 null
        var ended = ExportStream.Read(Json("""
{"type":"stepEnded","state":"running","step":{"gameId":"G1","platform":"android","task":"exp-1-1","index":1,"count":1},
 "outcome":{"state":"completed","message":"","outputPath":"D:\\lib\\Android\\G1\\android-releases\\r1","apk":"D:\\lib\\Android\\G1\\android-releases\\r1\\game.apk","outputBytes":5368709120,"installedSerial":"10AF4N00TA002NC"}}
"""));
        check(ended is ExportStream.Ended { Outcome: { Apk: "D:\\lib\\Android\\G1\\android-releases\\r1\\game.apk", OutputBytes: 5368709120, InstalledSerial: "10AF4N00TA002NC" } }, "android: stepEnded apk / outputBytes / installedSerial");
        var ios = ExportStream.Read(Json("""{"type":"stepEnded","step":{"gameId":"G1","platform":"iphone"},"outcome":{"state":"completed","message":"","ipa":"D:\\x.ipa"}}"""));
        check(ios is ExportStream.Ended { Outcome: { Apk: null, OutputBytes: null, InstalledSerial: null } }, "android: iPhone outcome has no android fields");

        // 页面分支：安卓 / 别的平台
        check(AndroidResult.IsAndroid("android") && !AndroidResult.IsAndroid("iphone") && !AndroidResult.IsAndroid(null), "android: branch only for platform android");
        check(AndroidResult.PlatformKey("android") == "export.platform.android" && AndroidResult.PlatformKey("iphone") == "export.platform.ios" && AndroidResult.PlatformKey(null) == "export.platform.ios",
            "android: status row platform name");
        check(AndroidResult.ReportOperation("android") == "android" && AndroidResult.ReportOperation("iphone") == "ipa", "android: copy-report operation");

        // 副标题：装上了带型号 / 认不出型号 / 没装
        (string, string)[] phones = [("10AF4N00TA002NC", "Pixel 9"), ("R5CW", "")];
        check(AndroidResult.Subtitle("10AF4N00TA002NC", phones) == ("export.done.android.installedModel", "Pixel 9"), "android: installed with model");
        check(AndroidResult.Subtitle("R5CW", phones) == ("export.done.android.installed", null), "android: installed, empty model");
        check(AndroidResult.Subtitle("GONE", phones) == ("export.done.android.installed", null), "android: installed, phone no longer listed");
        check(AndroidResult.Subtitle(null, phones) == ("export.done.android.built", null) && AndroidResult.Subtitle("", phones) == ("export.done.android.built", null), "android: not installed");

        // 装机失败：每个 reason 各自一句；认不出 / 没给按 other
        foreach (var r in new[] { "rejected", "unauthorized", "offline", "storage", "signature", "other" })
            check(AndroidResult.ReasonKey(r) == "export.fail.android.reason." + r, "android: reason " + r);
        check(AndroidResult.ReasonKey("bogus") == "export.fail.android.reason.other" && AndroidResult.ReasonKey(null) == "export.fail.android.reason.other", "android: unknown / missing reason → other");

        // facts 从子作业终态诊断里取：最后一条 error 的 facts；前面的警告不算
        var diags = Json("""
[{"code":"x_warn","severity":"warning","facts":{"reason":"storage","serial":"OLD"}},
 {"code":"android_install_failed","severity":"error","summary":"安卓包已出好，装到手机没成功。","facts":{"reason":"signature","serial":"10AF4N00TA002NC","apk":"D:\\lib\\Android\\G1\\android-releases\\r9\\game.apk"}}]
""");
        check(AndroidResult.InstallFacts(diags) == ("signature", "10AF4N00TA002NC", "D:\\lib\\Android\\G1\\android-releases\\r9\\game.apk"), "android: facts from the last error diagnostic");
        check(AndroidResult.InstallFacts(Json("""[{"code":"android_install_failed","severity":"error","facts":{"reason":"offline","serial":"S","apk":null}}]""")) == ("offline", "S", null), "android: facts.apk null → null");
        check(AndroidResult.InstallFacts(Json("""[{"code":"job_failed","severity":"error"}]""")) == (null, null, null), "android: no facts → nulls");
        check(AndroidResult.InstallFacts(default) == (null, null, null), "android: no diagnostics → nulls");

        // APK 在哪：<库>/Android/<程序号>/android-releases/<随机>/game.apk，取最新的一份；没有 → null
        var lib = Path.Combine(Path.GetTempPath(), "s2a-apk-" + Guid.NewGuid().ToString("N"));
        try
        {
            check(AndroidResult.LatestApk(lib, "G1") is null, "android: no releases → null");
            string Make(string dir, DateTime when)
            {
                var d = Path.Combine(lib, "Android", "G1", "android-releases", dir);
                Directory.CreateDirectory(d);
                var f = Path.Combine(d, "game.apk"); File.WriteAllText(f, "x"); File.SetLastWriteTimeUtc(f, when);
                return f;
            }
            Make("old", new DateTime(2026, 12, 1, 0, 0, 0, DateTimeKind.Utc));
            var newest = Make("new", new DateTime(2026, 12, 4, 0, 0, 0, DateTimeKind.Utc));
            Directory.CreateDirectory(Path.Combine(lib, "Android", "G1", "android-releases", "empty"));
            check(AndroidResult.LatestApk(lib, "G1") == newest, "android: newest release APK");
            check(AndroidResult.LatestApk(lib, "G2") is null && AndroidResult.LatestApk("", "G1") is null, "android: other game / no library → null");
            // facts.apk 优先于按目录找；为 null / 空时退回目录；都没有 → null
            const string fromJob = "D:\\lib\\Android\\G1\\android-releases\\r9\\game.apk";
            check(AndroidResult.FailedApk(fromJob, lib, "G1") == fromJob, "android: facts.apk wins over the folder guess");
            check(AndroidResult.FailedApk(null, lib, "G1") == newest && AndroidResult.FailedApk("", lib, "G1") == newest, "android: no facts.apk → folder guess");
            check(AndroidResult.FailedApk(null, lib, "G2") is null, "android: neither → null");
        }
        finally { try { Directory.Delete(lib, true); } catch (IOException) { } }

        // 结构：安卓成功 / 装机失败那两段里没有 iPhone 的「导出…」、签名、Impactor（读 App 源码，只拷不编）
        var src = File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "AppSource", "ExportPages.cs"));
        string Between(string from, string to) { var a = src.IndexOf(from, StringComparison.Ordinal); var b = a < 0 ? -1 : src.IndexOf(to, a, StringComparison.Ordinal); return a < 0 || b < 0 ? "" : src[a..b]; }
        var success = Between("if (android)\n            {\n                // 安卓主按钮", "else\n            {\n            // 主按钮只有「导出…」");
        var failure = Between("if (AndroidResult.IsAndroid(packPlatform) && packFailureCode == AndroidResult.InstallFailedCode)", "var retry = Action(\"progress.again\"");
        var howto = Between("private Control AndroidNext()", "private void ReinstallAndroid(");
        check(success.Length > 0 && failure.Length > 0 && howto.Length > 0, "android: success / failure / how-to blocks found in ExportPages.cs");
        foreach (var bad in new[] { "library.hero.export", "OpenExport", "export.run.view", "Impactor", "sign", "progress.again", "reveal_ipa", "trust" })
            check(!(success + failure + howto).Contains(bad, StringComparison.OrdinalIgnoreCase), "android: no iOS flow in the android result blocks (" + bad + ")");
    }
}
