// S2Arm（不是上游文件）：安卓出包结果页的选法（成功页、装机失败页）。安卓结果单独一种写法，不复用 Mac / iPhone 的：
// 安卓每款是手机上一个独立 App（包名 org.s2arm.game.t<程序号小写>），包是 APK 加单独的游戏资源，只能由启动器经 USB 调试装，
// 不走 iOS 签名 / 描述文件那一套。文案都在共享体验表 launcher.items（export.done.android.* / export.fail.android.*）。
import Foundation
import S2ArmAppleAdapter

enum AndroidResult {
    /// 装机失败码（作业层 pack/targets/android/adapter.py：只在请求带 installSerial、且确实是装机那步失败时出；出包本身失败的照旧原码）
    static let installFailedCode = "android_install_failed"
    /// 作业层 facts.reason 的取值；认不出的按 other
    static let reasons = ["rejected", "unauthorized", "offline", "storage", "signature", "other"]

    /// 成功页副标题：装上了 →「已装到你的安卓手机」（认得出型号就带型号）；没装 →「安卓包出好了」。返回（文案键, 型号）
    static func subtitle(installedSerial: String?, phones: [[String: Any]]) -> (id: String, model: String?) {
        guard let serial = installedSerial, !serial.isEmpty else { return ("done.android.built", nil) }
        let model = phones.first { ($0["serial"] as? String) == serial }?["model"] as? String
        return model.map { $0.isEmpty ? ("done.android.installed", nil) : ("done.android.installedModel", $0) } ?? ("done.android.installed", nil)
    }

    /// 装机失败页按 facts.reason 给的下一步（文案键，不带 export. 前缀）；没有 reason（作业层没给 facts）也按 other
    static func reasonKey(_ reason: String?) -> String {
        "fail.android.reason." + (reasons.contains(reason ?? "") ? reason! : "other")
    }

    /// 装机失败页「APK 在哪」：作业层 facts.apk（本次出包开始后写出的最新 game.apk 绝对路径）非空就直接用它；
    /// 为 null / 没这个字段时退回按出包目录找（latestApk）；再找不到 nil（页面写「在游戏库的 Android 文件夹里」）
    static func failedApk(factsApk: String?, library: String, gameId: String) -> String? {
        if let apk = factsApk, !apk.isEmpty { return apk }
        return latestApk(library: library, gameId: gameId)
    }

    /// 装机失败时 APK 在哪（退路）：失败结果没给 facts.apk 时，按出包目录（<游戏库>/Android/<程序号>/android-releases/<随机目录>/game.apk，
    /// pack/targets/android/adapter.py 的 out、package.py 的 releases）找最新的一份；找不到 nil
    static func latestApk(library: String, gameId: String) -> String? {
        guard !library.isEmpty, !gameId.isEmpty else { return nil }
        let releases = URL(fileURLWithPath: library).appendingPathComponent("Android").appendingPathComponent(gameId).appendingPathComponent("android-releases")
        let fm = FileManager.default
        let dirs = (try? fm.contentsOfDirectory(at: releases, includingPropertiesForKeys: [.contentModificationDateKey], options: [.skipsHiddenFiles])) ?? []
        let apks = dirs.map { $0.appendingPathComponent("game.apk") }.filter { fm.fileExists(atPath: $0.path) }
        func date(_ u: URL) -> Date { ((try? fm.attributesOfItem(atPath: u.path))?[.modificationDate] as? Date) ?? .distantPast }
        return apks.max { date($0) < date($1) }?.path
    }
}

extension ExportSessionView {
    /// 成功页底栏 / 平台卡的主动作：iPhone「导出…」、Apple TV「装到 Apple TV」、安卓「在访达中显示 APK」、Mac「开始游戏」
    enum PrimaryAction: Equatable { case exportIOS, installAppleTV, revealApk, play }

    static func primaryAction(_ platform: ExportPlatform) -> PrimaryAction {
        switch platform {
        case .ios: return .exportIOS
        case .tvos: return .installAppleTV
        case .android: return .revealApk
        case .mac, .ohos: return .play
        }
    }

    /// 成功页副标题选哪种写法（有 iPhone 先写 iPhone，再 Apple TV，再 Mac；只有安卓成了才写安卓）。安卓返回 nil：由 AndroidResult.subtitle 按装没装上写
    static func subtitleID(_ succeeded: [ExportPlatform]) -> String? {
        if succeeded.contains(.ios) { return "done.ios" }
        if succeeded.contains(.tvos) { return "done.tvos" }
        if succeeded.contains(.mac) { return "done.mac" }
        return succeeded.contains(.android) ? nil : "done.mac"
    }

    /// 「复制错误摘要」按哪个作业取记录：Mac = build，安卓 = android（作业层 pack/jobs/android_export.py），其余 = ipa
    static func reportOperation(_ platform: ExportPlatform) -> String {
        switch platform {
        case .mac: return "build"
        case .android: return "android"
        default: return "ipa"
        }
    }
}
