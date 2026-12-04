// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 S2Arm contributors
import AppKit
import SwiftUI
import XCTest
import TestPixels
@testable import NX2AppleUI
@testable import S2ArmAppleAdapter

/// 安卓出包结果页（成功页、装机失败页）：选法单测 + 作业事件解析 + 离屏出图。期望值按作业层接口手写（pack/targets/android/adapter.py 成功结果、
/// android_install_failed 的 facts），不跑被测实现推导。出图纯离屏、不开窗口（NSHostingView 不进窗口直接画进位图）；
/// S2A_ANDROID_SHOT=<目录> 时存 PNG 看样子，不给也照跑
@MainActor final class AndroidResultTests: XCTestCase {
    let gid = "0100A"

    // ---- 选法 ----

    func testPrimaryActionAndSubtitleBranchOnAndroid() {
        XCTAssertEqual(ExportSessionView.primaryAction(.android), .revealApk, "安卓主按钮是「在访达中显示 APK」，不是开始游戏 / 导出…")
        XCTAssertEqual(ExportSessionView.primaryAction(.mac), .play)
        XCTAssertEqual(ExportSessionView.primaryAction(.ios), .exportIOS)
        XCTAssertEqual(ExportSessionView.primaryAction(.tvos), .installAppleTV)
        XCTAssertNil(ExportSessionView.subtitleID([.android]), "只有安卓成了：副标题按安卓写（不落进 Mac「开玩」）")
        XCTAssertEqual(ExportSessionView.subtitleID([.mac]), "done.mac")
        XCTAssertEqual(ExportSessionView.subtitleID([.mac, .android]), "done.mac")
        XCTAssertEqual(ExportSessionView.subtitleID([.ios, .android]), "done.ios")
        XCTAssertEqual(ExportSessionView.reportOperation(.android), "android")
        XCTAssertEqual(ExportSessionView.reportOperation(.mac), "build")
        XCTAssertEqual(ExportSessionView.reportOperation(.ios), "ipa")
    }

    func testAndroidSubtitle() {
        let phones: [[String: Any]] = [["serial": "10AF4N00TA002NC", "state": "device", "model": "Pixel 9"], ["serial": "R5CW", "state": "device", "model": ""]]
        XCTAssertTrue(AndroidResult.subtitle(installedSerial: "10AF4N00TA002NC", phones: phones) == ("done.android.installedModel", "Pixel 9"))
        XCTAssertTrue(AndroidResult.subtitle(installedSerial: "R5CW", phones: phones) == ("done.android.installed", nil), "型号空")
        XCTAssertTrue(AndroidResult.subtitle(installedSerial: "GONE", phones: phones) == ("done.android.installed", nil), "装完拔了：不在列表里")
        XCTAssertTrue(AndroidResult.subtitle(installedSerial: nil, phones: phones) == ("done.android.built", nil), "只出包没装")
        XCTAssertTrue(AndroidResult.subtitle(installedSerial: "", phones: phones) == ("done.android.built", nil))
    }

    func testInstallFailureReasonKeys() {
        for r in ["rejected", "unauthorized", "offline", "storage", "signature", "other"] {
            XCTAssertEqual(AndroidResult.reasonKey(r), "fail.android.reason." + r)
        }
        XCTAssertEqual(AndroidResult.reasonKey("bogus"), "fail.android.reason.other")
        XCTAssertEqual(AndroidResult.reasonKey(nil), "fail.android.reason.other", "作业层没给 facts：按 other")
        // 每个键在共享表里都有中英文（不是回退成键名）
        for r in AndroidResult.reasons {
            for lang in ["zh-Hans", "en"] {
                let t = BackendText.launcherText("export." + AndroidResult.reasonKey(r), language: lang)
                XCTAssertFalse(t.isEmpty || t.contains("export.fail"), "\(r)/\(lang): \(t)")
            }
        }
    }

