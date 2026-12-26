import SwiftUI

// Select the property wrapper even on SDKs where @State is also a macro.
// Standalone Command Line Tools may lack the SwiftUI macro plugin.
private typealias ViewState<Value> = SwiftUI.State<Value>

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let sessions = Tool.allCases.map { Session($0) }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard sessions.contains(where: { $0.runner.busy }) else { return .terminateNow }
        let alert = NSAlert()
        alert.messageText = tr("A task is still running")
        alert.informativeText = tr("Wait for this task to finish before quitting Z7II Tools.")
        alert.runModal()
        return .terminateCancel
    }
}

@main
struct Z7IITools: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var app
    @ViewState private var selected = 0
    @AppStorage(InterfaceLanguage.preference) private var language = InterfaceLanguage.system

    var body: some Scene {
        Window("Z7II Tools", id: "main") {
            VStack(spacing: 0) {
                HStack(spacing: 4) {
                    ForEach(app.sessions.indices, id: \.self) { index in
                        let session = app.sessions[index]
                        ToolTab(tool: session.tool, runner: session.runner, active: selected == index) {
                            selected = index
                        }
                        .help("\(session.tool.title)  ⌘\(index + 1)")
                    }
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 9)
                .background(.bar)
                Divider()
                let session = app.sessions[selected]
                Workspace(session: session, runner: session.runner)
                    .id(session.id)
            }
            .id(language)
            .frame(minWidth: 745, minHeight: 520)
        }
        .defaultSize(width: 820, height: 610)
        .windowResizability(.contentMinSize)
        .commands {
            CommandMenu(tr("Tools")) {
                ForEach(app.sessions.indices, id: \.self) { index in
                    Button(app.sessions[index].tool.title) { selected = index }
                        .keyboardShortcut(KeyEquivalent(Character(String(index + 1))))
                }
            }
            CommandMenu("Language / 语言") {
                Picker("Language / 语言", selection: $language) {
                    Text("System / 跟随系统").tag(InterfaceLanguage.system)
                    Text("English").tag(InterfaceLanguage.english)
                    Text("简体中文").tag(InterfaceLanguage.simplifiedChinese)
                }
                .pickerStyle(.inline)
            }
        }
    }
}

private struct ToolTab: View {
    let tool: Tool
    @ObservedObject var runner: Runner
    let active: Bool
    let select: () -> Void
    @ViewState private var hovering = false

