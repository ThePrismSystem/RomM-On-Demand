import SwiftUI
import Foundation
import CryptoKit
import RomMOnDemand

struct ROM: Codable, Identifiable, Hashable {
    let file_id: UInt64
    let filename: String
    let platform_slug: String
    let size_bytes: UInt64
    let md5_hash: String?
    var id: UInt64 { file_id }
}
struct ResultRow: Codable, Identifiable {
    var id = UUID()
    let test: String
    let status: String
    let detail: String
}
struct EngineFailure: Error, LocalizedError {
    let message: String
    var errorDescription: String? { message }
}
func check(_ rc: Int32) throws {
    if rc != 0 { throw EngineFailure(message: "Engine error \(rc): \(String(cString: romm_result_string(rc)))") }
}
final class Engine: @unchecked Sendable {
    // All lifecycle and ordinary reads run on this serial queue.
    let queue = DispatchQueue(label: "validator.engine", qos: .userInitiated)
    private var handle: OpaquePointer?
    private var block = 1048576
    private var capacity = 64 * 1048576
    deinit { if let handle { romm_engine_destroy(handle) } }
    func initialize() throws -> OpaquePointer {
        if let handle { return handle }
        guard romm_abi_version() == 1 else { throw EngineFailure(message: "Unsupported ABI") }
        let root = try FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true).appendingPathComponent("ValidatorEngine")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        var p: OpaquePointer?
        try check(root.path.withCString { romm_engine_create($0, nil, &p) })
        guard let p else { throw EngineFailure(message: "Missing engine handle") }
        handle = p
        return p
    }
    typealias JSONCall = (OpaquePointer?, UnsafeMutablePointer<CChar>?, Int, UnsafeMutablePointer<Int>?) -> Int32
    func json(_ call: JSONCall) throws -> Data {
        let e = try initialize()
        for _ in 0..<4 {
            var n = 0
            let rc = call(e, nil, 0, &n)
            if rc != 12 { try check(rc) }
            guard n > 0, n <= 128 * 1048576 else { throw EngineFailure(message: "Invalid JSON length") }
            var buf = [CChar](repeating: 0, count: n)
            let result = buf.withUnsafeMutableBufferPointer { call(e, $0.baseAddress, $0.count, &n) }
            if result == 12 { continue }
            try check(result)
            return Data(buf.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) })
        }
        throw EngineFailure(message: "JSON changed repeatedly")
    }
    func smoke() throws -> String {
        _ = try initialize()
        let data = try json(romm_engine_get_settings)
        guard try JSONSerialization.jsonObject(with: data) is [String: Any] else { throw EngineFailure(message: "Invalid settings JSON") }
        return "Engine \(String(cString: romm_version_string())), ABI \(romm_abi_version()); initialization and settings JSON passed"
    }
    func connect(server: String, user: String, password: String, allowHTTP: Bool, cache: Int) throws -> [ROM] {
        let e = try initialize()
        try check(romm_engine_disconnect(e))
        var protocolStatus: Int32 = -1
        try check(server.withCString { romm_engine_probe_protocol($0, &protocolStatus) })
        switch protocolStatus {
        case 0: break
        case 1 where allowHTTP: break
        case 1: throw EngineFailure(message: "Server offers HTTP only; explicit approval required")
        case 2: throw EngineFailure(message: "HTTPS certificate validation failed (protocol status 2)")
        case 3: throw EngineFailure(message: "Server unavailable (protocol status 3)")
        default: throw EngineFailure(message: "Unexpected protocol discovery status \(protocolStatus)")
        }
        capacity = cache * 1048576
        let settings = "{\"cache\":{\"max_size_mib\":\(cache),\"block_size_mib\":1}}"
        try check(settings.withCString { romm_engine_set_settings(e, $0) })
        try check(server.withCString { s in user.withCString { u in password.withCString { p in romm_engine_configure_session(e, s, u, p, allowHTTP ? 1 : 0) } } })
        try check(romm_engine_connect(e, 1))
        return try JSONDecoder().decode([ROM].self, from: json(romm_engine_list_files))
    }
    func disconnect() throws { try check(romm_engine_disconnect(try initialize())) }
    func read(_ e: OpaquePointer, _ h: UInt64, _ offset: UInt64, _ length: Int) throws -> Data {
        var b = Data(count: length)
        var n = 0
        try check(b.withUnsafeMutableBytes { romm_engine_read_at(e, h, offset, $0.baseAddress, length, &n) })
        guard n >= 0 && n <= length else { throw EngineFailure(message: "Invalid byte count") }
        return Data(b.prefix(n))
    }
    func stats() throws -> [String: Any] {
        try JSONSerialization.jsonObject(with: json(romm_engine_stats)) as? [String: Any] ?? [:]
    }
    func cacheStats() throws -> [String: Any] {
        guard let cache = try stats()["cache"] as? [String: Any] else {
            throw EngineFailure(message: "Missing cache statistics object")
        }
        return cache
    }
    func validate(_ rom: ROM, cartridge: Bool, emit: (ResultRow) -> Void) throws -> String {
        let e = try initialize()
        var h: UInt64 = 0
        try check(romm_engine_open_file(e, rom.file_id, &h))
        defer { _ = romm_engine_close_file(e, h) }
        func test(_ title: String, _ run: () throws -> String) {
            do { emit(.init(test: title, status: "PASS", detail: try run())) }
            catch { emit(.init(test: title, status: "FAIL", detail: error.localizedDescription)) }
        }
        func skip(_ title: String, _ reason: String) { emit(.init(test: title, status: "SKIP", detail: reason)) }
        func require(_ ok: Bool, _ message: String) throws {
            if !ok { throw EngineFailure(message: message) }
        }
        let size = rom.size_bytes
        guard size > 0 else { throw EngineFailure(message: "Empty ROM") }
        let start = Date()
        let baseline = try stats()
        test("EOF and short reads") {
            let tail = try read(e, h, size - 1, 32)
            let end = try read(e, h, size, 32)
            try require(tail.count == 1 && end.isEmpty, "Wrong EOF byte count")
            return "Final byte and EOF correct"
        }
        if size > UInt64(block + 16) {
            test("Cross-block read") {
                let offset = UInt64(block - 16)
                let combined = try read(e, h, offset, 32)
                let left = try read(e, h, offset, 16)
                let right = try read(e, h, offset + 16, 16)
                try require(combined.count == 32 && combined == left + right, "Cross-block mismatch")
                return "32 bytes match two separate reads"
            }
        } else { skip("Cross-block read", "File too small") }
        test("Cache reuse") {
            let n = Int(min(size, 2048))
            let a = try read(e, h, 0, n)
            let before = try cacheStats()
            let b = try read(e, h, 0, n)
            let after = try cacheStats()
            try require(a.count == n && a == b, "Repeated read mismatch")
            guard let x = before["cache_hits"] as? NSNumber, let y = after["cache_hits"] as? NSNumber else { throw EngineFailure(message: "Cache hit counter unavailable") }
            try require(y.uint64Value > x.uint64Value, "Cache hit did not increase")
            return "Identical bytes and increased cache hits"
        }
        if cartridge {
            if size <= 128 * 1048576 {
                test("Cartridge complete load") {
                    var data = Data()
                    var offset: UInt64 = 0
                    while offset < size {
                        let bytes = try read(e, h, offset, Int(min(UInt64(block), size-offset)))
                        try require(!bytes.isEmpty, "Premature EOF")
                        data.append(bytes); offset += UInt64(bytes.count)
                    }
                    try require(UInt64(data.count) == size, "Incorrect file size")
                    let md5 = Insecure.MD5.hash(data: data).map { String(format: "%02x", $0) }.joined()
                    return "\(data.count) bytes loaded; MD5 \(md5)"
                }
            } else { skip("Cartridge complete load", "Safety limit 128 MiB; choose a smaller ROM") }
        } else {
            test("Disc sequential and random sector reads") {
                for i in 0..<64 {
                    let offset = min(size-1, UInt64(i)*2048)
                    let data = try read(e, h, offset, 2048)
                    try require(data.count == Int(min(2048, size-offset)), "Incorrect sequential read")
                }
                for i in 0..<24 {
                    let offset = (UInt64(i)*104729*2048) % size
                    let data = try read(e, h, offset, 2048)
                    try require(data.count == Int(min(2048, size-offset)), "Incorrect seek read")
                    if i == 7 { Thread.sleep(forTimeInterval: 0.6) }
                }
                return "64 sequential and 24 deterministic random reads"
            }
        }
        if size <= 128 * 1048576, let expected = rom.md5_hash, expected.count == 32 {
            test("Catalog checksum integrity") {
                var digest = Insecure.MD5()
                var offset: UInt64 = 0
                while offset < size {
                    let data = try read(e, h, offset, Int(min(UInt64(block), size-offset)))
                    try require(!data.isEmpty, "Premature EOF")
                    digest.update(data: data); offset += UInt64(data.count)
                }
                let actual = digest.finalize().map { String(format: "%02x", $0) }.joined()
                try require(actual.lowercased() == expected.lowercased(), "MD5 mismatch")
                return actual
            }
        } else { skip("Catalog checksum integrity", "No MD5 or file exceeds 128 MiB full verification limit") }
        test("Concurrent identical reads") {
            let n = Int(min(size, 2048))
            let results = ConcurrentReads()
            DispatchQueue.concurrentPerform(iterations: 4) { _ in
                do { results.add(try self.read(e, h, 0, n)) } catch { results.fail() }
            }
            try require(results.valid(count: 4, length: n), "Concurrent reads differ or failed")
            return "Four concurrent callers returned identical data; deduplication not independently asserted"
        }
        if size > UInt64(capacity + block) {
            test("Cache pressure and eviction") {
                let before = try cacheStats()
                for offset in stride(from: 0, through: capacity + block, by: block) {
                    _ = try read(e, h, UInt64(offset), 1)
                }
                let after = try cacheStats()
                guard let bytes = after["cached_bytes"] as? NSNumber,
                      let old = before["evictions"] as? NSNumber, let new = after["evictions"] as? NSNumber else { throw EngineFailure(message: "Cache counters unavailable") }
                try require(bytes.uint64Value <= UInt64(capacity) && new.uint64Value > old.uint64Value, "Capacity or eviction assertion failed")
                return "Cached bytes \(bytes), evictions increased"
            }
        } else { skip("Cache pressure and eviction", "ROM does not exceed cache") }
        skip("Malformed ranges, remote mutation, cancellation", "Requires controlled server fixture; not asserted on live library")
        let final = try stats()
        return "Elapsed \(Date().timeIntervalSince(start)) seconds\nBefore: \(baseline)\nAfter: \(final)"
    }
}
final class ConcurrentReads: @unchecked Sendable {
    private let lock = NSLock()
    private var values = [Data]()
    private var failed = false
    func add(_ data: Data) { lock.lock(); defer { lock.unlock() }; values.append(data) }
    func fail() { lock.lock(); defer { lock.unlock() }; failed = true }
    func valid(count: Int, length: Int) -> Bool {
        lock.lock(); defer { lock.unlock() }
        return !failed && values.count == count && values.allSatisfy { $0.count == length && $0 == values.first }
    }
}
@main struct ValidatorApp: App {
    var body: some Scene { WindowGroup { ContentView() } }
}
struct ContentView: View {
    @State private var engine = Engine()
    @State private var server = ""
    @State private var username = ""
    @State private var password = ""
    @State private var allowHTTP = false
    @State private var cache = 64
    @State private var busy = false
    @State private var connected = false
    @State private var status = "Not tested"
    @State private var initializationResult = "Not tested"
    @State private var connectionResult = "Not tested"
    @State private var files = [ROM]()
    @State private var selected: ROM?
    @State private var search = ""
    @State private var platform = ""
    @State private var cartridge = false
    @State private var results = [ResultRow]()
    @State private var statistics = ""
    var filtered: [ROM] { files.filter { (platform.isEmpty || $0.platform_slug == platform) && (search.isEmpty || $0.filename.localizedCaseInsensitiveContains(search)) } }
    var report: String {
        let rows = (try? JSONEncoder().encode(results)).flatMap { String(data: $0, encoding: .utf8) } ?? "[]"
        return "RomM-On-Demand Engine Validator\nEngine: \(String(cString: romm_version_string())) ABI \(romm_abi_version())\nInitialization: \(initializationResult)\nConnection: \(connectionResult)\nOS: \(ProcessInfo.processInfo.operatingSystemVersionString)\nPhysical RAM: \(ProcessInfo.processInfo.physicalMemory)\nCache MiB: \(cache)\nROM: \(selected?.filename ?? "none")\n\(rows)\n\(statistics)"
    }
    var body: some View {
        NavigationStack {
            Form {
                Section {
                    VStack(spacing: 8) {
                        Image("BrandLogo")
                            .resizable()
                            .scaledToFit()
                            .frame(height: 56)
                        Text("RomM-On-Demand").font(.title.bold())
                        Text("Engine Validator").font(.headline)
                    }.frame(maxWidth: .infinity)
                    Text(status)
                    Button("Test Native Engine") { smoke() }.disabled(busy)
                }
                Section("Connection") {
                    TextField("Server URL", text: $server).textInputAutocapitalization(.never).autocorrectionDisabled()
                    TextField("Username", text: $username).textInputAutocapitalization(.never)
                    SecureField("Password", text: $password)
                    Toggle("Explicitly allow unencrypted HTTP", isOn: $allowHTTP)
                    Picker("RAM cache (MiB)", selection: $cache) { ForEach([32,64,128,256], id: \.self) { Text("\($0)").tag($0) } }
                    Button("Connect & Synchronize") { connect() }.disabled(busy || connected || server.isEmpty)
                    Button("Disconnect") { disconnect() }.disabled(busy || !connected)
                }.disabled(busy)
                if connected {
                    Section("Library — \(files.count) files") {
                        Picker("Platform", selection: $platform) {
                            Text("All platforms").tag("")
                            ForEach(Array(Set(files.map(\.platform_slug))).sorted(), id: \.self) { Text($0).tag($0) }
                        }
                        TextField("Search ROM files", text: $search)
                        NavigationLink("Select ROM — \(selected?.filename ?? "None")") {
                            List(filtered) { rom in
                                Button { selected = rom } label: {
                                    VStack(alignment: .leading) {
                                        Text(rom.filename)
                                        Text("\(rom.platform_slug) • \(rom.size_bytes) bytes").font(.caption)
                                        if selected == rom { Image(systemName: "checkmark") }
                                    }
                                }
                            }.navigationTitle("ROM files")
                        }
                        Picker("Simulation", selection: $cartridge) { Text("Disc").tag(false); Text("Cartridge").tag(true) }.pickerStyle(.segmented)
                        Button("Run selected ROM tests") { validate() }.disabled(busy || selected == nil)
                    }.disabled(busy)
                }
                Section("Results") {
                    if busy { ProgressView() }
                    ForEach(results) { row in
                        VStack(alignment: .leading) {
                            Text("\(row.status) — \(row.test)").bold().foregroundStyle(row.status == "PASS" ? Color.green : row.status == "FAIL" ? Color.red : Color.secondary)
                            Text(row.detail).font(.caption).textSelection(.enabled)
                        }
                    }
                    Text(statistics).font(.caption.monospaced()).textSelection(.enabled)
                    ShareLink(item: report) { Label("Export report", systemImage: "square.and.arrow.up") }
                }
            }
            .navigationTitle("Engine Validator")
            .tint(Color(red: 118.0 / 255.0, green: 97.0 / 255.0, blue: 201.0 / 255.0))
            .preferredColorScheme(.dark)
        }
    }
    func smoke() {
        busy = true
        engine.queue.async {
            let result = Result { try engine.smoke() }
            DispatchQueue.main.async {
                switch result {
                case .success(let message): initializationResult = message
                case .failure(let error): initializationResult = error.localizedDescription
                }
                status = initializationResult
                busy = false
            }
        }
    }
    func connect() {
        busy = true
        let s = server, u = username, p = password, a = allowHTTP, c = cache
        engine.queue.async {
            let result = Result { try engine.connect(server: s, user: u, password: p, allowHTTP: a, cache: c) }
            DispatchQueue.main.async {
                switch result {
                case .success(let list): files = list; connected = true; status = "Connected — \(list.count) files"; password = ""
                case .failure(let error): status = error.localizedDescription
                }
                connectionResult = status
                busy = false
            }
        }
    }
    func disconnect() {
        busy = true
        engine.queue.async {
            let result = Result { try engine.disconnect() }
            DispatchQueue.main.async {
                switch result {
                case .success: connected = false; files = []; selected = nil; status = "Disconnected"
                case .failure(let error): status = error.localizedDescription
                }
                busy = false
            }
        }
    }
    func validate() {
        guard let rom = selected else { return }
        let mode = cartridge
        busy = true; results = []; statistics = ""
        engine.queue.async {
            let result = Result { try engine.validate(rom, cartridge: mode) { row in DispatchQueue.main.async { results.append(row) } } }
            DispatchQueue.main.async {
                switch result {
                case .success(let text): statistics = text
                case .failure(let error): results.append(.init(test: "Validation", status: "FAIL", detail: error.localizedDescription))
                }
                busy = false
            }
        }
    }
}
