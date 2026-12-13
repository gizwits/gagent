import Foundation
import SwiftProtobuf

private func exchange(_ endpoint: prov_endpoint, _ request: Data = Data()) -> Data {
    var reply = [UInt8](repeating: 0, count: Int(PROV_WIRE_FRAME_MAX))
    let count = request.withUnsafeBytes {
        host_exchange(endpoint, $0.bindMemory(to: UInt8.self).baseAddress, request.count, &reply)
    }
    return Data(reply.prefix(count))
}

private func protectedExchange<Message: SwiftProtobuf.Message>(
    _ client: ESPSecurity2, _ endpoint: prov_endpoint, _ request: Message
) throws -> Data {
    let ciphertext = client.encrypt(data: try request.serializedData())!
    let reply = exchange(endpoint, ciphertext)
    precondition(reply.count >= 16, "Protected response missing")
    return client.decrypt(data: reply)!
}

private func connect(_ password: String = "abcd1234") throws -> (ESPSecurity2, SessionData) {
    let client = ESPSecurity2(username: "wifiprov", password: password, useCounterFlag: true)
    let hello = try client.getNextRequestInSession(data: nil)!
    let helloReply = exchange(PROV_ENDPOINT_SESSION, hello)
    precondition(try! SessionData(serializedData: helloReply).sec2.sr0.status == .success)
    let proof = try client.getNextRequestInSession(data: helloReply)!
    return (client, try SessionData(serializedData: exchange(PROV_ENDPOINT_SESSION, proof)))
}

private func verified(_ client: ESPSecurity2, _ reply: SessionData) throws -> ESPSecurity2 {
    precondition(reply.sec2.sr1.status == .success)
    precondition(reply.sec2.sr1.deviceNonce.suffix(4) == Data([0, 0, 0, 1]))
    let next = try client.getNextRequestInSession(data: reply.serializedData())
    precondition(next == nil)
    return client
}

private func submit(_ client: ESPSecurity2, password: String) throws {
    var set = NetworkConfigPayload()
    set.msg = .typeCmdSetWifiConfig
    set.cmdSetWifiConfig.ssid = Data("host-test-ap".utf8)
    set.cmdSetWifiConfig.passphrase = Data(password.utf8)
    let setReply = try NetworkConfigPayload(serializedData: protectedExchange(client, PROV_ENDPOINT_CONFIG, set))
    precondition(setReply.msg == .typeRespSetWifiConfig && setReply.respSetWifiConfig.status == .success)

    var apply = NetworkConfigPayload()
    apply.msg = .typeCmdApplyWifiConfig
    apply.cmdApplyWifiConfig = CmdApplyWifiConfig()
    let applyReply = try NetworkConfigPayload(serializedData: protectedExchange(client, PROV_ENDPOINT_CONFIG, apply))
    precondition(applyReply.msg == .typeRespApplyWifiConfig && applyReply.respApplyWifiConfig.status == .success)
}

private func queryStatus(_ client: ESPSecurity2) throws -> RespGetWifiStatus {
    var query = NetworkConfigPayload()
    query.cmdGetWifiStatus = CmdGetWifiStatus()
    let response = try NetworkConfigPayload(serializedData: protectedExchange(client, PROV_ENDPOINT_CONFIG, query))
    precondition(response.msg == .typeRespGetWifiStatus)
    return response.respGetWifiStatus
}

private func reset(_ client: ESPSecurity2) throws {
    var reset = NetworkCtrlPayload()
    reset.msg = .typeCmdCtrlWifiReset
    reset.cmdCtrlWifiReset = CmdCtrlWifiReset()
    let reply = try NetworkCtrlPayload(serializedData: protectedExchange(client, PROV_ENDPOINT_CONTROL, reset))
    precondition(reply.msg == .typeRespCtrlWifiReset && reply.status == .success)
}

struct HostTest {
    static func main() throws {
        host_init()
        let version = try JSONSerialization.jsonObject(with: exchange(PROV_ENDPOINT_VERSION)) as! [String: [String: Any]]
        precondition(version["prov"]?["sec_ver"] as? Int == 2)
        precondition(version["prov"]?["sec_patch_ver"] as? Int == 1)

        let (_, invalidProof) = try connect("wrong-fixture")
        precondition(invalidProof.sec2.sr1.status == .cryptoError, "Wrong client proof accepted")
        print("device rejected wrong client proof")

        let (unverifiedClient, deviceReply) = try connect()
        var tamperedProof = deviceReply
        tamperedProof.sec2.sr1.deviceProof[0] ^= 1
        do {
            _ = try unverifiedClient.getNextRequestInSession(data: tamperedProof.serializedData())
            preconditionFailure("SDK accepted a modified device proof")
        } catch {
            print("SDK rejected modified device proof")
        }

        let (client, validProof) = try connect()
        _ = try verified(client, validProof)
        precondition(host_crypto_yields() > 0, "Cooperative SRP hook did not run")
        print("ESPProvision SDK and self-developed firmware verified mutual SRP proof")
        try submit(client, password: "wrong-target")
        host_station_failed(PROV_FAILURE_AUTH)
        let authenticationFailure = try queryStatus(client)
        precondition(authenticationFailure.wifiStaState == .connectionFailed)
        precondition(authenticationFailure.wifiFailReason == .authError)
        try reset(client)

        try submit(client, password: "timeout-target")
        host_dhcp_timeout()
        let timeout = try queryStatus(client)
        precondition(timeout.wifiStaState == .disconnected)
        try reset(client)

        try submit(client, password: "correct-target")
        host_got_ipv4()
        for _ in 0..<130 {
            let status = try queryStatus(client)
            precondition(status.wifiStaState == .connected && status.wifiConnected.ip4Addr == "192.0.2.77")
        }
        print("encrypted apply, both failure resets, and IPv4 polling succeeded across nonce counter carry")

        var query = NetworkConfigPayload()
        query.cmdGetWifiStatus = CmdGetWifiStatus()
        let original = client.encrypt(data: try query.serializedData())!
        var modified = original
        modified[modified.count - 1] ^= 1
        precondition(exchange(PROV_ENDPOINT_CONFIG, modified).isEmpty, "Modified GCM tag accepted")
        precondition(exchange(PROV_ENDPOINT_CONFIG, original).isEmpty, "Failed session stayed open")
        print("modified GCM tag rejected and failed session closed")
    }
}

try HostTest.main()
