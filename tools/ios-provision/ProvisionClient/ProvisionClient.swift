import Darwin
import ESPProvision
import SwiftUI

@main
struct ProvisionClient: App {
    var body: some Scene {
        WindowGroup {
            ProvisionView()
        }
    }
}

private struct ProvisionView: View {
    @StateObject private var client = ProvisionSession()

    var body: some View {
        NavigationView {
            Form {
                Section("Provisioning device") {
                    Picker("Transport", selection: $client.transport) {
                        Text("BLE").tag(ESPTransport.ble)
                        Text("SoftAP").tag(ESPTransport.softap)
                    }
                    TextField("Device name", text: $client.deviceName)
                        .textInputAutocapitalization(.never)
                        .disableAutocorrection(true)
                    if client.transport == .softap {
                        SecureField("SoftAP password (if required)", text: $client.softAPPassword)
                    }
                    TextField("Security 2 username", text: $client.username)
                        .textInputAutocapitalization(.never)
                        .disableAutocorrection(true)
                    SecureField("Security 2 password", text: $client.setupPassword)
                }
                .disabled(client.phase != .idle)

                Button("Connect using Security 2", action: client.connect)
                    .disabled(!client.canConnect)

                Section("Target Wi-Fi") {
                    TextField("SSID", text: $client.ssid)
                        .textInputAutocapitalization(.never)
                        .disableAutocorrection(true)
                    SecureField("Password", text: $client.passphrase)
                    Button("Submit Wi-Fi credentials", action: client.submit)
                        .disabled(client.ssid.isEmpty || client.passphrase.isEmpty)
                }
                .disabled(client.phase != .ready)

                Section("Result") {
                    Text(client.status)
                    if client.phase == .complete {
                        Button("Start a new session", action: client.disconnect)
                    } else if client.canDisconnect {
                        Button("Disconnect", action: client.disconnect)
                    }
                }
                Section {
                    Text("Client 1.0.0 (1) · ESPProvision 3.2.0 (78e58f0)")
                        .font(.footnote)
                }
            }
            .navigationTitle("C3 Wi-Fi provisioning")
        }
        .navigationViewStyle(.stack)
    }
}

@MainActor
private final class ProvisionSession: ObservableObject {
    enum Phase {
        case idle, connecting, ready, provisioning, recovering, complete
    }

    @Published var transport: ESPTransport = .ble
    @Published var deviceName = ""
    @Published var softAPPassword = ""
    @Published var username = ""
    @Published var setupPassword = ""
    @Published var ssid = ""
    @Published var passphrase = ""
    @Published private(set) var phase = Phase.idle
    @Published private(set) var status = "Choose a transport and enter the setup credentials."
    @Published private var device: ESPDevice?

    var canDisconnect: Bool { device != nil }

    var canConnect: Bool {
        phase == .idle && !deviceName.isEmpty && !username.isEmpty && !setupPassword.isEmpty
    }

    func connect() {
        guard canConnect else { return }
        phase = .connecting
        let name = deviceName
        let manager = ESPProvisionManager.shared
        manager.enableLogs(false)

        if transport == .ble {
            status = "Looking for the BLE device…"
            manager.searchESPDevices(devicePrefix: name, transport: .ble, security: .secure2) { [weak self] devices, _ in
                DispatchQueue.main.async {
                    guard let self = self, self.phase == .connecting else { return }
                    let matches = (devices ?? []).filter { $0.name == name }
                    guard matches.count == 1, let match = matches.first else {
                        self.disconnect("Choose one discoverable BLE device with this exact name.")
                        return
                    }
                    match.username = self.username
                    match.proofOfPossession = self.setupPassword
                    match.network = .wifi
                    self.openSession(match)
                }
            }
        } else {
            status = "Joining the device’s SoftAP…"
            manager.createESPDevice(deviceName: name, transport: .softap, security: .secure2,
                                    proofOfPossession: setupPassword, softAPPassword: softAPPassword,
                                    username: username, network: .wifi) { [weak self] candidate, _ in
                DispatchQueue.main.async {
                    guard let self = self, self.phase == .connecting else { return }
                    guard let candidate = candidate else {
                        self.disconnect("Unable to create the SoftAP connection.")
                        return
                    }
                    self.openSession(candidate)
                }
            }
        }
    }

