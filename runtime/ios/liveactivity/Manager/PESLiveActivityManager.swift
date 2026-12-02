import ActivityKit
import Foundation

@available(iOS 16.1, *)
public final class PESLiveActivityManager: NSObject {
    private static var activity: Activity<PESDownloadAttributes>?
    // ActivityKit activities survive process death. Keep request state serialized
    // on the main actor and re-adopt an existing activity after app relaunch.
    private static var requestInFlight = false
    private static var lastReceivedBytes: Int64 = 0
    private static var lastExpectedBytes: Int64 = 0

    @objc(startWithFileName:received:expected:paused:)
    public static func start(withFileName fileName: String, received: Int64,
                             expected: Int64, paused: Bool) {
        guard ActivityAuthorizationInfo().areActivitiesEnabled else { return }
        let safeReceived = max(0, received)
        let safeExpected = max(0, expected)
        let state = PESDownloadAttributes.ContentState(
            fileName: fileName, receivedBytes: safeReceived, expectedBytes: safeExpected,
            isPaused: paused, status: paused ? "พักการดาวน์โหลด" : "กำลังดาวน์โหลด")
        let attributes = PESDownloadAttributes(downloadID: UUID().uuidString)
        Task { @MainActor in
            guard !requestInFlight else { return }
            requestInFlight = true
            // A newly started transfer replaces any stale activity left by an
            // earlier transfer. The state is process-local, so query ActivityKit.
            for previous in Activity<PESDownloadAttributes>.activities {
                if #available(iOS 16.2, *) {
                    await previous.end(nil, dismissalPolicy: .immediate)
                } else {
                    await previous.end(using: nil, dismissalPolicy: .immediate)
                }
            }
            if #available(iOS 16.2, *) {
                activity = try? Activity.request(
                    attributes: attributes,
                    content: ActivityContent(state: state, staleDate: nil),
                    pushType: nil)
            } else {
                activity = try? Activity.request(
                    attributes: attributes,
                    contentState: state,
                    pushType: nil)
            }
            lastReceivedBytes = safeReceived
            lastExpectedBytes = safeExpected
            requestInFlight = false
        }
    }

    @objc(updateWithFileName:received:expected:paused:)
    public static func update(withFileName fileName: String, received: Int64,
                              expected: Int64, paused: Bool) {
        let safeReceived = max(0, received)
        let safeExpected = max(0, expected)
        let state = PESDownloadAttributes.ContentState(
            fileName: fileName, receivedBytes: safeReceived, expectedBytes: safeExpected,
            isPaused: paused, status: paused ? "พักการดาวน์โหลด" : "กำลังดาวน์โหลด")
        Task { @MainActor in
            lastReceivedBytes = safeReceived
            lastExpectedBytes = safeExpected

            // When iOS relaunches the app for a background URLSession callback,
            // the static reference is gone but the Lock Screen activity remains.
            if activity == nil, let restored = Activity<PESDownloadAttributes>.activities.first {
                activity = restored
            }

            if let current = activity {
                if #available(iOS 16.2, *) {
                    await current.update(ActivityContent(state: state, staleDate: nil))
                } else {
                    await current.update(using: state)
                }
                return
            }

            // Avoid racing repeated progress callbacks while Activity.request is
            // still pending on the main actor.
            guard !requestInFlight, ActivityAuthorizationInfo().areActivitiesEnabled else { return }
            requestInFlight = true
            let attributes = PESDownloadAttributes(downloadID: UUID().uuidString)
            if #available(iOS 16.2, *) {
                activity = try? Activity.request(
                    attributes: attributes,
                    content: ActivityContent(state: state, staleDate: nil),
                    pushType: nil)
            } else {
                activity = try? Activity.request(
                    attributes: attributes,
                    contentState: state,
                    pushType: nil)
            }
            requestInFlight = false
        }
    }

    @objc(endWithFileName:success:)
    public static func end(withFileName fileName: String, success: Bool) {
        Task { @MainActor in
            // Preserve final byte counters so successful downloads show 100%
            // during the terminal dismissal window, even after process restore.
            let finalExpected = max(lastExpectedBytes, lastReceivedBytes)
            let finalReceived = success ? finalExpected : lastReceivedBytes
            let state = PESDownloadAttributes.ContentState(
                fileName: fileName, receivedBytes: finalReceived, expectedBytes: finalExpected,
                isPaused: false, status: success ? "ดาวน์โหลดเสร็จแล้ว" : "ดาวน์โหลดไม่สำเร็จ")

            let current = activity ?? Activity<PESDownloadAttributes>.activities.first
            if let current {
                if #available(iOS 16.2, *) {
                    await current.end(ActivityContent(state: state, staleDate: nil),
                                      dismissalPolicy: .after(Date().addingTimeInterval(5)))
                } else {
                    await current.end(using: state,
                                      dismissalPolicy: .after(Date().addingTimeInterval(5)))
                }
            }
            activity = nil
            lastReceivedBytes = 0
            lastExpectedBytes = 0
            requestInFlight = false
        }
    }
}
