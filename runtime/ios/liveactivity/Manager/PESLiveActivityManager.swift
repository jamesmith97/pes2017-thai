import ActivityKit
import Foundation

@available(iOS 16.1, *)
public final class PESLiveActivityManager: NSObject {
    private static var activity: Activity<PESDownloadAttributes>?
    private static var lastReceivedBytes: Int64 = 0
    private static var lastExpectedBytes: Int64 = 0

    @objc(startWithFileName:received:expected:paused:)
    public static func start(withFileName fileName: String, received: Int64,
                             expected: Int64, paused: Bool) {
        guard ActivityAuthorizationInfo().areActivitiesEnabled else { return }
        lastReceivedBytes = received
        lastExpectedBytes = expected
        lastReceivedBytes = received
        lastExpectedBytes = expected
        let state = PESDownloadAttributes.ContentState(
            fileName: fileName, receivedBytes: received, expectedBytes: expected,
            isPaused: paused, status: paused ? "พักการดาวน์โหลด" : "กำลังดาวน์โหลด")
        let attributes = PESDownloadAttributes(downloadID: UUID().uuidString)
        Task { @MainActor in
            // A replacement download must not leave an earlier Dynamic Island
            // activity visible after the user starts a new transfer.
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
        }
    }

    @objc(updateWithFileName:received:expected:paused:)
    public static func update(withFileName fileName: String, received: Int64,
                              expected: Int64, paused: Bool) {
        let state = PESDownloadAttributes.ContentState(
            fileName: fileName, receivedBytes: received, expectedBytes: expected,
            isPaused: paused, status: paused ? "พักการดาวน์โหลด" : "กำลังดาวน์โหลด")
        Task { @MainActor in
            if activity == nil {
                start(withFileName: fileName, received: received, expected: expected, paused: paused)
                return
            }
            if #available(iOS 16.2, *) {
                await activity?.update(ActivityContent(state: state, staleDate: nil))
            } else {
                await activity?.update(using: state)
            }
        }
    }

    @objc(endWithFileName:success:)
    public static func end(withFileName fileName: String, success: Bool) {
        // Preserve the final byte counters so the Lock Screen and Dynamic
        // Island show 100% on success instead of reverting to an indeterminate
        // progress indicator during the terminal dismissal window.
        let finalExpected = max(lastExpectedBytes, lastReceivedBytes)
        let finalReceived = success ? finalExpected : lastReceivedBytes
        let state = PESDownloadAttributes.ContentState(
            fileName: fileName, receivedBytes: finalReceived, expectedBytes: finalExpected,
            isPaused: false, status: success ? "ดาวน์โหลดเสร็จแล้ว" : "ดาวน์โหลดไม่สำเร็จ")
        Task { @MainActor in
            if #available(iOS 16.2, *) {
                await activity?.end(ActivityContent(state: state, staleDate: nil), dismissalPolicy: .after(Date().addingTimeInterval(5)))
            } else {
                await activity?.end(using: state, dismissalPolicy: .after(Date().addingTimeInterval(5)))
            }
            activity = nil
            lastReceivedBytes = 0
            lastExpectedBytes = 0
        }
    }
}