    func testLatestApk() throws {
        let lib = FileManager.default.temporaryDirectory.appendingPathComponent("s2a-apk-" + UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: lib) }
        XCTAssertNil(AndroidResult.latestApk(library: lib.path, gameId: gid))
        func make(_ dir: String, _ when: Date) throws -> String {
            let d = lib.appendingPathComponent("Android/\(gid)/android-releases/\(dir)")
            try FileManager.default.createDirectory(at: d, withIntermediateDirectories: true)
            let f = d.appendingPathComponent("game.apk"); try Data("x".utf8).write(to: f)
            try FileManager.default.setAttributes([.modificationDate: when], ofItemAtPath: f.path)
            return f.path
        }
        _ = try make("old", Date(timeIntervalSince1970: 1_000_000))
        let newest = try make("new", Date(timeIntervalSince1970: 2_000_000))
        try FileManager.default.createDirectory(at: lib.appendingPathComponent("Android/\(gid)/android-releases/empty"), withIntermediateDirectories: true)
        XCTAssertEqual(AndroidResult.latestApk(library: lib.path, gameId: gid).map { URL(fileURLWithPath: $0).resolvingSymlinksInPath().path }, URL(fileURLWithPath: newest).resolvingSymlinksInPath().path)
        XCTAssertNil(AndroidResult.latestApk(library: lib.path, gameId: "0100B"))
        // facts.apk 优先于按目录找；为 nil / 空时退回目录；都没有 → nil
        let fromJob = "/lib/Android/\(gid)/android-releases/r9/game.apk"
        XCTAssertEqual(AndroidResult.failedApk(factsApk: fromJob, library: lib.path, gameId: gid), fromJob, "facts.apk 优先")
        for none in [nil, ""] as [String?] {
            XCTAssertEqual(AndroidResult.failedApk(factsApk: none, library: lib.path, gameId: gid).map { URL(fileURLWithPath: $0).resolvingSymlinksInPath().path },
                           URL(fileURLWithPath: newest).resolvingSymlinksInPath().path, "没有 facts.apk：退回按目录找")
        }
        XCTAssertNil(AndroidResult.failedApk(factsApk: nil, library: lib.path, gameId: "0100B"))
    }

    func testAppleTVRowsHiddenWhenOnlyAndroid() {
        XCTAssertFalse(ExportView.showsAppleTVRows(targets: [.android], appleTvReady: true), "只勾安卓：不出 Apple TV 设备行和 Xcode 团队行")
        XCTAssertFalse(ExportView.showsAppleTVRows(targets: [.android], appleTvReady: false))
        XCTAssertTrue(ExportView.showsAppleTVRows(targets: [.android, .tvos], appleTvReady: false), "勾了 Apple TV 照出")
        XCTAssertTrue(ExportView.showsAppleTVRows(targets: [.ios], appleTvReady: true), "出过 Apple TV 包：右上角「装到 Apple TV」用这两行，照出")
        XCTAssertTrue(ExportView.showsAppleTVRows(targets: [], appleTvReady: true))
        XCTAssertFalse(ExportView.showsAppleTVRows(targets: [.ios], appleTvReady: false))
    }

    // ---- 作业事件 → 结局（apk / installedSerial / outputBytes；装机失败的 facts） ----

    func testExportEventsCarryAndroidFields() async throws {
        let ok = try await runAndroid(fail: false)
        XCTAssertEqual(ok.state, .completed)
        XCTAssertEqual(ok.apk, "/lib/Android/0100A/android-releases/r1/game.apk")
        XCTAssertEqual(ok.installedSerial, "10AF4N00TA002NC")
        XCTAssertEqual(ok.appBytes, 5_368_709_120, "大小格读 outputBytes")
        let failed = try await runAndroid(fail: true)
        XCTAssertEqual(failed.code, AndroidResult.installFailedCode)
        XCTAssertEqual(failed.installReason, "signature")
        XCTAssertEqual(failed.installSerial, "10AF4N00TA002NC")
        XCTAssertEqual(failed.installApk, "/lib/Android/0100A/android-releases/r9/game.apk", "facts.apk 读进结局")
    }

    private func runAndroid(fail: Bool) async throws -> ExportRun.Outcome {
        _ = NSApplication.shared
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("s2arm-android-" + UUID().uuidString)
        try FileManager.default.createDirectory(at: root.appendingPathComponent("Engine/pack/jobs"), withIntermediateDirectories: true)
        try Data().write(to: root.appendingPathComponent("Engine/pack/jobs/main.py"))
        addTeardownBlock { try? FileManager.default.removeItem(at: root) }
        let model = S2ArmLauncherModel(client: JobClient(environment: JobEnvironment(
            privateRoot: root, resources: root, library: root.appendingPathComponent("lib").path, libraryId: "fixture"), runner: AndroidRunner(fail: fail)))
        model.refresh()
        for _ in 0..<300 where model.games.isEmpty { try? await Task.sleep(for: .milliseconds(10)) }
        let game = try XCTUnwrap(model.games.first)
        model.runExport(QueuedExport(game: game, platforms: [.android], target: nil, spaceOverride: false, androidSerial: "10AF4N00TA002NC"))
        for _ in 0..<300 where !(model.session.map { if case .finished = $0.phase { return true }; return false } ?? false) { try? await Task.sleep(for: .milliseconds(10)) }
        return try XCTUnwrap(model.session?.export?.outcomes[.android])
    }

    // ---- 离屏出图（安卓装上了 / 没装上 / 装机失败） ----

    func model() -> S2ArmLauncherModel {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("android-shots-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        addTeardownBlock { try? FileManager.default.removeItem(at: root) }
        return S2ArmLauncherModel(client: JobClient(environment: JobEnvironment(privateRoot: root, resources: root, library: root.path, libraryId: "x")))
    }

    func shot<V: View>(_ view: V, _ name: String, width: CGFloat = 900, height: CGFloat = 900) throws {
        let root = view.s2aLocalized().frame(width: width, height: height, alignment: .topLeading)
            .background(Color(red: 0.07, green: 0.07, blue: 0.08)).foregroundStyle(Color.white).environment(\.colorScheme, .dark)
        let host = NSHostingView(rootView: root)
        host.frame = NSRect(x: 0, y: 0, width: width, height: height)
        host.layoutSubtreeIfNeeded()
        let rep = try XCTUnwrap(host.bitmapImageRepForCachingDisplay(in: host.bounds)); host.cacheDisplay(in: host.bounds, to: rep)
        var ink = 0; let px = try XCTUnwrap(TestPixels(rep))
        for y in stride(from: 0, to: px.height, by: 4) { for x in stride(from: 0, to: px.width, by: 4) {
            if let c = px[x, y], c.red + c.green + c.blue > 0.9 { ink += 1 } } }
        XCTAssertGreaterThan(ink, 200, "\(name)：离屏画出来是空的")
        if let dir = ProcessInfo.processInfo.environment["S2A_ANDROID_SHOT"] {
            try rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir).appendingPathComponent("\(name).png"))
        }
    }

    func page(_ m: S2ArmLauncherModel, _ outcome: ExportRun.Outcome, language: String) -> some View {
        var run = ExportRun(platforms: [.android])
        run.outcomes[.android] = outcome
        let session = JobSession(kind: .export, gameID: gid, name: "Alpha", phase: .finished(outcome.state), export: run)
        m.session = session
        return ExportSessionView(model: m, covers: CoverCache(), session: session, run: run, install: { _ in }, freeSpace: { _ in }, uiLanguage: language)
    }

    func testShotsInstalledAndNotInstalled() throws {
        for language in ["zh-Hans", "en"] {
            let m = model()
            m.androidPhones = [["serial": "10AF4N00TA002NC", "state": "device", "model": "Pixel 9"]]
            try shot(page(m, .init(state: .completed, appBytes: 5_368_709_120, seconds: 412, apk: "/x/game.apk", installedSerial: "10AF4N00TA002NC"), language: language),
                     "android-installed-\(language)")
            try shot(page(model(), .init(state: .completed, appBytes: 5_368_709_120, seconds: 388, apk: "/x/game.apk"), language: language),
                     "android-not-installed-\(language)", height: 1100)
            try shot(page(model(), .init(state: .failed, message: "安卓包已出好，装到手机没成功。", code: AndroidResult.installFailedCode, seconds: 401,
                                         installReason: "signature", installSerial: "10AF4N00TA002NC"), language: language),
                     "android-install-failed-\(language)")
        }
    }
}

