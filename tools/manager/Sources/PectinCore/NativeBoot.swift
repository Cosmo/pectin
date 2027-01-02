import Foundation

// Use the checkout's reviewed discovery functions. Pass their verified bytes to
// bash so the administrator prompt cannot race a change to a script on disk.
enum NativeBoot {
    static let helperHash = "99d24702af1d4eccdd1c79e0cdbf995353a54ed98a0120b67442d2390ceae6d4"
    static func program(commands: String = commands) throws -> String {
        guard let url = Bundle.main.url(forResource: "pectin-boot", withExtension: nil) else {
            throw ManagerError("Use the packaged Pectin Manager app to manage BOOT.")
        }
        let helper = try String(contentsOf: url, encoding: .utf8).replacingOccurrences(of: "\r\n", with: "\n")
        try require(Data(helper.utf8).sha256 == helperHash, "The bundled BOOT utility has changed.")
        return "source /dev/stdin <<'PECTIN_TOOL'\n" + helper + "PECTIN_TOOL\n" + actions + "\n" + commands
    }

    static func inspect() throws -> Volume {
        #if arch(arm64)
        let args = ["-p", "-c", try program(), "PectinManager", "status"]
        return try Volume(report: run("/bin/bash", args))
        #else
        throw ManagerError("Native BOOT access requires a Raspberry Pi.")
        #endif
    }

    static func change(_ operation: String, _ volume: Volume, extra: [String] = []) throws {
        #if arch(arm64)
        let args = ["-e", authorize, "--", try program(), "PectinManager", operation, volume.identity] + extra
        _ = try run("/usr/bin/osascript", args)
        #else
        throw ManagerError("Native BOOT access requires a Raspberry Pi.")
        #endif
    }

    static func pair(_ operation: PairOperation, volume: Volume, kit: PairKit) throws -> String {
        #if arch(arm64)
        let guardDrive = """
        [[ $identity == "$2" && -n $mount_point && $writable == true ]] || fail 'Drive changed. Refresh BOOT.'
        [[ $(shasum -a 256 "$mount_point/\(kit.folder)/update.sh" | cut -c1-64) == \(kit.digest) ]] ||
            fail 'Package changed. Check it again.'
        set -- "$1"
        """
        // Pass paths as a quoted positional argument, never as part of the program.
        let guardLocal = """
        [[ $identity == "$2" && -n $mount_point && $writable == true ]] || fail 'Drive changed. Refresh BOOT.'
        readonly local_pair="$3"
        set -- "$1"
        """
        let checks = kit.recovery == nil ? guardDrive : guardLocal
        let script = try program(commands: checks + "\n" + kit.program)
        var args = [script, "Pectin-Manager", operation.rawValue, volume.identity]
        if let folder = kit.recovery { args.append(folder.path) }
        if operation == .check { return try run("/bin/bash", ["-p", "-c"] + args) }
        return try run("/usr/bin/osascript", ["-e", authorize, "--"] + args)
        #else
        throw ManagerError("Native updates require a Raspberry Pi.")
        #endif
    }

    private static func run(_ executable: String, _ arguments: [String]) throws -> String {
        let process = Process(), pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: executable)
        process.currentDirectoryURL = URL(fileURLWithPath: "/")
        process.arguments = arguments
        process.standardOutput = pipe
        process.standardError = pipe
        process.standardInput = FileHandle.nullDevice
        try process.run()
        let output = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        process.waitUntilExit()
        if process.terminationStatus != 0 {
            if output.contains("(-128)") { throw ManagerError("Authorization cancelled.") }
            let reason = output.trimmingCharacters(in: .whitespacesAndNewlines)
            throw ManagerError(reason.isEmpty ? "BOOT operation failed." : String(reason.prefix(380)))
        }
        return output
    }

    private static let authorize = """
    on run args
        set cmd to "/bin/bash -p -c"
        repeat with arg in args
            set cmd to cmd & " " & quoted form of (contents of arg)
        end repeat
        do shell script cmd with administrator privileges
    end run
    """

    // Never take a mounted path, executable or shell fragment from the UI.
    private static let actions = #"""
    cd /
    check_platform
    probe() {
        local parent root store info
        parent=$(current_drive)
        root=$(diskutil info -plist /)
        store=$(field "$root" APFSPhysicalStores.0.APFSPhysicalStore)
        info=$(diskutil info -plist "$store")
        [[ $(field "$info" ParentWholeDisk) == "$parent" ]] || fail 'System disk changed'
        system_id=$(field "$info" DiskUUID | tr a-f A-F)
        discover "$parent"
        [[ -n $device && -n $partition && -n $volume ]] || fail 'Missing BOOT identity'
        identity="$device:$system_id:$partition:$volume"
        if [[ -n $mount_point ]]; then
            [[ $mount_point == /Volumes/* && -d $mount_point && ! -L $mount_point ]] || fail 'Unexpected BOOT mount'
            info=$(diskutil info -plist "$mount_point")
            [[ $(field "$info" DeviceIdentifier) == "$device" ]] || fail 'BOOT mount changed'
        fi
    }
    probe
    """#

    private static let commands = #"""
    if [[ $1 == status ]]; then
        printf '%s\n%s\n%s\n%s\n%s\n%s' "$device" "$system_id" "$partition" "$volume" "$writable" "$mount_point"
        exit 0
    fi
    [[ $EUID == 0 && $identity == "$2" ]] || fail 'Drive changed. Refresh BOOT.'
    case "$1" in
        mount|unmount)
            main "$1" "$device"
            ;;
        save)
            [[ $# == 7 && $writable == true && -n $mount_point ]] || fail 'BOOT is not writable'
            case "$3" in
                config.txt) other=cmdline.txt; limit=65536 ;;
                cmdline.txt) other=config.txt; limit=1024 ;;
                *) fail 'Unknown setting' ;;
            esac
            [[ $4 =~ ^[A-F0-9-]{36}$ ]] || fail 'Invalid temporary file'
            input=/private/tmp/pectin-manager-$4
            [[ -f $input && ! -L $input && $(stat -f %z "$input") -le $limit ]] || fail 'Invalid input'
            hash() { [[ -f $1 && ! -L $1 ]] && shasum -a 256 "$1" | cut -c1-64; }
            base=$mount_point
            verify_originals() {
                [[ $identity == "$2" && $mount_point == "$base" && $writable == true &&
                   $(hash "$base/$3") == "$5" && $(hash "$base/$other") == "$6" ]] ||
                    fail 'Settings changed. Reload before saving.'
            }
            verify_originals "$@"
            temp=$(mktemp "$base/.pectin-config.XXXXXXXX")
            trap 'rm -f "$temp"' EXIT
            head -c "$limit" "$input" > "$temp"
            [[ $(hash "$temp") == "$7" ]] || fail 'New file checksum mismatch'
            sync
            probe
            verify_originals "$@"
            mv -f "$temp" "$base/$3"
            trap - EXIT
            sync
            [[ $(hash "$base/$3") == "$7" ]] || fail 'Read-back failed. Check the saved copy.'
            ;;
        *) fail 'Unknown action' ;;
    esac
    """#
}
