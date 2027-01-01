// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "PectinManager",
    platforms: [.macOS(.v14)],
    products: [.executable(name: "PectinManager", targets: ["PectinManager"])],
    targets: [
        .target(name: "PectinCore"),
        .executableTarget(name: "PectinManager", dependencies: ["PectinCore"]),
        .executableTarget(name: "ManagerChecks", dependencies: ["PectinCore"], path: "Tests/ManagerChecks")
    ]
)
