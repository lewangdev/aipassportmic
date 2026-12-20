// swift-tools-version: 5.10
import PackageDescription

let package = Package(
    name: "AIPassportMic",
    platforms: [.macOS(.v14)],
    targets: [
        .target(
            name: "OpenBeanKit",
            path: "Sources/OpenBeanKit"
        ),
        .executableTarget(
            name: "AIPassportMic",
            dependencies: ["OpenBeanKit"],
            path: "Sources/AIPassportMic"
        ),
    ]
)