/// 出包编排作业替身：只出安卓一步。成功带 apk / outputBytes / installedSerial；失败时子作业终态诊断带 android_install_failed 的 facts
private final class AndroidRunner: JobProcessRunner {
    final class Handle: JobProcessHandle { func terminate() {} }
    let fail: Bool
    init(fail: Bool) { self.fail = fail }

    func start(executable: URL, arguments: [String], environment: [String: String],
               onLine: @escaping (Data) -> Void, onStderr: @escaping (Data) -> Void,
               onExit: @escaping (Int32) -> Void) throws -> JobProcessHandle {
        objc_sync_enter(self); defer { objc_sync_exit(self) }
        guard let last = arguments.last, last.hasSuffix(".json"), let data = try? Data(contentsOf: URL(fileURLWithPath: last)),
              let request = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else {
            DispatchQueue.main.async { onLine(Data("{}".utf8)); onExit(0) }
            return Handle()
        }
        let operation = request["operation"] as? String ?? "", task = request["taskId"] as? String ?? ""
        var lines: [[String: Any]] = []
        func event(_ type: String, _ extra: [String: Any]) { lines.append(["schema": 1, "taskId": task, "operation": operation, "type": type, "state": "running"].merging(extra) { $1 }) }
        if operation == "catalog" {
            lines.append(["schema": 1, "taskId": task, "type": "result", "state": "succeeded",
                          "result": ["games": [["id": "0100A", "name": "Alpha", "ready": true, "missing": []]], "keys": [:]]])
        } else if operation == "export" {
            let step: [String: Any] = ["gameId": "0100A", "platform": "android", "task": "\(task)-1", "index": 1, "count": 1]
            event("step", ["step": step])
            if fail {
                event("child", ["step": step, "event": ["schema": 1, "taskId": "\(task)-1", "type": "result", "state": "failed", "message": "安卓包已出好，装到手机没成功。", "result": [:],
                                                         "diagnostics": [["severity": "error", "code": "android_install_failed", "summary": "安卓包已出好，装到手机没成功。",
                                                                          "facts": ["reason": "signature", "serial": "10AF4N00TA002NC", "apk": "/lib/Android/0100A/android-releases/r9/game.apk"]]]]])
                event("stepEnded", ["step": step, "outcome": ["state": "failed", "message": "安卓包已出好，装到手机没成功。", "code": "android_install_failed"]])
            } else {
                event("stepEnded", ["step": step, "outcome": ["state": "completed", "message": "操作完成", "outputPath": "/lib/Android/0100A/android-releases/r1",
                                                              "apk": "/lib/Android/0100A/android-releases/r1/game.apk", "outputBytes": 5_368_709_120, "installedSerial": "10AF4N00TA002NC"]])
            }
            lines.append(["schema": 1, "taskId": task, "type": "result", "state": "succeeded", "message": "操作完成", "result": ["summary": ["total": 1]]])
        } else {
            lines.append(["schema": 1, "taskId": task, "type": "result", "state": "failed", "message": "Fixture failure", "result": [:]])
        }
        let ok = (lines.last?["state"] as? String) == "succeeded"
        DispatchQueue.main.async {
            for (n, l) in lines.enumerated() { var e = l; e["seq"] = n + 1; onLine(try! JSONSerialization.data(withJSONObject: e)) }
            onExit(ok ? 0 : 1)
        }
        return Handle()
    }
}
