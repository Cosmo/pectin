import Foundation
import CryptoKit

// Fixed host and asset layout. Ignore Imager releases, drafts and pre-releases.
public struct ManagerRelease: Sendable {
    public let version: String
    public static let releases = URL(string: "https://github.com/vietnhatthai/pectin/releases")!
    public var page: URL { Self.releases.appendingPathComponent("tag/manager-v" + version) }
    public var download: URL {
        Self.releases.appendingPathComponent("download/manager-v\(version)/PectinManager-\(version)-arm64.zip")
    }

    static func numbers(_ version: String) -> [Int]? {
        guard version.range(of: #"^(0|[1-9][0-9]{0,7})(\.(0|[1-9][0-9]{0,7})){2}\z"#,
                            options: .regularExpression) != nil else { return nil }
        return version.split(separator: ".").compactMap { Int($0) }
    }

    public func isNewer(than current: String) -> Bool {
        guard let local = Self.numbers(current), let remote = Self.numbers(version) else { return false }
        return local.lexicographicallyPrecedes(remote)
    }

    static func parse(_ bytes: Data) throws -> ManagerRelease {
        struct Release: Decodable {
            struct Asset: Decodable { let name: String }
            let draft, prerelease: Bool
            let tag_name: String
            let assets: [Asset]
        }
        var best: ManagerRelease?
        for release in try JSONDecoder().decode([Release].self, from: bytes) {
            let prefix = "manager-v"
            guard !release.draft, !release.prerelease, release.tag_name.hasPrefix(prefix) else { continue }
            let value = String(release.tag_name.dropFirst(prefix.count))
            let name = "PectinManager-\(value)-arm64.zip"
            let assets = Set(release.assets.map(\.name))
            guard numbers(value) != nil, assets.contains(name), assets.contains(name + ".sha256") else { continue }
            let candidate = ManagerRelease(version: value)
            if let previous = best, !candidate.isNewer(than: previous.version) { continue }
            best = candidate
        }
        guard let best else { throw ManagerError("No published ARM64 release found.") }
        return best
    }

    public static func latest() async throws -> ManagerRelease {
        let url = URL(string: "https://api.github.com/repos/vietnhatthai/pectin/releases?per_page=100")!
        return try parse(await Transfer.fetch(url, limit: 8 << 20))
    }
}

// Stop oversized responses while receiving them, even without Content-Length.
// Never follow a redirect from the selected server, or send cookies or credentials.
final class Transfer: NSObject, URLSessionDataDelegate, @unchecked Sendable {
    private let limit: Int
    private var data = Data()
    private var failure: Error?
    private var callback: CheckedContinuation<Data, Error>?
    private init(limit: Int) { self.limit = limit }

    static func fetch(_ url: URL, limit: Int) async throws -> Data {
        let delegate = Transfer(limit: limit)
        let config = URLSessionConfiguration.ephemeral
        config.httpCookieStorage = nil
        config.urlCredentialStorage = nil
        config.requestCachePolicy = .reloadIgnoringLocalCacheData
        config.timeoutIntervalForRequest = 25
        config.timeoutIntervalForResource = limit > (8 << 20) ? 600 : 45
        let session = URLSession(configuration: config, delegate: delegate, delegateQueue: nil)
        defer { session.invalidateAndCancel() }
        return try await withCheckedThrowingContinuation { continuation in
            delegate.callback = continuation
            var request = URLRequest(url: url)
            request.setValue("Pectin-Manager", forHTTPHeaderField: "User-Agent")
            session.dataTask(with: request).resume()
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask,
                    willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest,
                    completionHandler: @escaping (URLRequest?) -> Void) { completionHandler(nil) }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
                    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        if status != 200 { failure = ManagerError("Update server returned HTTP \(status). Try again later.") }
        if response.expectedContentLength > limit { failure = ManagerError("Update exceeds its size limit.") }
        completionHandler(failure == nil ? .allow : .cancel)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive bytes: Data) {
        if bytes.count > limit - data.count {
            failure = ManagerError("Update exceeds its size limit.")
            dataTask.cancel()
        } else { data.append(bytes) }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        if let problem = failure ?? error { callback?.resume(throwing: problem) }
        else { callback?.resume(returning: data) }
        callback = nil
    }
}

