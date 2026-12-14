import CXBuild
#if canImport(Darwin)
import Darwin
#elseif canImport(Glibc)
import Glibc
#endif

func string(_ pointer: UnsafePointer<CChar>?) -> String {
    guard let pointer else { return "" }
    return String(cString: pointer)
}

func environmentValue(_ name: String) -> String? {
    guard let value = getenv(name) else { return nil }
    return String(cString: value)
}

func printJSON(_ pointer: UnsafeMutablePointer<CChar>?) {
    guard let pointer else {
        print("{}")
        return
    }
    print(String(cString: pointer))
    xbuild_free_string(pointer)
}

func usage() {
    print("""
    xbuild — cross-platform Xcode alternative

    USAGE: xbuild <command>

    COMMANDS:
      version                         Print the backend version
      doctor                          Show the active toolchain and backends
      new <Name> [--path <dir>]       Create a minimal SwiftUI Hello World
                                    project (project.yml + Sources)
      inspect <path>                  Inspect an .xcodeproj, SwiftPM or Cargo project
      build <path> [--release]        Build a project
      devices                         List connected iOS devices
      sign <app> --p12 <file> --profile <file> [--password <pw>]
                                    Sign an .app/.ipa with simpleidevice/zsign
                                    (password also read from XBUILD_P12_PASSWORD
                                    or the prompt)
      sign <app> --adhoc             Ad-hoc sign without an identity
      install <app> --udid <id> [--p12 <file> --profile <file> | --adhoc]
                                    Sign (when requested) and install an
                                    .ipa/.app on a device
      secret set <service> <account>  Store a secret (reads stdin when omitted)
      secret get <service> <account>  Load a secret
      secret delete <service> <account>
      settings                         Show settings, paths and the SDK directory
      settings get <key>               Read one setting
      settings set <key> <value>       Write one setting
      settings unset <key>             Remove one setting
      sdk install <archive|dir>        Extract an SDK (.xip/.zip/.tar.*) or link a
                                    .sdk directory into the SDK folder and
                                    record it in settings
      sdk list                         SDKs installed in the SDK folder
      sdk dir                          Print the SDK folder
    """)
}

func optionValue(_ args: [String], _ name: String) -> String? {
    guard let index = args.firstIndex(of: name), index + 1 < args.count else { return nil }
    return args[index + 1]
}

