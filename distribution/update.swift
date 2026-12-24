import AppKit
import CryptoKit

let repo = "sotwat/openutau-alt"
struct Release: Decodable {
    struct Asset: Decodable {
        let name: String
        let digest: String?
    }
    let tag_name: String
    let draft, prerelease: Bool
    let assets: [Asset]
}

func candidate(_ release: Release, installed: String) -> Release.Asset? {
    let tag = release.tag_name
    guard !release.draft, !release.prerelease,
          tag.range(of: #"^v[0-9]+\.[0-9]+\.[0-9]+$"#, options: .regularExpression) != nil,
          tag.compare(installed, options: .numeric) == .orderedDescending else { return nil }
    let filename = "OpenUtau-Alt-" + tag + "-macos-arm64-setup.zip"
    return release.assets.first { $0.name == filename && $0.digest?.range(of: #"^sha256:[a-f0-9]{64}$"#, options: .regularExpression) != nil }
}

func ask(_ title: String, _ action: String) -> Bool {
    NSApplication.shared.setActivationPolicy(.accessory)
    NSApp.activate(ignoringOtherApps: true)
    let alert = NSAlert()
    alert.messageText = title
    alert.addButton(withTitle: action)
    alert.addButton(withTitle: "あとで")
    return alert.runModal() == .alertFirstButtonReturn
}

func fetch(_ url: URL) throws -> Data {
    let data = try Data(contentsOf: url)
    guard !data.isEmpty else { throw URLError(.zeroByteResource) }
    return data
}

let args = CommandLine.arguments
if args.count == 3 && args[1] == "--test" {
    let asset = Release.Asset(name:"OpenUtau-Alt-v0.1.2-macos-arm64-setup.zip",digest:"sha256:" + String(repeating:"a", count:64))
    let tag = "v0.1.2"
    let r = Release(tag_name:tag, draft:false, prerelease:false, assets:[asset])
    precondition(candidate(r,installed:args[2]) != nil)
    precondition(candidate(r,installed:tag) == nil)
    precondition(candidate(r,installed:"v0.1.100") == nil)
    precondition(candidate(Release(tag_name:tag,draft:false,prerelease:true,assets:[asset]),installed:args[2]) == nil)
    print("Release selection OK")
    exit(0)
}
guard args.count == 2 else { exit(2) }
let api = URL(string:"https://api.github.com/repos/\(repo)/releases/latest")!
do {
    let release = try JSONDecoder().decode(Release.self,from:fetch(api))
    guard let asset = candidate(release,installed:args[1]) else { print("No eligible newer release"); exit(0) }
    guard ask("OpenUtau Alt の更新があります。\n\(release.tag_name)","ダウンロード") else { exit(0) }
    let url = URL(string:"https://github.com/\(repo)/releases/download/\(release.tag_name)/\(asset.name)")!
    let bytes = try fetch(url)
    let hash = SHA256.hash(data:bytes).map { String(format:"%02x",$0) }.joined()
    guard asset.digest == "sha256:"+hash else { throw URLError(.cannotDecodeContentData) }
    let destination = try FileManager.default.url(for:.downloadsDirectory,in:.userDomainMask,appropriateFor:nil,create:true).appendingPathComponent(asset.name)
    try bytes.write(to:destination,options:.withoutOverwriting)
    NSWorkspace.shared.activateFileViewerSelecting([destination])
} catch {
    NSLog("OpenUtau Alt: %@",error.localizedDescription)
    if NSApp != nil && ask("更新を取得できませんでした。\n"+error.localizedDescription,"配布ページを開く") {
        NSWorkspace.shared.open(URL(string:"https://github.com/\(repo)/releases/latest")!)
    }
    exit(1)
}