struct Catalog: Codable, Sendable {
    static let signingKey = "YO68Sok0fE5rjJqmzIrIpzBO5J65t4sE881ixN4RmAE="
    static let leaves = ["Info.plist", "Resources/THIRD_PARTY_NOTICES.txt", "_CodeSignature/CodeResources"]
    static let firmwareFiles = ["armstub8-2712.bin", "bcm2712-rpi-5-b.dtb", "bcm2712-rpi-500.dtb",
        "bcm2712-rpi-cm5-cm5io.dtb", "bcm2712-rpi-cm5l-cm5io.dtb", "bcm2712d0-rpi-5-b.dtb",
        "overlays/bcm2712d0.dtbo", "overlays/dwc2.dtbo", "overlays/vc4-kms-dsi-generic.dtbo"]
    static let audio = Set(["hifiberry-dac", "i2s-dac", "max98357a", "googlevoicehat-soundcard"]
        .map { "overlays/" + $0 + ".dtbo" })
    static let base = Set(firmwareFiles)
    static let managed = base.union(audio)
    let format, version, build, previousKernel, previousDriver, kernel, driver, stamp: String
    let nvram: Bool
    let resources, firmware: [String: String]
    var previousFirmware: [String: String]?
    var previousStamp: String?

    static func validFirmware(source: Set<String>, target: Set<String>) -> Bool {
        base.isSubset(of: source) && source.isSubset(of: target) && (target == base || target == managed)
    }

    static func verified(_ data: Data, publicKey: String = signingKey) throws -> Catalog {
        struct Envelope: Decodable { let payload, signature: Data }
        let envelope = try JSONDecoder().decode(Envelope.self, from: data)
        let key = try Curve25519.Signing.PublicKey(rawRepresentation: Data(base64Encoded: publicKey) ?? Data())
        try require(key.isValidSignature(envelope.signature, for: envelope.payload),
                    "Invalid update signature. Check the address and publisher.")
        let c = try JSONDecoder().decode(Self.self, from: envelope.payload)
        let target = Set(c.firmware.keys)
        var hashes = [c.previousKernel, c.previousDriver, c.kernel, c.driver] + Array(c.resources.values) + Array(c.firmware.values)
        if let previous = c.previousFirmware {
            try require(c.format == "Pectin-OTA-2" && validFirmware(source: Set(previous.keys), target: target),
                        "Unsupported BOOT firmware upgrade.")
            hashes += previous.values
        } else {
            try require(c.format == "Pectin-OTA-1" && target == base && c.previousStamp == nil,
                        "Unsupported update layout.")
        }
        try require(c.build == "26B131" && c.previousKernel != c.kernel &&
                    c.version.range(of: #"^[A-Za-z0-9][A-Za-z0-9_.-]{0,47}\z"#, options: .regularExpression) != nil &&
                    Set(c.resources.keys) == Set(leaves) &&
                    hashes.allSatisfy { $0.range(of: #"^[0-9a-f]{64}\z"#, options: .regularExpression) != nil },
                    "This update has an unsupported build or layout.")
        return c
    }
}

public struct NetworkUpdate: Sendable {
    let catalog: Catalog
    let envelope: Data
    let base: URL
    public var version: String { catalog.version }
    public var includesFirmware: Bool { catalog.previousFirmware != nil }
    public var kernel: String { catalog.kernel }
    public var driver: String { catalog.driver }
    public var previous: String { catalog.previousKernel }
    var id: String { envelope.sha256 }

    // Private LAN addresses may use plain HTTP. The signature is required on every transport.
    public static func endpoint(_ input: String) throws -> URL {
        guard let url = URL(string: input, encodingInvalidCharacters: false),
              let host = url.host, !host.isEmpty, url.user == nil, url.password == nil,
              url.query == nil, url.fragment == nil else { throw ManagerError("Enter the server folder URL.") }
        var address = in_addr()
        if url.scheme == "http", inet_pton(AF_INET, host, &address) == 1 {
            let ip = UInt32(bigEndian: address.s_addr)
            if ip >> 24 == 10 || ip >> 24 == 127 || ip >> 16 == 0xc0a8 || ip >> 20 == 0xac1 { return url }
        }
        try require(url.scheme == "https", "Use HTTPS or a private IPv4 address on your LAN.")
        return url
    }

    public static func check(_ input: String) async throws -> NetworkUpdate {
        let url = try endpoint(input)
        let bytes = try await Transfer.fetch(url.appendingPathComponent("manifest.json"), limit: 65536)
        return NetworkUpdate(catalog: try Catalog.verified(bytes), envelope: bytes, base: url)
    }
}