    var body: some View {
        Button(action: select) {
            HStack(spacing: 7) {
                if runner.busy {
                    ProgressView().controlSize(.small)
                } else {
                    Image(systemName: tool.symbol).font(.system(size: 15, weight: .medium))
                }
                Text(tool.title).fontWeight(active ? .semibold : .medium)
            }
            .foregroundColor(active ? .accentColor : .primary)
            .frame(maxWidth: .infinity, minHeight: 36)
            .background {
                RoundedRectangle(cornerRadius: 9, style: .continuous)
                    .fill(active ? Color.accentColor.opacity(0.15) : .primary.opacity(hovering ? 0.06 : 0))
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { hovering = $0 }
        .accessibilityLabel(tool.title)
        .accessibilityAddTraits(active ? .isSelected : [])
    }
}

private struct Workspace: View {
    @ObservedObject var session: Session
    @ObservedObject var runner: Runner
    @ViewState private var targeted = false
    private var tool: Tool { session.tool }

    var body: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    VStack(alignment: .leading, spacing: 6) {
                        Text(tool.heading).font(.system(size: 23, weight: .semibold))
                        Text(tool.summary).foregroundStyle(.secondary).lineSpacing(2)
                    }
                    .fixedSize(horizontal: false, vertical: true)
                    if tool == .firmware {
                        updateOptions
                    } else {
                        inputRow
                        if tool == .merge { mergeOptions }
                        if tool == .video, let clip = session.clip { videoOptions(clip) }
                        if tool != .repair { outputSection }
                    }
                }
                .padding(.horizontal, 26)
                .padding(.vertical, 22)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .disabled(runner.busy)
            .dropDestination(for: URL.self) { urls, _ in
                session.select(urls)
            } isTargeted: { targeted = $0 }
            Divider()
            if !runner.log.isEmpty { activity }
            controls.padding(.horizontal, 22).padding(.vertical, 15).background(.bar)
        }
    }

    private var updateOptions: some View {
        VStack(alignment: .leading, spacing: 16) {
            Picker(tr("Update step"), selection: $session.modules) {
                Text(tr("1   Host firmware   ·   1.70-r5")).tag(false)
                Text(tr("2   Card modules   ·   %@", CameraUpdate.version)).tag(true)
            }
            .labelsHidden().pickerStyle(.segmented).controlSize(.large)
            if session.modules {
                Text(tr("Requires host firmware 1.70-r5. Move the firmware update file off the card first."))
                GroupBox {
                    VStack(alignment: .leading, spacing: 12) {
                        Label(tr("Main     Z72APP.BIN + Z72MAIN.BIN"), systemImage: "cpu")
                        Label(tr("Companion     Z72SLV.BIN + Z72SMAIN.BIN"), systemImage: "cpu.fill")
                        Divider()
                        Toggle(tr("Include Flexible Color calibration (Z72NPCAL.BIN)"), isOn: $session.calibration)
                    }.padding(10).frame(maxWidth: .infinity, alignment: .leading)
                }
                Text(tr("Copy all four BIN files to the same card. Eject it, insert it with the camera off, then power on and check Setup Menu → Custom firmware version for %@. SD takes priority if both cards contain modules.", CameraUpdate.version))
                    .foregroundStyle(.secondary)
            } else {
                inputRow
                outputSection
                Label(tr("Modified firmware can brick your camera. Back up your files and fully charge the battery. Never interrupt the update."),
                      systemImage: "exclamationmark.triangle.fill")
                    .foregroundStyle(.orange)
                if session.builtHost != nil {
                    Text(tr("After copying, eject the card and use the primary slot. Open Setup Menu → Firmware version and follow the camera prompts. After completion, power off, move the update file off the card and continue to Card modules."))
                        .foregroundStyle(.secondary)
                }
            }
        }
        .fixedSize(horizontal: false, vertical: true)
    }

    private var inputRow: some View {
        HStack(spacing: 14) {
            Image(systemName: session.sources.isEmpty ? "tray.and.arrow.down" : "doc.fill")
                .font(.system(size: 24, weight: .medium))
                .foregroundStyle(Color.accentColor)
                .frame(width: 42, height: 44)
            if let first = session.sources.first {
                VStack(alignment: .leading, spacing: 4) {
                    Text(session.sources.count == 1 ? first.lastPathComponent : tr("%@ items selected", String(session.sources.count)))
                        .font(.headline)
                    Text(session.sources.count == 1 ? first.deletingLastPathComponent().path :
                            session.sources.map(\.lastPathComponent).joined(separator: ", "))
                        .font(.callout).foregroundStyle(.secondary)
                }
                .lineLimit(1).truncationMode(.middle)
                .help(session.sources.map(\.path).joined(separator: "\n"))
            } else {
                Text(tool.inputHint).font(.headline)
            }
            Spacer()
            if !session.sources.isEmpty {
                Button(tr("Clear"), action: session.clearFiles).buttonStyle(.link)
            }
            Button(tool.allowsMultiple && !session.sources.isEmpty ? tr("Add Files…") : tr("Choose…"),
                   action: session.chooseInput)
                .keyboardShortcut("o").controlSize(.large)
        }
        .padding(18)
        .background {
            let shape = RoundedRectangle(cornerRadius: 14, style: .continuous)
            shape.fill(Color.accentColor.opacity(targeted ? 0.14 : 0.045))
            shape.stroke(Color.accentColor.opacity(targeted ? 0.9 : 0.45),
                         style: StrokeStyle(lineWidth: targeted ? 2 : 1, dash: session.sources.isEmpty ? [6, 4] : []))
        }
    }

    private var mergeOptions: some View {
        VStack(alignment: .leading, spacing: 12) {
            if let first = session.sources.first {
                Picker(tr("Reference frame"), selection: Binding(get: { first }, set: session.setReference)) {
                    ForEach(session.sources, id: \.self) { url in
                        Text(url.lastPathComponent).tag(url)
                    }
                }
            }
            Toggle(tr("Correct lateral chromatic aberration"), isOn: $session.correctCA)
            Toggle(tr("Favor the reference frame in moving areas"), isOn: $session.referenceMotion)
        }
    }

    private func videoOptions(_ clip: Clip) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(clip.summary).font(.callout).monospacedDigit().textSelection(.enabled)
            HStack {
                Text(tr("Black level"))
                TextField(tr("Black level"), text: $session.black,
                          prompt: Text(clip.blackLevel.map { tr("Recorded %@", String($0)) } ?? tr("Estimated 256")))
                    .labelsHidden().frame(width: 125)
                if clip.dropped > 0 {
                    Spacer()
                    Picker(tr("Timeout frames"), selection: $session.missing) {
                        Text(clip.preferBlack ? tr("Camera setting (black)") : tr("Camera setting (previous)")).tag("camera")
                        Text(tr("Repeat previous frame")).tag("previous")
                        Text(tr("Insert black frame")).tag("black")
                    }.fixedSize()
                }
            }
            if clip.supportsMovie {
                HStack {
                    Toggle(tr("Sync to MOV or MP4"), isOn: $session.sync).disabled(session.movie == nil)
                    Spacer()
                    if let movie = session.movie { Text(movie.lastPathComponent).lineLimit(1).truncationMode(.middle) }
                    Button(tr("Choose Video…"), action: session.chooseMovie)
                }
                if session.sync, let timeline = clip.movie {
                    Text(timeline.summary)
                        .font(.callout).foregroundStyle(.secondary)
                }
            }
        }
    }

    private var outputSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(tr("Output")).font(.headline)
            GroupBox {
                VStack(alignment: .leading, spacing: 12) {
                    HStack {
                        Image(systemName: "folder").foregroundColor(.secondary)
                        Text(session.folder?.path ?? tr("Select a destination folder"))
                            .foregroundColor(session.folder == nil ? .secondary : .primary)
                            .lineLimit(1).truncationMode(.middle).help(session.folder?.path ?? "")
                        Spacer()
                        Button(tr("Choose Folder…"), action: session.chooseFolder)
                    }
                    if !tool.outputSuffix.isEmpty && tool != .firmware {
                        Divider()
                        HStack {
                            Text(tr("File name"))
                            TextField(tr("Name"), text: $session.name).labelsHidden()
                            Text(tool == .lut ? ".LUT  +  .Y3D" : tool.outputSuffix).foregroundStyle(.secondary)
                        }
                    }
                }
                .padding(9)
            }
            if tool == .lut {
                Text(tr("Use 1–19 letters (A–Z, a–z), digits, spaces, hyphens or underscores."))
                    .font(.callout).foregroundStyle(.secondary)
            }
            if tool == .firmware {
                Text(tr("Choose a separate folder on your Mac for Z7_2_0170.bin and its verification report. Only the BIN goes on the card."))
                    .font(.callout).foregroundStyle(.secondary)
            }
        }
    }

    private var activity: some View {
        ScrollViewReader { reader in
            ScrollView {
                Text(runner.log)
                    .font(.system(.callout, design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Color.clear.frame(height: 1).id("end")
            }
            .padding(12)
            .frame(height: runner.log.contains("\n") ? 96 : 58)
            .background(Color(nsColor: .textBackgroundColor))
            .onAppear { reader.scrollTo("end", anchor: .bottom) }
            .onChange(of: runner.log) { _ in reader.scrollTo("end", anchor: .bottom) }
        }
    }

    private var controls: some View {
        HStack(spacing: 12) {
            if runner.busy {
                ProgressView().controlSize(.small)
            } else if !runner.status.isEmpty {
                Image(systemName: runner.failed ? "exclamationmark.circle" : "checkmark.circle")
                    .foregroundColor(runner.failed ? .red : .green)
            }
            if runner.status.isEmpty {
                Text(session.hint ?? tr("Ready")).foregroundStyle(.secondary)
            } else {
                Text(runner.status).lineLimit(2).help(runner.status)
            }
            Spacer()
            if runner.canCancel { Button(tr("Cancel"), action: runner.cancel) }
            if let result = runner.resultFolder {
                Button(tr("Open Folder")) { NSWorkspace.shared.open(result) }
            }
            if tool == .merge {
                Button(tr("Calculate Only"), action: session.calculate)
                    .disabled(runner.busy || !(2...32).contains(session.sources.count))
            }
            if tool == .video {
                Menu(tr("Export CSV")) {
                    Button(tr("Frame Details")) { session.run(report: "--details") }
                    Button(session.sync ? tr("Sync and Timeout Reports") : tr("Timeout Report")) { session.run(report: "--report") }
                        .disabled(session.clip?.hasReport != true && !session.sync)
                }.fixedSize().disabled(runner.busy || session.folder == nil || session.clip == nil)
            }
            if tool == .firmware && (session.modules || session.builtHost != nil) {
                if session.modules {
                    Button(tr("Save to Folder…")) { session.copyUpdate(toCard: false) }.disabled(runner.busy)
                }
                Button(tr("Copy to Card…")) { session.copyUpdate(toCard: true) }
                    .buttonStyle(.borderedProminent).disabled(runner.busy)
            } else {
                Button(tool.action) { session.run() }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
                    .disabled(session.hint != nil || runner.busy)
            }
        }
        .controlSize(.large)
    }
}
