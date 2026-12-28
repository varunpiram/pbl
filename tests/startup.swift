import Foundation

// This target builds the real model with a delayed response and no installed helper.
let PBL_HELPER_REQUIREMENT_FILE = #filePath
let PBL_BACKEND_BUNDLE = "/dev/null"

final class BackendClient {
    static var commands = [String]()
    static var callback: ((Result<Data, Error>) -> Void)?
    init(helperRequirement: String) {}
    func request(_ input: Data, completion: @escaping (Result<Data, Error>) -> Void) {
        let obj = try! JSONSerialization.jsonObject(with: input) as! [String: Any]
        Self.commands.append(obj["command"] as! String)
        Self.callback = completion
    }
}

@main struct StartupTest {
    @MainActor static func main() {
        let saved = try! JSONEncoder().encode([FocusSet(
            id: "test-pbl",
            resources: [BlockResource(name: "example.org")]
        )])
        let model = BlockerModel()
        precondition(model.startup != .ready)
        model.refresh()
        model.refresh()
        precondition(model.busy && model.startup != .ready && BackendClient.commands == ["read"])
        BackendClient.callback!(.success(Data("bad".utf8)))
        precondition(!model.busy && model.startup == .failed && model.error != nil)
        model.error = nil
        model.refresh()
        BackendClient.callback!(.success(saved))
        precondition(model.startup == .ready && model.busy && model.sets.first?.id == "test-pbl")
        precondition(BackendClient.commands == ["read", "read", "renew"])
        BackendClient.callback!(.failure(NSError(domain: "pbl", code: 123)))
        precondition(model.error != nil && model.startup == .ready && !model.busy && model.sets
            .count == 1)
        model.refresh(reconcile: false)
        model.timeZoneChanged()
        model.timeZoneChanged()
        BackendClient.callback!(.success(saved))
        precondition(model.busy && BackendClient.commands.suffix(2) == ["read", "renew"])
        BackendClient.callback!(.success(saved))
        precondition(!model.busy && model.sets.count == 1)
        let clean = BlockerModel()
        clean.refresh()
        precondition(clean.startup != .ready)
        BackendClient.callback!(.success(Data("[]".utf8)))
        precondition(clean.startup == .ready && clean.sets.isEmpty)
        BackendClient.callback!(.success(Data("[]".utf8)))
        precondition(!clean.busy)
        print(
            "PASS delayed startup, malformed response, retry, failed renewal, timezone while busy, fresh install"
        )
    }
}
