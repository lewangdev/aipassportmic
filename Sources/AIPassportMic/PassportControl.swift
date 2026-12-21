// SPDX-License-Identifier: Apache-2.0

import AppKit
import Foundation
import OpenBeanKit

/// AI Passport 固件的键鼠设置（厂商命令 0x7A，协议见 firmware/main/input_ctrl.h）。
/// 安克录音豆没有这组命令，只对 AI Passport 查询。
enum PassportCmd {
    static let type: UInt8 = 0x7A
    static let get: UInt8 = 0x01
    static let setKeymap: UInt8 = 0x02
    static let setMode: UInt8 = 0x03
    static let setMouse: UInt8 = 0x04
    static let pair: UInt8 = 0x05
    static let resetKeys: UInt8 = 0x06
}

enum PassportMode: UInt8, CaseIterable {
    case mic = 0, keys, mouse

    var label: String {
        switch self {
        case .mic: return "麦克风"
        case .keys: return "键盘"
        case .mouse: return "空中鼠标"
        }
    }
}

struct PassportAction: Equatable {
    static let none = PassportAction(type: 0, mods: 0, code: 0)
    static let mic = PassportAction(type: 3, mods: 0, code: 0)
    static func key(_ code: UInt16, _ mods: UInt8 = 0) -> PassportAction { .init(type: 1, mods: mods, code: code) }
    static func media(_ code: UInt16) -> PassportAction { .init(type: 2, mods: 0, code: code) }

    var type: UInt8
    var mods: UInt8
    var code: UInt16

    static let ctrl: UInt8 = 0x01, shift: UInt8 = 0x02, option: UInt8 = 0x04, command: UInt8 = 0x08

    static let presets: [(title: String, action: PassportAction)] = [
        ("无", .none),
        ("开关麦", .mic),
        ("回车", .key(0x28)),
        ("Esc", .key(0x29)),
        ("退格", .key(0x2A)),
        ("空格", .key(0x2C)),
        ("Tab", .key(0x2B)),
        ("↑", .key(0x52)),
        ("↓", .key(0x51)),
        ("←", .key(0x50)),
        ("→", .key(0x4F)),
        ("⌘C 拷贝", .key(0x06, command)),
        ("⌘V 粘贴", .key(0x19, command)),
        ("⌘Z 撤销", .key(0x1D, command)),
        ("播放/暂停", .media(0xCD)),
        ("下一首", .media(0xB5)),
        ("上一首", .media(0xB6)),
        ("音量+", .media(0xE9)),
        ("音量-", .media(0xEA)),
        ("静音", .media(0xE2)),
    ]

    var label: String {
        if let p = Self.presets.first(where: { $0.action == self }) { return p.title }
        guard type == 1 else { return type == 2 ? String(format: "媒体键 0x%X", code) : "无" }
        var s = ""
        if mods & Self.ctrl != 0 { s += "⌃" }
        if mods & Self.option != 0 { s += "⌥" }
        if mods & Self.shift != 0 { s += "⇧" }
        if mods & Self.command != 0 { s += "⌘" }
        return s + (HIDKey.name(code) ?? String(format: "0x%X", code))
    }
}

struct PassportState: Equatable {
    static let size = 41
    static let keyNames = ["▲", "▼", "OK"]
    static let gestureNames = ["单击", "双击", "长按"]

    var hasIMU: Bool
    var mode: PassportMode
    var sensitivity: Int
    var encrypted: Bool
    var attached: Bool
    /// [键 ▲▼OK][手势 单击/双击/长按]
    var keys: [[PassportAction]]

    init?(payload: [UInt8]) {
        guard payload.count >= Self.size, payload[0] == 1, let m = PassportMode(rawValue: payload[2]) else { return nil }
        hasIMU = payload[1] & 0x02 != 0
        mode = m
        sensitivity = Int(payload[3])
        encrypted = payload[4] & 0x01 != 0
        attached = payload[4] & 0x02 != 0
        keys = (0..<3).map { k in
            (0..<3).map { g in
                let o = 5 + (k * 3 + g) * 4
                return PassportAction(type: payload[o], mods: payload[o + 1], code: UInt16(readU16(payload, o + 2)))
            }
        }
    }

    var keymapPayload: [UInt8] {
        keys.flatMap { $0 }.flatMap { [$0.type, $0.mods] + u16le(Int($0.code)) }
    }

    /// ▲ 长按固定用于切换模式
    static func isReserved(key: Int, gesture: Int) -> Bool { key == 0 && gesture == 2 }
}

