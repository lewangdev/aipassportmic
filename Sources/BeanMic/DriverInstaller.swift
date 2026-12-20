// SPDX-License-Identifier: Apache-2.0

import Foundation

/// 安装 / 更新 / 卸载 App 内置的虚拟麦克风驱动（BeanMicAudio.driver）。
///
/// Core Audio 只从 /Library/Audio/Plug-Ins/HAL 加载 HAL 插件，该目录属于 root，
/// 因此安装需要一次管理员授权（系统密码 / Touch ID 弹窗），之后重启 coreaudiod 让设备出现。
enum DriverInstaller {
    static let driverName = "BeanMicAudio.driver"
    static let halDir = "/Library/Audio/Plug-Ins/HAL"
    static var installedURL: URL { URL(fileURLWithPath: halDir).appendingPathComponent(driverName) }

    static var bundledURL: URL? {
        guard let url = Bundle.main.resourceURL?.appendingPathComponent(driverName),
              FileManager.default.fileExists(atPath: url.path) else { return nil }
        return url
    }

    enum Status: Equatable {
        case notBundled       // 开发环境 swift run，没有打包驱动
        case notInstalled
        case outdated
        case installed
    }

    static var status: Status {
        guard let bundled = bundledURL else { return .notBundled }
        guard FileManager.default.fileExists(atPath: installedURL.path) else { return .notInstalled }
        let exe = "Contents/MacOS/BeanMicAudio"
        let a = try? Data(contentsOf: bundled.appendingPathComponent(exe))
        let b = try? Data(contentsOf: installedURL.appendingPathComponent(exe))
        return (a != nil && a == b) ? .installed : .outdated
    }

    /// 弹出管理员授权并安装；completion 在主线程回调，参数为错误描述（nil 表示成功）。
    static func install(completion: @escaping @MainActor (String?) -> Void) {
        guard let src = bundledURL else {
            Task { @MainActor in completion("App 内没有找到虚拟麦克风驱动") }
            return
        }
        let dst = installedURL.path
        let script = [
            "set -e",
            "mkdir -p \(q(halDir))",
            "rm -rf \(q(dst))",
            "cp -R \(q(src.path)) \(q(halDir))/",
            "chown -R root:wheel \(q(dst))",
            "chmod -R go-w \(q(dst))",
            "xattr -dr com.apple.quarantine \(q(dst)) 2>/dev/null || true",
            restartCoreAudio,
        ].joined(separator: "; ")
        runPrivileged(script,
                      prompt: "BeanMic 要安装虚拟麦克风「\(AudioBridge.builtInMicName)」。安装时系统声音会中断一两秒。",
                      completion: completion)
    }

    static func uninstall(completion: @escaping @MainActor (String?) -> Void) {
        let script = "rm -rf \(q(installedURL.path)); \(restartCoreAudio)"
        runPrivileged(script, prompt: "BeanMic 要卸载虚拟麦克风「\(AudioBridge.builtInMicName)」。",
                      completion: completion)
    }

    private static let restartCoreAudio =
        "(launchctl kickstart -k system/com.apple.audio.coreaudiod 2>/dev/null || killall coreaudiod 2>/dev/null || true)"

    /// 单引号包裹的 shell 参数
    private static func q(_ s: String) -> String {
        "'" + s.replacingOccurrences(of: "'", with: "'\\''") + "'"
    }

    /// AppleScript 字符串字面量转义
    private static func appleScriptLiteral(_ s: String) -> String {
        "\"" + s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\""
    }

    private static func runPrivileged(_ shell: String, prompt: String,
                                      completion: @escaping @MainActor (String?) -> Void) {
        let source = "do shell script \(appleScriptLiteral(shell)) with prompt \(appleScriptLiteral(prompt)) with administrator privileges"
        DispatchQueue.global(qos: .userInitiated).async {
            let p = Process()
            p.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
            p.arguments = ["-e", source]
            let errPipe = Pipe()
            p.standardError = errPipe
            p.standardOutput = Pipe()
            var message: String?
            do {
                try p.run()
                p.waitUntilExit()
                if p.terminationStatus != 0 {
                    let raw = String(data: errPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
                    // -128 = 用户点了取消
                    message = raw.contains("-128") ? "已取消" : raw.trimmingCharacters(in: .whitespacesAndNewlines)
                    if message?.isEmpty ?? true { message = "osascript 退出码 \(p.terminationStatus)" }
                }
            } catch {
                message = error.localizedDescription
            }
            Task { @MainActor in completion(message) }
        }
    }
}
