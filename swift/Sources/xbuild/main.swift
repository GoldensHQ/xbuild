import CXBuild
import Foundation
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
      inspect <path>                  Inspect a project (.xcodeproj, project.yml,
                                    xbuild_version YAML, SwiftPM or Cargo)
      build <path> [--release]        Build a project
      build <path> [--release] [--ipa [path]]
                                    Package the built app as an .ipa
      build <path> [--release] [--ipa [path]]
                                    Build and package the app as an .ipa      run <path> [--release]           Build and run a project (SwiftPM/Cargo:
                                    run the executable; iOS: install and
                                    launch on a device)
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
      anisette servers                List SideStore anisette servers
      anisette check [--state <path>]  Verify anisette client info/headers
      appleid login <email> [--password <pw>|--password-stdin|--keyring]
                                    [--save-password] [--state <path>]
      developer teams <email> ...      List developer teams for an Apple ID
      developer register <email> <team> <udid> ...
                                    Register a device with a team
      developer certificate <email> <team> [--out-dir <dir>] [--machine-name <name>]
                                    Create a free development certificate
      developer profile <email> <team> <bundle-id> [--name <name>] [--out-dir <dir>]
                                    Create an App ID and download its profile
    """)
}

func optionValue(_ args: [String], _ name: String) -> String? {
    guard let index = args.firstIndex(of: name), index + 1 < args.count else { return nil }
    return args[index + 1]
}

func signWithAppleId(appPath: String, args: [String]) -> Int32 {
    guard let appleId = optionValue(args, "--apple-id") else { print("missing --apple-id value"); return 1 }
    let outDir = optionValue(args, "--out-dir") ?? string(xbuild_settings_signing_dir())
    let refresh = args.contains("--refresh")
    var team = optionValue(args, "--team") ?? settingsValue("apple.team")
    var bundleId = optionValue(args, "--bundle-id")
    if bundleId == nil || bundleId!.isEmpty {
        bundleId = bundleIdentifier(ofApp: appPath)
    }
    guard let originalBundleId = bundleId, !originalBundleId.isEmpty else {
        print("missing --bundle-id")
        return 1
    }

    // If we already have signing materials for a known team, skip Apple network calls entirely.
    if let knownTeam = team {
        let transformed = originalBundleId.hasPrefix("XBUILD-\(knownTeam).")
            ? originalBundleId
            : "XBUILD-\(knownTeam).\(originalBundleId)"
        let certPath = outDir + "/apple_\(knownTeam)_certificate.pem"
        let keyPath = outDir + "/apple_\(knownTeam)_private.key"
        let profilePath = outDir + "/\(transformed).mobileprovision"
        if !refresh &&
            FileManager.default.fileExists(atPath: certPath) &&
            FileManager.default.fileExists(atPath: keyPath) &&
            FileManager.default.fileExists(atPath: profilePath) {
            print("using existing signing materials in \(outDir)")
            let signArgs = ["--cert", certPath, "--key", keyPath, "--profile", profilePath, "--bundle-id", transformed]
            return sign(appPath: appPath, args: signArgs)
        }
    }

    guard let password = appleIdPassword(args: args, appleId: appleId) else { print("missing password"); return 1 }
    if team == nil {
        var error = [CChar](repeating: 0, count: 1024)
        guard let json = xbuild_developer_list_teams_json(appleId, password, optionValue(args, "--state") ?? "", &error, error.count) else {
            print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return 1
        }
        if let data = String(cString: json).data(using: .utf8),
           let arr = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]],
           let first = arr.first,
           let id = first["teamId"] as? String {
            team = id
            xbuild_free_string(json)
        } else {
            xbuild_free_string(json)
            print("sign failed: no teams found")
            return 1
        }
    }
    guard let resolvedTeam = team else { print("missing team"); return 1 }
    _ = xbuild_settings_set("apple.team", resolvedTeam)
    // Free/personal-team profiles are signed under a derived bundle id.
    // Avoid double-prefixing when signing an app that is already signed.
    let transformedBundleId: String
    if originalBundleId.hasPrefix("XBUILD-\(resolvedTeam).") {
        transformedBundleId = originalBundleId
    } else {
        transformedBundleId = "XBUILD-\(resolvedTeam).\(originalBundleId)"
    }
    let expectedCertPath = outDir + "/apple_\(resolvedTeam)_certificate.pem"
    let expectedKeyPath = outDir + "/apple_\(resolvedTeam)_private.key"
    let expectedProfilePath = outDir + "/\(transformedBundleId).mobileprovision"
    let hasCert = !refresh && FileManager.default.fileExists(atPath: expectedCertPath) && FileManager.default.fileExists(atPath: expectedKeyPath)
    let hasProfile = !refresh && FileManager.default.fileExists(atPath: expectedProfilePath)

    if hasCert && hasProfile {
        print("using existing signing materials in \(outDir)")
    } else {
        if let udid = optionValue(args, "--udid") {
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_developer_register_device(appleId, password, resolvedTeam, udid, optionValue(args, "--state") ?? "", &error, error.count)
            if status != 0 {
                print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
        }
    }

    let certPath: String
    let keyPath: String
    if hasCert {
        certPath = expectedCertPath
        keyPath = expectedKeyPath
    } else {
        var certBuf = [CChar](repeating: 0, count: 4096)
        var keyBuf = [CChar](repeating: 0, count: 4096)
        var error = [CChar](repeating: 0, count: 1024)
        let status = xbuild_developer_create_certificate(appleId, password, resolvedTeam, optionValue(args, "--machine-name"), outDir, &certBuf, certBuf.count, &keyBuf, keyBuf.count, &error, error.count)
        if status != 0 {
            print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        certPath = string(certBuf.withUnsafeBufferPointer { $0.baseAddress })
        keyPath = string(keyBuf.withUnsafeBufferPointer { $0.baseAddress })
    }

    let profilePath: String
    if hasProfile {
        profilePath = expectedProfilePath
    } else {
        var profileBuf = [CChar](repeating: 0, count: 4096)
        var error = [CChar](repeating: 0, count: 1024)
        let status = xbuild_developer_prepare_profile(appleId, password, resolvedTeam, transformedBundleId, optionValue(args, "--name"), outDir, &profileBuf, profileBuf.count, &error, error.count)
        if status != 0 {
            print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        profilePath = string(profileBuf.withUnsafeBufferPointer { $0.baseAddress })
    }
    let signArgs = ["--cert", certPath, "--key", keyPath, "--profile", profilePath, "--bundle-id", transformedBundleId]
    return sign(appPath: appPath, args: signArgs)
}

func sign(appPath: String, args: [String]) -> Int32 {
    let adhoc = args.contains("--adhoc")
    let p12 = optionValue(args, "--p12")
    let cert = optionValue(args, "--cert")
    let key = optionValue(args, "--key")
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

    if let cert {
        guard let key else { print("missing --key (with --cert)"); return 1 }
        guard let profile else { print("missing --profile (with --cert)"); return 1 }
        var password = optionValue(args, "--password") ?? ""
        if password.isEmpty && isatty(STDIN_FILENO) != 0 {
            print("Key password: ", terminator: "")
            password = readLine() ?? ""
        }
        let bundleId = optionValue(args, "--bundle-id")
        let status = xbuild_app_sign_identity(appPath, cert, key, password, profile, bundleId, &error, error.count)
        if status != 0 {
            print("sign failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        print("signed \(appPath)")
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

func appleIdPassword(args: [String], appleId: String) -> String? {
    if let value = optionValue(args, "--password") { return value }
    if args.contains("--keyring") {
        var buffer = [CChar](repeating: 0, count: 4096)
        let n = xbuild_security_load("simpleidevice.appleid", appleId, &buffer, buffer.count)
        if n >= 0 {
            return string(buffer.withUnsafeBufferPointer { $0.baseAddress })
        }
        return nil
    }
    if args.contains("--password-stdin") {
        print("Apple ID password: ", terminator: "")
        return readLine()
    }
    if isatty(STDIN_FILENO) != 0 {
        print("Apple ID password: ", terminator: "")
        return readLine()
    }
    return nil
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

func firstDeviceUdid() -> String? {
    guard let json = xbuild_device_list_json() else { return nil }
    let text = string(json)
    xbuild_free_string(json)
    guard let data = text.data(using: .utf8),
          let array = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]],
          let first = array.first,
          let udid = first["udid"] as? String else { return nil }
    return udid
}

func bundleIdentifier(ofApp appPath: String) -> String {
    let plistPath = appPath + "/Info.plist"
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
    process.arguments = ["python3", "-c",
        "import plistlib,sys; d=plistlib.load(open(sys.argv[1],'rb')); print(d.get('CFBundleIdentifier',''))",
        plistPath]
    let pipe = Pipe()
    process.standardOutput = pipe
    process.standardError = Pipe()
    do {
        try process.run()
        process.waitUntilExit()
    } catch {
        return ""
    }
    let data = pipe.fileHandleForReading.readDataToEndOfFile()
    return String(data: data, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
}

func findSwiftExecutable(root: String, configuration: String) -> String? {
    let fm = FileManager.default
    let buildRoot = root + "/.build"
    guard fm.fileExists(atPath: buildRoot) else { return nil }
    let configName = configuration == "release" ? "release" : "debug"
    var candidates: [String] = []
    if let enumerator = fm.enumerator(atPath: buildRoot) {
        for case let rel as String in enumerator {
            let full = buildRoot + "/" + rel
            var isDir: ObjCBool = false
            if fm.fileExists(atPath: full, isDirectory: &isDir), !isDir.boolValue {
                let parent = (rel as NSString).deletingLastPathComponent
                let parentName = (parent as NSString).lastPathComponent.lowercased()
                if parentName.contains(configName) &&
                   fm.isExecutableFile(atPath: full) {
                    candidates.append(full)
                }
            }
        }
    }
    let base = (root as NSString).lastPathComponent
    if let match = candidates.first(where: { ($0 as NSString).lastPathComponent == base }) {
        return match
    }
    return candidates.first
}

func runHostProject(path: String, options: [String], appArgs: [String]) -> Int32 {
    let root: String
    if FileManager.default.fileExists(atPath: path + "/Package.swift") ||
       FileManager.default.fileExists(atPath: path + "/Cargo.toml") {
        root = path
    } else {
        root = (path as NSString).deletingLastPathComponent
    }
    let isCargo = FileManager.default.fileExists(atPath: root + "/Cargo.toml")
    let configuration = options.contains("--release") ? "release" : "debug"

    if isCargo {
        var arguments = ["cargo", "run"]
        if configuration == "release" { arguments.append("--release") }
        if !appArgs.isEmpty {
            arguments.append("--")
            arguments.append(contentsOf: appArgs)
        }
        let process = Process()
        process.currentDirectoryURL = URL(fileURLWithPath: root)
        process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        process.arguments = arguments
        process.standardOutput = FileHandle.standardOutput
        process.standardError = FileHandle.standardError
        do {
            try process.run()
            process.waitUntilExit()
        } catch {
            print("run failed: \(error)")
            return 1
        }
        return process.terminationStatus
    }

    // SwiftPM: build first, then run the produced executable with arguments.
    let buildProcess = Process()
    buildProcess.currentDirectoryURL = URL(fileURLWithPath: root)
    buildProcess.executableURL = URL(fileURLWithPath: "/usr/bin/env")
    buildProcess.arguments = ["swift", "build", "-c", configuration]
    buildProcess.standardOutput = FileHandle.standardOutput
    buildProcess.standardError = FileHandle.standardError
    do {
        try buildProcess.run()
        buildProcess.waitUntilExit()
    } catch {
        print("run failed: \(error)")
        return 1
    }
    if buildProcess.terminationStatus != 0 {
        return buildProcess.terminationStatus
    }

    guard let executable = findSwiftExecutable(root: root, configuration: configuration) else {
        print("run failed: no executable product found")
        return 1
    }
    let runProcess = Process()
    runProcess.currentDirectoryURL = URL(fileURLWithPath: root)
    runProcess.executableURL = URL(fileURLWithPath: executable)
    runProcess.arguments = appArgs
    runProcess.standardOutput = FileHandle.standardOutput
    runProcess.standardError = FileHandle.standardError
    do {
        try runProcess.run()
        runProcess.waitUntilExit()
    } catch {
        print("run failed: \(error)")
        return 1
    }
    return runProcess.terminationStatus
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
        if args.contains("--apple-id") {
            return signWithAppleId(appPath: appPath, args: args)
        }
        return sign(appPath: appPath, args: args)
    case "install":
        guard let appPath = args.first else { usage(); return 1 }
        args.removeFirst()
        func option(_ name: String) -> String? { optionValue(args, name) }
        guard let udid = option("--udid") else { print("missing --udid"); return 1 }
        if args.contains("--p12") || args.contains("--adhoc") || args.contains("--apple-id") {
            let signStatus: Int32
            if args.contains("--apple-id") {
                signStatus = signWithAppleId(appPath: appPath, args: args)
            } else {
                signStatus = sign(appPath: appPath, args: args)
            }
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
        if args.contains("--no-cache") { setenv("XBUILD_NO_CACHE", "1", 1) }

        let wantsIPA = args.contains("--ipa") ||
            ["ipa"].contains((option("--format") ?? option("--output-format") ?? "").lowercased())
        var ipaOutputPath: String? = nil
        if let index = args.firstIndex(of: "--ipa"), index + 1 < args.count {
            let next = args[index + 1]
            if !next.hasPrefix("--") { ipaOutputPath = next }
        }
        for arg in args {
            if arg.hasPrefix("--ipa=") {
                ipaOutputPath = String(arg.dropFirst("--ipa=".count))
            }
        }

        var error = [CChar](repeating: 0, count: 1024)
        let status = xbuild_project_build(
            path, configuration, sdk, destination, derivedData, &error, error.count
        )
        if status != 0 {
            print("build failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        print("build finished")

        if wantsIPA {
            func absolutePath(_ value: String) -> String {
                if (value as NSString).isAbsolutePath { return value }
                return FileManager.default.currentDirectoryPath + "/" + value
            }
            let absolute = absolutePath(path)
            let derivedRoot: String
            if let dd = derivedData, !dd.isEmpty {
                derivedRoot = absolutePath(dd)
            } else if absolute.hasSuffix(".xcodeproj") {
                derivedRoot = (absolute as NSString).deletingLastPathComponent + "/build/xbuild-derived"
            } else if absolute.hasSuffix(".pbxproj") {
                derivedRoot = (((absolute as NSString).deletingLastPathComponent as NSString).deletingLastPathComponent) + "/build/xbuild-derived"
            } else if absolute.hasSuffix(".yml") || absolute.hasSuffix(".yaml") {
                derivedRoot = (absolute as NSString).deletingLastPathComponent + "/build/xbuild-derived"
            } else {
                derivedRoot = absolute + "/build/xbuild-derived"
            }
            let productsDir = derivedRoot + "/Build/Products/" + configuration + "-iphoneos"
            var appPath: String? = nil
            if let entries = try? FileManager.default.contentsOfDirectory(atPath: productsDir) {
                for entry in entries where entry.hasSuffix(".app") {
                    appPath = productsDir + "/" + entry
                    break
                }
            }
            guard let app = appPath else {
                print("no .app found in \(productsDir)")
                return 1
            }
            let appName = (app as NSString).lastPathComponent
            let baseName = (appName as NSString).deletingPathExtension
            let defaultIPA = productsDir + "/" + baseName + ".ipa"
            let targetIPA = ipaOutputPath ?? defaultIPA
            let parent = (targetIPA as NSString).deletingLastPathComponent
            try? FileManager.default.createDirectory(atPath: parent, withIntermediateDirectories: true)
            try? FileManager.default.removeItem(atPath: targetIPA)

            let script = """
            import os, sys, zipfile
            app = sys.argv[1]
            out = sys.argv[2]
            base = os.path.basename(app)
            with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
                for root, dirs, files in os.walk(app):
                    rel = os.path.relpath(root, app)
                    arc = "Payload/" + base if rel == "." else "Payload/" + base + "/" + rel
                    info = zipfile.ZipInfo(arc + "/")
                    try:
                        info.external_attr = (os.stat(root).st_mode & 0xFFFF) << 16
                    except OSError:
                        pass
                    z.writestr(info, "")
                    for name in files:
                        full = os.path.join(root, name)
                        z.write(full, arc + "/" + name)
            """
            let process = Process()
            process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
            process.arguments = ["python3", "-c", script, app, targetIPA]
            process.standardOutput = FileHandle.standardOutput
            process.standardError = FileHandle.standardError
            do {
                try process.run()
                process.waitUntilExit()
            } catch {
                print("ipa packaging failed: \(error)")
                return 1
            }
            if process.terminationStatus != 0 {
                print("ipa packaging failed")
                return process.terminationStatus
            }
            print("packaged \(targetIPA)")
        }
        return 0
    case "run":
        guard let path = args.first else { usage(); return 1 }
        args.removeFirst()
        // Split off arguments meant for the launched program.
        var runOptions = args
        var appArgs: [String] = []
        if let separator = runOptions.firstIndex(of: "--") {
            appArgs = Array(runOptions[(separator + 1)...])
            runOptions = Array(runOptions[..<separator])
        }

        let isIOSProject = FileManager.default.fileExists(atPath: path + "/project.yml") ||
                           FileManager.default.fileExists(atPath: path + "/project.yaml") ||
                           FileManager.default.fileExists(atPath: path + "/project.pbxproj")
        let isHostProject = !isIOSProject &&
                            (FileManager.default.fileExists(atPath: path + "/Package.swift") ||
                             FileManager.default.fileExists(atPath: path + "/Cargo.toml"))
        if isHostProject {
            return runHostProject(path: path, options: runOptions, appArgs: appArgs)
        }

        let configuration = runOptions.contains("--release") ? "Release" : "Debug"
        func option(_ name: String) -> String? {
            guard let index = runOptions.firstIndex(of: name), index + 1 < runOptions.count else { return nil }
            return runOptions[index + 1]
        }
        let sdk = option("--sdk")
        let destination = option("--destination")
        let derivedData = option("--derived-data")
        let udidOption = option("--udid")
        let noBuild = runOptions.contains("--no-build")
        let noInstall = runOptions.contains("--no-install")
        let noLaunch = runOptions.contains("--no-launch")
        if runOptions.contains("--no-cache") { setenv("XBUILD_NO_CACHE", "1", 1) }

        let hasSigning = runOptions.contains("--p12") || runOptions.contains("--adhoc") || runOptions.contains("--apple-id")
        if !hasSigning {
            if let appleId = environmentValue("XBUILD_APPLE_ID") ?? settingsValue("apple.id") {
                runOptions.append(contentsOf: ["--apple-id", appleId, "--keyring"])
            }
        }

        let projectDir: String
        if (path as NSString).hasSuffix(".yml") || (path as NSString).hasSuffix(".yaml") {
            let parent = (path as NSString).deletingLastPathComponent
            projectDir = parent.isEmpty ? FileManager.default.currentDirectoryPath : (parent as NSString).isAbsolutePath ? parent : FileManager.default.currentDirectoryPath + "/" + parent
        } else {
            projectDir = (path as NSString).isAbsolutePath ? path : FileManager.default.currentDirectoryPath + "/" + path
        }
        let derivedRoot = derivedData ?? (projectDir + "/build/xbuild-derived")

        if !noBuild {
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_project_build(
                path, configuration, sdk, destination, derivedRoot, &error, error.count
            )
            if status != 0 {
                print("build failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("build finished")
        }

        let productsDir = derivedRoot + "/Build/Products/" + configuration + "-iphoneos"
        var appPath: String? = nil
        if let entries = try? FileManager.default.contentsOfDirectory(atPath: productsDir) {
            for entry in entries where entry.hasSuffix(".app") {
                appPath = productsDir + "/" + entry
                break
            }
        }
        guard let resolvedApp = appPath else {
            print("run failed: no .app found in \(productsDir)")
            return 1
        }

        var udid = udidOption
        if udid == nil && (!noInstall || !noLaunch) {
            udid = firstDeviceUdid()
        }

        if !noInstall {
            guard let device = udid else { print("missing --udid"); return 1 }
            if runOptions.contains("--p12") || runOptions.contains("--adhoc") || runOptions.contains("--apple-id") {
                let signStatus: Int32
                if runOptions.contains("--apple-id") {
                    var opts = runOptions
                    if let device = udid, !opts.contains("--udid") {
                        opts.append(contentsOf: ["--udid", device])
                    }
                    signStatus = signWithAppleId(appPath: resolvedApp, args: opts)
                } else {
                    signStatus = sign(appPath: resolvedApp, args: runOptions)
                }
                if signStatus != 0 { return signStatus }
            }
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_device_install(device, resolvedApp, &error, error.count)
            if status != 0 {
                print("install failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("install finished")
            // Give the device a moment to settle after the install
            // before the launch step resolves the app path.
            Thread.sleep(forTimeInterval: 2)
        }

        if !noLaunch {
            guard let device = udid else { print("missing --udid"); return 1 }
            let bundleId = bundleIdentifier(ofApp: resolvedApp)
            guard !bundleId.isEmpty else { print("run failed: could not read bundle id"); return 1 }
            var error = [CChar](repeating: 0, count: 1024)
            let rawPointers: [UnsafeMutablePointer<CChar>?] = appArgs.map { strdup($0) }
            let argPointers: [UnsafePointer<CChar>?] = rawPointers.map { $0.map { UnsafePointer($0) } }
            let status = argPointers.withUnsafeBufferPointer { buffer in
                xbuild_device_launch(device, bundleId, buffer.baseAddress, appArgs.count,
                                     &error, error.count)
            }
            for pointer in rawPointers {
                free(pointer)
            }
            if status != 0 {
                print("launch failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("launched \(bundleId) on \(device)")
        }
        return 0
    case "settings":
        return settingsCommand(args)
    case "sdk":
        return sdkCommand(args)
    case "anisette":
        guard let sub = args.first else { usage(); return 1 }
        args.removeFirst()
        switch sub {
        case "servers":
            var error = [CChar](repeating: 0, count: 1024)
            guard let json = xbuild_anisette_list_servers_json(&error, error.count) else {
                print("anisette failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return 1
            }
            printJSON(json)
            return 0
        case "check":
            let state = optionValue(args, "--state") ?? ""
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_anisette_check(state, &error, error.count)
            if status != 0 {
                print("anisette failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("anisette OK")
            return 0
        default:
            usage()
            return 1
        }
    case "appleid", "apple-id":
        guard let sub = args.first else { usage(); return 1 }
        args.removeFirst()
        guard sub == "login" else { usage(); return 1 }
        guard let email = args.first else { usage(); return 1 }
        args.removeFirst()
        guard let password = appleIdPassword(args: args, appleId: email) else {
            print("missing password")
            return 1
        }
        let save = args.contains("--save-password")
        let state = optionValue(args, "--state") ?? ""
        var error = [CChar](repeating: 0, count: 1024)
        let status = xbuild_apple_id_login(email, password, save ? 1 : 0, state, &error, error.count)
        if status != 0 {
            print("appleid failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
            return status
        }
        _ = xbuild_settings_set("apple.id", email)
        return 0
    case "developer":
        guard let sub = args.first else { usage(); return 1 }
        args.removeFirst()
        switch sub {
        case "teams":
            guard let email = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let password = appleIdPassword(args: args, appleId: email) else {
                print("missing password")
                return 1
            }
            let state = optionValue(args, "--state") ?? ""
            var error = [CChar](repeating: 0, count: 1024)
            guard let json = xbuild_developer_list_teams_json(email, password, state, &error, error.count) else {
                print("developer failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return 1
            }
            printJSON(json)
            return 0
        case "register":
            guard let email = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let team = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let udid = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let password = appleIdPassword(args: args, appleId: email) else {
                print("missing password")
                return 1
            }
            let state = optionValue(args, "--state") ?? ""
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_developer_register_device(email, password, team, udid, state, &error, error.count)
            if status != 0 {
                print("developer failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("registered \(udid) with team \(team)")
            return 0
        case "certificate", "cert":
            guard let email = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let team = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let password = appleIdPassword(args: args, appleId: email) else {
                print("missing password")
                return 1
            }
            let outDir = optionValue(args, "--out-dir") ?? string(xbuild_settings_signing_dir())
            let machine = optionValue(args, "--machine-name")
            var certBuf = [CChar](repeating: 0, count: 4096)
            var keyBuf = [CChar](repeating: 0, count: 4096)
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_developer_create_certificate(email, password, team, machine, outDir, &certBuf, certBuf.count, &keyBuf, keyBuf.count, &error, error.count)
            if status != 0 {
                print("developer failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("certificate: \(string(certBuf.withUnsafeBufferPointer { $0.baseAddress }))")
            print("private key: \(string(keyBuf.withUnsafeBufferPointer { $0.baseAddress }))")
            return 0
        case "profile":
            guard let email = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let team = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let bundleId = args.first else { usage(); return 1 }
            args.removeFirst()
            guard let password = appleIdPassword(args: args, appleId: email) else {
                print("missing password")
                return 1
            }
            let outDir = optionValue(args, "--out-dir") ?? string(xbuild_settings_signing_dir())
            let name = optionValue(args, "--name")
            var profileBuf = [CChar](repeating: 0, count: 4096)
            var error = [CChar](repeating: 0, count: 1024)
            let status = xbuild_developer_prepare_profile(email, password, team, bundleId, name, outDir, &profileBuf, profileBuf.count, &error, error.count)
            if status != 0 {
                print("developer failed: \(string(error.withUnsafeBufferPointer { $0.baseAddress }))")
                return status
            }
            print("profile: \(string(profileBuf.withUnsafeBufferPointer { $0.baseAddress }))")
            return 0
        default:
            usage()
            return 1
        }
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