func sign(appPath: String, args: [String]) -> Int32 {
    let adhoc = args.contains("--adhoc")
    let p12 = optionValue(args, "--p12")
    let profile = optionValue(args, "--profile")
    var error = [CChar](repeating: 0, count: 1024)

    if adhoc {
        let status = xbuild_app_sign(appPath, nil, nil, nil, &error, error.count)
        if status != 0 {
            print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        print("ad-hoc signed \(appPath)")
        return 0
    }

    guard let p12 else { print("missing --p12 (or pass --adhoc)"); return 1 }
    guard let profile else { print("missing --profile (or pass --adhoc)"); return 1 }

    var password = optionValue(args, "--password")
        ?? environmentValue("XBUILD_P12_PASSWORD")
        ?? ""
    if password.isEmpty && isatty(STDIN_FILENO) != 0 {
        print("P12 password: ", terminator: "")
        password = readLine() ?? ""
    }

    let status = xbuild_app_sign(appPath, p12, password, profile, &error, error.count)
    if status != 0 {
        print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
        return status
    }
    print("signed \(appPath)")
    return 0
}

func settingsValue(_ key: String, capacity: Int = 4096) -> String? {
    var buffer = [CChar](repeating: 0, count: capacity)
    let n = xbuild_settings_get(key, &buffer, buffer.count)
    guard n >= 0 else { return nil }
    return string(buffer.withUnsafeBufferPointer { $0.baseAddress })
}

func settingsCommand(_ args: [String]) -> Int32 {
    guard let action = args.first else {
        print("settings: \(string(xbuild_settings_path()))")
        print("sdks:     \(string(xbuild_settings_sdk_dir()))")
        printJSON(xbuild_settings_json())
        return 0
    }
    switch action {
    case "path":
        print(string(xbuild_settings_path()))
        return 0
    case "get":
        guard args.count >= 2 else { usage(); return 1 }
        guard let value = settingsValue(args[1]) else {
            print("\(args[1]) is not set")
            return 1
        }
        print(value)
        return 0
    case "set":
        guard args.count >= 3 else { usage(); return 1 }
        guard xbuild_settings_set(args[1], args[2]) == 0 else {
            print("could not write \(string(xbuild_settings_path()))")
            return 1
        }
        return 0
    case "unset":
        guard args.count >= 2 else { usage(); return 1 }
        guard xbuild_settings_unset(args[1]) == 0 else {
            print("could not write \(string(xbuild_settings_path()))")
            return 1
        }
        return 0
    default:
        usage()
        return 1
    }
}

func sdkCommand(_ args: [String]) -> Int32 {
    guard let action = args.first else { usage(); return 1 }
    switch action {
    case "install", "extract":
        guard args.count >= 2 else { usage(); return 1 }
        var error = [CChar](repeating: 0, count: 1024)
        guard let json = xbuild_sdk_extract_json(args[1], &error, error.count) else {
            print("sdk install failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return 1
        }
        printJSON(json)
        return 0
    case "list":
        printJSON(xbuild_sdk_list_json())
        return 0
    case "dir", "path":
        print(string(xbuild_settings_sdk_dir()))
        return 0
    default:
        usage()
        return 1
    }
}

func run() -> Int32 {
    var args = Array(CommandLine.arguments.dropFirst())
    guard let command = args.first else {
        usage()
        return 1
    }
    args.removeFirst()

    switch command {
    case "version":
        print(string(xbuild_core_version()))
        return 0
    case "doctor":
        print("version:   \(string(xbuild_core_version()))")
        print("platform:  \(string(xbuild_core_platform()))")
        print("apple:     \(string(xbuild_apple_platform()))")
        print("security:  \(string(xbuild_security_backend()))")
        let bundle = string(xbuild_apple_bundle_path())
        print("bundle:    \(bundle.isEmpty ? "(none)" : bundle)")
        print("settings:  \(string(xbuild_settings_path()))")
        let sdk = settingsValue("sdk.ios") ?? "(none)"
        print("sdk:       \(sdk)")
        return 0
    case "new":
        guard let name = args.first else { usage(); return 1 }
        let directory = optionValue(args, "--path") ?? name
        var error = [CChar](repeating: 0, count: 1024)
        guard let json = xbuild_project_new_json(
            directory, name, &error, error.count
        ) else {
            print("new failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return 1
        }
        printJSON(json)
        return 0
    case "inspect":
        guard let path = args.first else { usage(); return 1 }
        printJSON(xbuild_project_inspect_json(path))
        return 0
    case "devices":
        printJSON(xbuild_device_list_json())
        return 0
    case "sign":
        guard let appPath = args.first else { usage(); return 1 }
        args.removeFirst()
        return sign(appPath: appPath, args: args)
    case "install":
        guard let appPath = args.first else { usage(); return 1 }
        args.removeFirst()
        func option(_ name: String) -> String? { optionValue(args, name) }
        guard let udid = option("--udid") else { print("missing --udid"); return 1 }
        if args.contains("--p12") || args.contains("--adhoc") {
            let signStatus = sign(appPath: appPath, args: args)
            if signStatus != 0 { return signStatus }
        }
        var error = [CChar](repeating: 0, count: 1024)
        let status = xbuild_device_install(udid, appPath, &error, error.count)
        if status != 0 {
            print("install failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        print("install finished")
        return 0
    case "build":
        guard let path = args.first else { usage(); return 1 }
        let configuration = args.contains("--release") ? "Release" : "Debug"
        func option(_ name: String) -> String? {
            guard let index = args.firstIndex(of: name), index + 1 < args.count else { return nil }
            return args[index + 1]
        }
        let sdk = option("--sdk")
        let destination = option("--destination")
        let derivedData = option("--derived-data")
        var error = [CChar](repeating: 0, count: 1024)
        let status = xbuild_project_build(
            path, configuration, sdk, destination, derivedData, &error, error.count
        )
        if status != 0 {
            print("build failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        print("build finished")
        return 0
    case "settings":
        return settingsCommand(args)
    case "sdk":
        return sdkCommand(args)
    case "secret":
        guard args.count >= 3 else { usage(); return 1 }
        let action = args[0], service = args[1], account = args[2]
        switch action {
        case "set":
            var secret = args.count >= 4 ? args[3] : ""
            if secret.isEmpty {
                secret = readLine() ?? ""
            }
            return xbuild_security_store(service, account, secret) == 0 ? 0 : 1
        case "get":
            var buffer = [CChar](repeating: 0, count: 4096)
            let n = xbuild_security_load(service, account, &buffer, buffer.count)
            guard n >= 0 else { return 1 }
            print(string(buffer.withUnsafeBufferPointer { $0.baseAddress }))
            return 0
        case "delete":
            return xbuild_security_delete(service, account) == 0 ? 0 : 1
        default:
            usage()
            return 1
        }
    default:
        usage()
        return 1
    }
}

exit(run())
