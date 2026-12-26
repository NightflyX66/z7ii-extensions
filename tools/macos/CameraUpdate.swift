import CryptoKit
import Foundation

struct UpdateError: LocalizedError {
    let errorDescription: String?
    init(_ message: String) { errorDescription = message }
}

/// The signed bundle contains just the project modules. The host always comes
/// from a successful local build and has its own independently pinned digest.
struct CameraUpdate {
    static let filename = "Z7_2_0170.bin"
    static let moduleFolder = Bundle.main.bundleURL.appendingPathComponent("Contents/Resources/Card")
    static let version = "v" + (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?")
    static let entryFiles = ["Z72SLV.BIN", "Z72APP.BIN"] // Install the main entry last.
    static let cardModules = ["Z72MAIN.BIN", "Z72SMAIN.BIN"] + entryFiles

    let source: URL
    let names: [String]
    private let hashes: [String: String]
    var isHost: Bool { names == [Self.filename] }

    init(hostFolder: URL) {
        source = hostFolder
        names = [Self.filename]
        // Matches tools/build-master/tests/dual_host.rs for host 1.70-r5.
        hashes = [Self.filename: "5620bc096b66f702106156711cbd0994bc876408081727b5dab1f1e0d8c9d91e"]
    }

    init(calibration: Bool, folder: URL = moduleFolder, version: String = version) throws {
        source = folder
        names = (calibration ? ["Z72NPCAL.BIN"] : []) + Self.cardModules
        let manifest = try String(contentsOf: folder.appendingPathComponent("SHA256SUMS"), encoding: .utf8)
        var entries: [String: String] = [:]
        for line in manifest.split(separator: "\n") {
            let parts = line.split(separator: " ")
            guard parts.count == 2, parts[0].count == 64,
                  entries.updateValue(String(parts[0]), forKey: String(parts[1])) == nil else {
                throw UpdateError(tr("Invalid card module checksums. Rebuild Z7II Tools."))
            }
        }
        hashes = entries
        let data = try verified("VERSION", in: folder)
        guard String(decoding: data, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines) == version else {
            throw UpdateError(tr("The bundled module version does not match the app. Rebuild Z7II Tools."))
        }
    }

    private func verified(_ name: String, in folder: URL) throws -> Data {
        let url = folder.appendingPathComponent(name)
        let bytes = try Data(contentsOf: url, options: .uncached)
        let digest = SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined()
        guard digest == hashes[name] else {
            throw UpdateError(tr("SHA-256 verification failed for %@. Do not use this file.", name))
        }
        return bytes
    }

    /// Use a volume root only through the explicit card workflow.
    static func checkDestination(_ url: URL, card: Bool) throws {
        let directory = url.resolvingSymlinksInPath()
        let values = try directory.resourceValues(forKeys: [.volumeURLKey, .volumeIsLocalKey, .volumeIsEjectableKey,
            .volumeIsRemovableKey, .volumeIsInternalKey, .volumeIsReadOnlyKey])
        let root = values.volume?.resolvingSymlinksInPath().path == directory.path
        if !card {
            if root { throw UpdateError(tr("Choose a folder on your Mac. Use Copy to Card for a memory card.")) }
            return
        }
        guard root, values.volumeIsLocal == true, values.volumeIsReadOnly == false,
              values.volumeIsEjectable == true || values.volumeIsRemovable == true || values.volumeIsInternal == false else {
            throw UpdateError(tr("Select the top level of a writable camera card in the card reader."))
        }
        var fs = statfs()
        guard statfs(directory.path, &fs) == 0 else { throw UpdateError(tr("Cannot read the card volume.")) }
        let format = withUnsafeBytes(of: &fs.f_fstypename) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        guard ["exfat", "msdos"].contains(format.lowercased()) else {
            throw UpdateError(tr("Choose an exFAT or FAT32 card formatted by the camera."))
        }
    }

    struct Plan: Equatable {
        let directory: URL
        let device: UInt64
        let inode: UInt64
        let previous: [String]
    }

    /// Review all affected names before the user confirms, then compare again
    /// just before publishing. Never replace or relocate a firmware file.
    func review(_ directory: URL, allowBackup: Bool) throws -> Plan {
        let fm = FileManager.default
        let attrs = try fm.attributesOfItem(atPath: directory.path)
        guard attrs[.type] as? FileAttributeType == .typeDirectory,
              let device = attrs[.systemNumber] as? NSNumber, let inode = attrs[.systemFileNumber] as? NSNumber else {
            throw UpdateError(tr("The destination folder is unavailable."))
        }
        let contents = try fm.contentsOfDirectory(atPath: directory.path)
        if let update = contents.first(where: { $0.uppercased().hasPrefix("Z7_2_") && $0.lowercased().hasSuffix(".bin") }) {
            throw UpdateError(tr("Move %@ off the card or choose a different folder before continuing.", update))
        }
        let affected = isHost ? Self.entryFiles : names
        let previous = contents.filter { affected.contains($0.uppercased()) }.sorted()
        for file in previous {
            guard allowBackup else { throw UpdateError(tr("%@ already exists. Choose a different folder.", file)) }
            let item = try fm.attributesOfItem(atPath: directory.appendingPathComponent(file).path)
            guard item[.type] as? FileAttributeType == .typeRegular else {
                throw UpdateError(tr("The existing %@ is not a regular file. Check the card first.", file))
            }
        }
        return Plan(directory: directory, device: device.uint64Value, inode: inode.uint64Value, previous: previous)
    }

    /// Stage and check all new files before moving the old files. All renames
    /// stay on the same volume. A retained backup also allows manual rollback.
    func copy(_ plan: Plan) throws -> String {
        let fm = FileManager.default
        let root = plan.directory
        let token = UUID().uuidString
        let staging = root.appendingPathComponent(".z7ii-\(token)")
        let backup = root.appendingPathComponent("Z7II Backup \(token.prefix(8))")
        func recheck() throws {
            guard try review(root, allowBackup: !plan.previous.isEmpty) == plan else {
                throw UpdateError(tr("The destination changed. Choose the card again."))
            }
        }
        try recheck()
        try fm.createDirectory(at: staging, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: staging) }
        for name in names {
            let data = try verified(name, in: source)
            let url = staging.appendingPathComponent(name)
            try data.write(to: url, options: .withoutOverwriting)
            let handle = try FileHandle(forWritingTo: url)
            try handle.synchronize()
            try handle.close()
            _ = try verified(name, in: staging)
        }
        try recheck()
        if !plan.previous.isEmpty { try fm.createDirectory(at: backup, withIntermediateDirectories: false) }
        var moved: [String] = []
        var written: [String] = []
        do {
            for file in plan.previous {
                try fm.moveItem(at: root.appendingPathComponent(file), to: backup.appendingPathComponent(file))
                moved.append(file)
            }
            for name in names {
                try fm.moveItem(at: staging.appendingPathComponent(name), to: root.appendingPathComponent(name))
                written.append(name)
                _ = try verified(name, in: root)
            }
        } catch {
            for name in written.reversed() {
                try? fm.moveItem(at: root.appendingPathComponent(name), to: staging.appendingPathComponent(name))
            }
            for file in moved.reversed() {
                try? fm.moveItem(at: backup.appendingPathComponent(file), to: root.appendingPathComponent(file))
            }
            let note = moved.isEmpty ? "" : tr(" Check %@ for any files that could not be restored.", backup.lastPathComponent)
            throw UpdateError(tr("Copy failed. Do not use the card until you check it.") + note + " " + error.localizedDescription)
        }
        return moved.isEmpty ? "" : tr("Previous files are in %@ on the card.", backup.lastPathComponent)
    }
}
