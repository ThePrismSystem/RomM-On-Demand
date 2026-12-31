import SwiftUI
import Foundation
import RomMOnDemand

struct ROM: Codable, Identifiable, Hashable {
    let file_id: UInt64
    let filename: String
    let platform_slug: String
    let size_bytes: UInt64
    let md5_hash: String?
    let category: String?
    var contentCategory: String { category ?? "unclassified" }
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
    func connect(server: String, user: String, password: String, allowHTTP: Bool, cache: Int, emit: @escaping (ResultRow) -> Void) throws -> [ROM] {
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
        let settings = "{\"cache\":{\"max_size_mib\":\(cache),\"block_size_mib\":1}}"
        try check(settings.withCString { romm_engine_set_settings(e, $0) })
        try check(server.withCString { s in user.withCString { u in password.withCString { p in romm_engine_configure_session(e, s, u, p, allowHTTP ? 1 : 0) } } })
        try check(romm_engine_connect(e, 1))
        let sink = ValidationSink(emit)
        let rc = validator_check_catalog(e, validationCallback, Unmanaged.passUnretained(sink).toOpaque())
        guard rc == 0 else {
            _ = romm_engine_disconnect(e)
            throw EngineFailure(message: "Catalog validation failed")
        }
        return try JSONDecoder().decode([ROM].self, from: json(romm_engine_list_content))
    }
    func disconnect() throws { try check(romm_engine_disconnect(try initialize())) }
    func validate(_ file: ROM, emit: @escaping (ResultRow) -> Void) throws -> Bool {
        let e = try initialize()
        let sink = ValidationSink(emit)
        let rc = validator_check_file(e, file.file_id, validationCallback, Unmanaged.passUnretained(sink).toOpaque())
        return rc == 0
    }
}
private final class ValidationSink {
    let emit: (ResultRow) -> Void
    init(_ emit: @escaping (ResultRow) -> Void) { self.emit = emit }
}
private let validationCallback: validator_report_fn = { context, name, status, detail in
    guard let context, let name, let status, let detail else { return }
    Unmanaged<ValidationSink>.fromOpaque(context).takeUnretainedValue().emit(
        ResultRow(test: String(cString: name), status: String(cString: status), detail: String(cString: detail)))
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
    @State private var category = ""
    @State private var results = [ResultRow]()
    @State private var reportStatus = ""
    var filtered: [ROM] { files.filter { (category.isEmpty || $0.contentCategory == category) && (platform.isEmpty || $0.platform_slug == platform) && (search.isEmpty || $0.filename.localizedCaseInsensitiveContains(search)) } }
    var report: String {
        let rows = (try? JSONEncoder().encode(results)).flatMap { String(data: $0, encoding: .utf8) } ?? "[]"
        return "RomM-On-Demand Validator 1.2.0\nEngine: \(String(cString: romm_version_string())) ABI \(romm_abi_version())\nInitialization: \(initializationResult)\nConnection: \(connectionResult)\nOS: \(ProcessInfo.processInfo.operatingSystemVersionString)\nPhysical RAM: \(ProcessInfo.processInfo.physicalMemory)\nCache MiB: \(cache)\nContent: \(selected?.filename ?? "none")\n\(rows)"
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
                        Text("RomM-On-Demand").font(.custom("NotoSans-Bold", size: 26, relativeTo: .title))
                        Text("Engine Validator 1.2.0").font(.custom("NotoSans-Medium", size: 17, relativeTo: .headline))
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
                        Picker("Content", selection: $category) {
                            Text("All content").tag("")
                            ForEach(["game","update","dlc","firmware","unclassified"], id: \.self) { Text($0.capitalized).tag($0) }
                        }
                        Picker("Platform", selection: $platform) {
                            Text("All platforms").tag("")
                            ForEach(Array(Set(files.map(\.platform_slug))).sorted(), id: \.self) { Text($0).tag($0) }
                        }
                        TextField("Search content", text: $search)
                        NavigationLink("Select content — \(selected?.filename ?? "None")") {
                            List(filtered) { rom in
                                Button { selected = rom } label: {
                                    VStack(alignment: .leading) {
                                        Text(rom.filename)
                                        Text("\(rom.platform_slug) • \(rom.contentCategory) • \(rom.size_bytes) bytes").font(.custom("NotoSans-Regular", size: 12, relativeTo: .caption))
                                        if selected == rom { Image(systemName: "checkmark") }
                                    }
                                }
                            }.navigationTitle("Content files")
                        }
                        Button("Run validation") { validate() }.disabled(busy || selected == nil)
                    }.disabled(busy)
                }
                Section("Results") {
                    if busy { ProgressView() }
                    ForEach(results) { row in
                        VStack(alignment: .leading) {
                            Text("\(row.status) — \(row.test)").font(.custom("NotoSans-Bold", size: 16, relativeTo: .body)).foregroundStyle(row.status == "PASS" ? Color.green : row.status == "FAIL" ? Color.red : Color.secondary)
                            Text(row.detail).font(.custom("NotoSansMono-Regular", size: 12, relativeTo: .caption)).textSelection(.enabled)
                        }
                    }
                    Button("Save report to Files") { saveReport() }.disabled(busy)
                    if !reportStatus.isEmpty { Text(reportStatus).font(.caption) }
                    ShareLink(item: report) { Label("Export report", systemImage: "square.and.arrow.up") }.disabled(busy)
                }
            }
            .font(.custom("NotoSans-Regular", size: 16, relativeTo: .body))
            .scrollContentBackground(.hidden)
            .background(Color(red: 24.0/255, green: 27.0/255, blue: 37.0/255))
            .navigationTitle("Engine Validator")
            .tint(Color(red: 118.0 / 255.0, green: 97.0 / 255.0, blue: 201.0 / 255.0))
            .preferredColorScheme(.dark)
        }
    }
    func saveReport() {
        do {
            let root = try FileManager.default.url(for: .documentDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
            let directory = root.appendingPathComponent("Reports", isDirectory: true)
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let formatter = DateFormatter()
            formatter.locale = Locale(identifier: "en_US_POSIX")
            formatter.dateFormat = "yyyyMMdd-HHmmss-SSS"
            let url = directory.appendingPathComponent("RomM-On-Demand-Validator-"+formatter.string(from: Date())+".txt")
            try report.write(to: url, atomically: true, encoding: .utf8)
            reportStatus = "Saved to Files / RomM-On-Demand Validator / Reports / "+url.lastPathComponent
        } catch { reportStatus = "Save failed: "+error.localizedDescription }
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
        busy = true; results = []; reportStatus = ""
        let s = server, u = username, p = password, a = allowHTTP, c = cache
        engine.queue.async {
            let result = Result { try engine.connect(server: s, user: u, password: p, allowHTTP: a, cache: c) { row in DispatchQueue.main.async { results.append(row) } } }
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
        busy = true
        engine.queue.async {
            let result = Result { try engine.validate(rom) { row in DispatchQueue.main.async { results.append(row) } } }
            DispatchQueue.main.async {
                switch result {
                case .success(let passed): status = passed ? "Validation passed" : "Validation completed with failures"
                case .failure(let error): results.append(.init(test: "Validation", status: "FAIL", detail: error.localizedDescription))
                }
                busy = false
            }
        }
    }
}
