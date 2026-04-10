// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "smc",
    platforms: [.macOS("12.0")],
    products: [
        .executable(name: "smc", targets: ["smc"])
    ],
    targets: [
        .executableTarget(
            name: "smc",
            path: "Sources/smc",
            sources: ["main.swift", "SMC.swift"]
        )
    ]
)
