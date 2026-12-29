// pectin-fan: apply the configured curve (run by launchd as root) or show it.
import Foundation

@main
enum Tool {
    static func main() {
        let command = CommandLine.arguments.dropFirst().first ?? "status"
        // The SMC service can appear a little after launchd starts at boot.
        var smc = SMC()
        for _ in 0..<30 where smc?.read() == nil {
            sleep(1)
            smc = SMC()
        }
        guard let smc, let current = smc.read() else {
            fail("this kernel has no live fan curve")
        }
        switch command {
        case "status":
            print("curve: \(current.isEmpty ? "firmware" : format(current))")
        case "apply":
            guard let config = Config.load() else { fail("cannot read \(Config.path)") }
            let curve = config.active(hour: Calendar.current.component(.hour, from: Date()))
            if curve != current, !smc.write(curve) { fail("the kernel refused the curve (are you root?)") }
            print("curve: \(curve.isEmpty ? "firmware" : format(curve))")
        default:
            fail("usage: pectin-fan [status | apply]")
        }
    }

    static func fail(_ message: String) -> Never {
        FileHandle.standardError.write(Data("pectin-fan: \(message)\n".utf8))
        exit(1)
    }
}