    private func openSession(_ candidate: ESPDevice) {
        device = candidate
        softAPPassword = ""
        setupPassword = ""
        status = "Establishing an encrypted session…"

        candidate.connect { [weak self, weak candidate] result in
            DispatchQueue.main.async {
                guard let self = self, let candidate = candidate, self.device === candidate else { return }
                switch result {
                case .connected:
                    guard self.phase == .connecting else { return }
                    let metadata = candidate.versionInfo?["prov"] as? [String: Any]
                    guard metadata?["sec_ver"] as? Int == 2,
                          metadata?["sec_patch_ver"] as? Int == 1 else {
                        self.disconnect("The device must advertise Security 2, patch 1.")
                        return
                    }
                    self.phase = .ready
                    self.status = "Security 2, patch 1 session ready."
                case .failedToConnect:
                    self.disconnect("Session failed. Check the device, permissions and setup credentials.")
                case .disconnected:
                    if self.phase == .complete {
                        self.device = nil
                    } else {
                        self.disconnect("Connection lost. Reconnect to continue.")
                    }
                }
            }
        }
    }

    func submit() {
        guard phase == .ready, let candidate = device, !ssid.isEmpty, !passphrase.isEmpty else { return }
        phase = .provisioning
        status = "Sending credentials…"
        let password = passphrase
        passphrase = ""

        candidate.provision(ssid: ssid, passPhrase: password) { [weak self, weak candidate] result in
            DispatchQueue.main.async {
                guard let self = self, let candidate = candidate,
                      self.device === candidate, self.phase == .provisioning else { return }
                switch result {
                case .configApplied:
                    self.status = "Credentials applied. Waiting for the device’s IPv4 address…"
                case .success:
                    self.phase = .complete
                    self.ssid = ""
                    var parsedAddress = in_addr()
                    if let address = candidate.wifiConnectedIp4Addr(),
                       inet_pton(AF_INET, address, &parsedAddress) == 1, parsedAddress.s_addr != 0 {
                        self.status = "Device IPv4 confirmed: \(address)"
                    } else {
                        self.status = "The device reported a connection without a usable IPv4 address."
                    }
                case .failure(let error):
                    self.recover(candidate, error: error)
                }
            }
        }
    }

    private func recover(_ candidate: ESPDevice, error: ESPProvisionError) {
        let reason: String
        switch error {
        case .wifiStatusAuthenticationError:
            reason = "Target Wi-Fi authentication failed."
        case .wifiStatusNetworkNotFound:
            reason = "Target Wi-Fi was not found."
        case .wifiStatusDisconnected:
            reason = "The device did not complete its Wi-Fi connection."
        default:
            reason = "The device could not confirm its Wi-Fi connection."
        }

        phase = .recovering
        status = "\(reason) Resetting the provisioning state…"
        candidate.resetWifiStatus { [weak self, weak candidate] reset, _ in
            DispatchQueue.main.async {
                guard let self = self, let candidate = candidate,
                      self.device === candidate, self.phase == .recovering else { return }
                if reset {
                    self.phase = .ready
                    self.status = "\(reason) Enter a new password and submit again."
                } else {
                    self.disconnect("\(reason) The device did not acknowledge reset. Reconnect to continue.")
                }
            }
        }
    }

    func disconnect() {
        disconnect("Disconnected.")
    }

    private func disconnect(_ message: String) {
        let previousDevice = device
        device = nil
        previousDevice?.disconnect()
        previousDevice?.proofOfPossession = nil
        setupPassword = ""
        softAPPassword = ""
        passphrase = ""
        ssid = ""
        phase = .idle
        status = message
    }
}
