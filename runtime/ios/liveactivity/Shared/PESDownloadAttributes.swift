import ActivityKit
import Foundation

@available(iOS 16.1, *)
public struct PESDownloadAttributes: ActivityAttributes {
    public struct ContentState: Codable, Hashable {
        public var fileName: String
        public var receivedBytes: Int64
        public var expectedBytes: Int64
        public var isPaused: Bool
        public var status: String

        public init(fileName: String, receivedBytes: Int64, expectedBytes: Int64,
                    isPaused: Bool, status: String) {
            self.fileName = fileName
            self.receivedBytes = receivedBytes
            self.expectedBytes = expectedBytes
            self.isPaused = isPaused
            self.status = status
        }
    }

    public var downloadID: String
    public init(downloadID: String) { self.downloadID = downloadID }
}