/// macOS 虚拟键码 → HID 键盘用法（物理键位，与键盘布局无关）
enum HIDKey {
    private static let table: [(keyCode: UInt16, usage: UInt16, name: String)] = [
        (0, 0x04, "A"), (11, 0x05, "B"), (8, 0x06, "C"), (2, 0x07, "D"), (14, 0x08, "E"), (3, 0x09, "F"),
        (5, 0x0A, "G"), (4, 0x0B, "H"), (34, 0x0C, "I"), (38, 0x0D, "J"), (40, 0x0E, "K"), (37, 0x0F, "L"),
        (46, 0x10, "M"), (45, 0x11, "N"), (31, 0x12, "O"), (35, 0x13, "P"), (12, 0x14, "Q"), (15, 0x15, "R"),
        (1, 0x16, "S"), (17, 0x17, "T"), (32, 0x18, "U"), (9, 0x19, "V"), (13, 0x1A, "W"), (7, 0x1B, "X"),
        (16, 0x1C, "Y"), (6, 0x1D, "Z"),
        (18, 0x1E, "1"), (19, 0x1F, "2"), (20, 0x20, "3"), (21, 0x21, "4"), (23, 0x22, "5"), (22, 0x23, "6"),
        (26, 0x24, "7"), (28, 0x25, "8"), (25, 0x26, "9"), (29, 0x27, "0"),
        (36, 0x28, "回车"), (53, 0x29, "Esc"), (51, 0x2A, "退格"), (48, 0x2B, "Tab"), (49, 0x2C, "空格"),
        (27, 0x2D, "-"), (24, 0x2E, "="), (33, 0x2F, "["), (30, 0x30, "]"), (42, 0x31, "\\"), (41, 0x33, ";"),
        (39, 0x34, "'"), (50, 0x35, "`"), (43, 0x36, ","), (47, 0x37, "."), (44, 0x38, "/"),
        (122, 0x3A, "F1"), (120, 0x3B, "F2"), (99, 0x3C, "F3"), (118, 0x3D, "F4"), (96, 0x3E, "F5"),
        (97, 0x3F, "F6"), (98, 0x40, "F7"), (100, 0x41, "F8"), (101, 0x42, "F9"), (109, 0x43, "F10"),
        (103, 0x44, "F11"), (111, 0x45, "F12"),
        (115, 0x4A, "Home"), (116, 0x4B, "PgUp"), (117, 0x4C, "Delete"), (119, 0x4D, "End"), (121, 0x4E, "PgDn"),
        (124, 0x4F, "→"), (123, 0x50, "←"), (125, 0x51, "↓"), (126, 0x52, "↑"),
    ]

    static func usage(keyCode: UInt16) -> UInt16? { table.first { $0.keyCode == keyCode }?.usage }
    static func name(_ usage: UInt16) -> String? { table.first { $0.usage == usage }?.name }

    static func action(for event: NSEvent) -> PassportAction? {
        guard let code = usage(keyCode: event.keyCode) else { return nil }
        var mods: UInt8 = 0
        if event.modifierFlags.contains(.control) { mods |= PassportAction.ctrl }
        if event.modifierFlags.contains(.shift) { mods |= PassportAction.shift }
        if event.modifierFlags.contains(.option) { mods |= PassportAction.option }
        if event.modifierFlags.contains(.command) { mods |= PassportAction.command }
        return .key(code, mods)
    }
}

/// 弹窗录入一个快捷键；取消返回 nil。
@MainActor
enum ShortcutRecorder {
    static func record(title: String) -> PassportAction? {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = "请按下要发送的按键或组合键。"
        let field = NSTextField(labelWithString: "等待按键…")
        field.font = .systemFont(ofSize: 22, weight: .medium)
        field.alignment = .center
        field.frame = NSRect(x: 0, y: 0, width: 240, height: 32)
        alert.accessoryView = field
        let save = alert.addButton(withTitle: "保存")
        save.keyEquivalent = ""          // 回车、Esc 本身也要能录入，按钮只响应点击
        save.isEnabled = false
        alert.addButton(withTitle: "取消").keyEquivalent = ""

        var result: PassportAction?
        let monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            if let a = HIDKey.action(for: event) {
                result = a
                field.stringValue = a.label
                save.isEnabled = true
            } else {
                field.stringValue = "不支持这个键"
            }
            return nil
        }
        defer { if let monitor { NSEvent.removeMonitor(monitor) } }
        NSApp.activate(ignoringOtherApps: true)
        return alert.runModal() == .alertFirstButtonReturn ? result : nil
    }
}
