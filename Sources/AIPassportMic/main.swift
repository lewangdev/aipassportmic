// SPDX-License-Identifier: Apache-2.0

import AppKit
import Foundation
import ServiceManagement

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    private var statusItem: NSStatusItem!
    private let controller = BeanController()
    private var permTimer: Timer?

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.accessory)
        Log.write("=== AI Passport Mic 启动 ===")

        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        controller.onChange = { [weak self] in self?.refreshUI() }

        refreshUI()
        controller.start()

        if controller.shortcutMode != .none && !HotkeyManager.isAccessibilityTrusted {
            startPermissionPolling()
        }
    }

    private func startPermissionPolling() {
        HotkeyManager.requestAccessibilityPrompt()
        guard permTimer == nil else { return }
        permTimer = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] t in
            Task { @MainActor in
                if HotkeyManager.isAccessibilityTrusted {
                    t.invalidate()
                    self?.permTimer = nil
                    self?.controller.refreshPermissions()
                    Log.write("检测到辅助功能权限已授予，自动启用快捷键与 fn 同步")
                }
            }
        }
    }

    func applicationWillTerminate(_ notification: Notification) {
        controller.stop()
        Log.write("=== AI Passport Mic 退出 ===")
    }

    private func refreshUI() {
        if let btn = statusItem.button {
            let symbol: String
            let tint: NSColor?
            switch (controller.connectionState, controller.streamPhase) {
            case (_, .streaming) where controller.streamStalled:
                symbol = "mic.fill"
                tint = .systemOrange
            case (_, .streaming):
                symbol = "mic.fill"
                tint = .systemRed
            case (.ready, _):
                symbol = "mic"
                tint = nil
            default:
                symbol = "mic.slash"
                tint = nil
            }
            let img = NSImage(systemSymbolName: symbol, accessibilityDescription: "AI Passport Mic")
            img?.isTemplate = (tint == nil)
            btn.image = img
            btn.title = ""
            btn.contentTintColor = tint
        }

        let menu = NSMenu()

        // 1. 连接与收音状态（简洁纯文本，无 emoji）
        let statusTitle: String
        switch (controller.connectionState, controller.streamPhase) {
        case (_, .streaming) where controller.streamStalled:
            statusTitle = "音频流中断，正在自动恢复…"
        case (_, .streaming):
            statusTitle = "正在收音 · \(controller.micName)"
        case (.ready, _):
            statusTitle = "已连接 · \(controller.deviceName)"
        case (.connecting, _):
            statusTitle = "正在连接录音豆…"
        case (.searching, _):
            statusTitle = "正在搜索录音豆…"
        case let (.failed(msg), _):
            statusTitle = "连接失败：\(msg.prefix(36))"
        case (.idle, _):
            statusTitle = "初始化中…"
        }
        let statusEntry = NSMenuItem(title: statusTitle, action: nil, keyEquivalent: "")
        statusEntry.isEnabled = false
        menu.addItem(statusEntry)

        // 2. 电量与预计续航（合并为一行）
        if controller.connectionState == .ready, let bat = controller.battery {
            var parts: [String] = []
            if controller.isCharging {
                parts.append("电量 \(bat)%（充电中）")
            } else if let hrs = controller.estimatedRemainingHours {
                parts.append(String(format: "电量 %d%%（约 %.1f 小时）", bat, hrs))
            } else {
                parts.append("电量 \(bat)%")
            }
            if let boxBat = controller.caseBattery {
                parts.append("充电盒 \(boxBat)%\(controller.caseCharging ? " 充电中" : "")")
            }
            let batEntry = NSMenuItem(title: parts.joined(separator: " · "), action: nil, keyEquivalent: "")
            batEntry.isEnabled = false
            menu.addItem(batEntry)
        }

        if controller.driverBusy {
            let item = NSMenuItem(title: "正在安装虚拟麦克风…", action: nil, keyEquivalent: "")
            item.isEnabled = false
            menu.addItem(item)
        } else if controller.driverStatus == .notInstalled || controller.driverStatus == .outdated {
            let title = controller.driverStatus == .outdated
                ? "更新虚拟麦克风驱动…"
                : "安装虚拟麦克风「\(AudioBridge.builtInMicName)」…"
            let item = NSMenuItem(title: title, action: #selector(installDriver), keyEquivalent: "")
            item.target = self
            menu.addItem(item)
        } else if !controller.audioDeviceReady {
            let audioEntry = NSMenuItem(title: "未检测到虚拟麦克风", action: nil, keyEquivalent: "")
            audioEntry.isEnabled = false
            menu.addItem(audioEntry)
        } else {
            let micEntry = NSMenuItem(title: "输入法麦克风请选：\(controller.micName)", action: nil, keyEquivalent: "")
            micEntry.isEnabled = false
            menu.addItem(micEntry)
        }

        if controller.shortcutMode != .none && !HotkeyManager.isAccessibilityTrusted {
            let axEntry = NSMenuItem(title: "授权辅助功能以启用快捷键…", action: #selector(openAccessibility), keyEquivalent: "")
            axEntry.target = self
            menu.addItem(axEntry)
        }

        menu.addItem(.separator())

        // 3. 核心控制与配置
        let isStreaming: Bool = {
            if case .streaming = controller.streamPhase { return true }
            return false
        }()
        let recToggleItem = NSMenuItem(
            title: isStreaming ? "停止收音" : "开始收音",
            action: controller.connectionState == .ready ? #selector(toggleRecording) : nil,
            keyEquivalent: ""
        )
        recToggleItem.target = self
        menu.addItem(recToggleItem)

        let shortcutItem = NSMenuItem(title: "按钮绑定：\(controller.shortcutMode.label)", action: nil, keyEquivalent: "")
        let sub = NSMenu()
        for mode in ShortcutMode.allCases {
            let item = NSMenuItem(title: mode.label, action: #selector(selectShortcut(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = mode.rawValue
            item.state = (mode == controller.shortcutMode) ? .on : .off
            sub.addItem(item)
        }
        shortcutItem.submenu = sub
        menu.addItem(shortcutItem)

        if controller.shortcutMode != .none {
            let syncFnItem = NSMenuItem(title: "键盘 fn 同步拉起录音豆", action: #selector(toggleSyncFn), keyEquivalent: "")
            syncFnItem.target = self
            syncFnItem.state = controller.syncKeyboardFn ? .on : .off
            menu.addItem(syncFnItem)
        }

        if let st = controller.passport { menu.addItem(passportItem(st)) }

        let autoDelItem = NSMenuItem(title: "结束后清理临时录音", action: #selector(toggleAutoDelete), keyEquivalent: "")
        autoDelItem.target = self
        autoDelItem.state = controller.autoDeleteTempRecording ? .on : .off
        menu.addItem(autoDelItem)

        let loginItem = NSMenuItem(title: "开机自动启动", action: #selector(toggleLaunchAtLogin), keyEquivalent: "")
        loginItem.target = self
        loginItem.state = (SMAppService.mainApp.status == .enabled) ? .on : .off
        menu.addItem(loginItem)

        menu.addItem(.separator())

        if controller.shortcutMode != .none {
            let testItem = NSMenuItem(title: "测试快捷键（\(controller.shortcutMode.label)）", action: #selector(testShortcut), keyEquivalent: "")
            testItem.target = self
            menu.addItem(testItem)
        }

        let reconnectItem = NSMenuItem(title: "重新连接", action: #selector(reconnect), keyEquivalent: "r")
        reconnectItem.target = self
        menu.addItem(reconnectItem)

        let logItem = NSMenuItem(title: "查看日志", action: #selector(openLog), keyEquivalent: "l")
        logItem.target = self
        menu.addItem(logItem)

        if controller.driverStatus == .installed || controller.driverStatus == .outdated {
            let uninstallItem = NSMenuItem(title: "卸载虚拟麦克风驱动…", action: #selector(uninstallDriver), keyEquivalent: "")
            uninstallItem.target = self
            uninstallItem.isEnabled = !controller.driverBusy
            menu.addItem(uninstallItem)
        }

        menu.addItem(.separator())

        let quitItem = NSMenuItem(title: "退出 AI Passport Mic", action: #selector(quitApp), keyEquivalent: "q")
        quitItem.target = self
        menu.addItem(quitItem)

        statusItem.menu = menu
    }

    // MARK: AI Passport 键鼠

    private func passportItem(_ st: PassportState) -> NSMenuItem {
        let root = NSMenuItem(title: "AI Passport 键鼠：\(st.mode.label)模式", action: nil, keyEquivalent: "")
        let menu = NSMenu()

        for mode in PassportMode.allCases where mode != .mouse || st.hasIMU {
            let item = NSMenuItem(title: "\(mode.label)模式", action: #selector(selectPassportMode(_:)), keyEquivalent: "")
            item.target = self
            item.tag = Int(mode.rawValue)
            item.state = mode == st.mode ? .on : .off
            menu.addItem(item)
        }
        menu.addItem(.separator())

        let pair = NSMenuItem(title: st.attached ? "已作为蓝牙键鼠连接" : "配对为蓝牙键鼠…",
                              action: st.attached ? nil : #selector(pairPassport), keyEquivalent: "")
        pair.target = self
        menu.addItem(pair)
        menu.addItem(.separator())

        for k in 0..<3 {
            for g in 0..<3 {
                let slot = "\(PassportState.keyNames[k]) \(PassportState.gestureNames[g])"
                if PassportState.isReserved(key: k, gesture: g) {
                    menu.addItem(NSMenuItem(title: "\(slot)：切换模式（固定）", action: nil, keyEquivalent: ""))
                    continue
                }
                let current = st.keys[k][g]
                let item = NSMenuItem(title: "\(slot)：\(current.label)", action: nil, keyEquivalent: "")
                let sub = NSMenu()
                for (i, preset) in PassportAction.presets.enumerated() {
                    let p = NSMenuItem(title: preset.title, action: #selector(selectPassportKey(_:)), keyEquivalent: "")
                    p.target = self
                    p.representedObject = [k, g, i]
                    p.state = preset.action == current ? .on : .off
                    sub.addItem(p)
                }
                sub.addItem(.separator())
                let custom = NSMenuItem(title: "自定义快捷键…", action: #selector(recordPassportKey(_:)), keyEquivalent: "")
                custom.target = self
                custom.representedObject = [k, g]
                sub.addItem(custom)
                item.submenu = sub
                menu.addItem(item)
            }
        }
        let reset = NSMenuItem(title: "恢复默认按键", action: #selector(resetPassportKeys), keyEquivalent: "")
        reset.target = self
        menu.addItem(reset)

        if st.hasIMU {
            menu.addItem(.separator())
            let item = NSMenuItem(title: "鼠标灵敏度：\(st.sensitivity)", action: nil, keyEquivalent: "")
            let sub = NSMenu()
            for v in 1...10 {
                let s = NSMenuItem(title: "\(v)", action: #selector(selectPassportSensitivity(_:)), keyEquivalent: "")
                s.target = self
                s.tag = v
                s.state = v == st.sensitivity ? .on : .off
                sub.addItem(s)
            }
            item.submenu = sub
            menu.addItem(item)
        }
        root.submenu = menu
        return root
    }

    @objc private func selectPassportMode(_ sender: NSMenuItem) {
        if let mode = PassportMode(rawValue: UInt8(sender.tag)) { controller.setPassportMode(mode) }
    }

    @objc private func selectPassportKey(_ sender: NSMenuItem) {
        guard let v = sender.representedObject as? [Int], v.count == 3 else { return }
        controller.setPassportKey(key: v[0], gesture: v[1], action: PassportAction.presets[v[2]].action)
    }

    @objc private func recordPassportKey(_ sender: NSMenuItem) {
        guard let v = sender.representedObject as? [Int], v.count == 2 else { return }
        let slot = "\(PassportState.keyNames[v[0]]) \(PassportState.gestureNames[v[1]])"
        if let action = ShortcutRecorder.record(title: "设置「\(slot)」") {
            controller.setPassportKey(key: v[0], gesture: v[1], action: action)
        }
    }

    @objc private func selectPassportSensitivity(_ sender: NSMenuItem) {
        controller.setPassportSensitivity(sender.tag)
    }

    @objc private func pairPassport() { controller.pairPassport() }
    @objc private func resetPassportKeys() { controller.resetPassportKeys() }

    @objc private func toggleRecording() {
        controller.toggleRecordingFromMac()
    }

    @objc private func toggleLaunchAtLogin() {
        do {
            if SMAppService.mainApp.status == .enabled {
                try SMAppService.mainApp.unregister()
                Log.write("已关闭开机自动启动")
            } else {
                try SMAppService.mainApp.register()
                Log.write("已开启开机自动启动")
            }
        } catch {
            Log.write("切换开机自启失败：\(error.localizedDescription)")
        }
        refreshUI()
    }

    @objc private func selectShortcut(_ sender: NSMenuItem) {
        if let raw = sender.representedObject as? String, let mode = ShortcutMode(rawValue: raw) {
            controller.shortcutMode = mode
            if mode != .none && !HotkeyManager.isAccessibilityTrusted {
                startPermissionPolling()
            }
        }
    }

    @objc private func toggleSyncFn() {
        controller.syncKeyboardFn.toggle()
    }

    @objc private func toggleAutoDelete() {
        controller.autoDeleteTempRecording.toggle()
    }

    @objc private func testShortcut() {
        controller.testShortcut()
    }

    @objc private func reconnect() {
        controller.reconnectNow()
    }

    @objc private func openAccessibility() {
        controller.refreshPermissions()
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") {
            NSWorkspace.shared.open(url)
        }
    }

    @objc private func installDriver() {
        controller.installVirtualMic()
    }

    @objc private func uninstallDriver() {
        controller.uninstallVirtualMic()
    }

    @objc private func openLog() {
        NSWorkspace.shared.open(Log.fileURL)
    }

    @objc private func quitApp() {
        NSApp.terminate(nil)
    }
}

MainActor.assumeIsolated {
    let app = NSApplication.shared
    let delegate = AppDelegate()
    app.delegate = delegate
    app.run()
}
