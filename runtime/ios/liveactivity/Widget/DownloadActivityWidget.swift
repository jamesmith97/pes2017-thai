import ActivityKit
import SwiftUI
import WidgetKit
import PESLiveActivityKit

@available(iOS 16.1, *)
struct DownloadActivityWidget: Widget {
    var body: some WidgetConfiguration {
        ActivityConfiguration(for: PESDownloadAttributes.self) { context in
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Image(systemName: "arrow.down.circle.fill").font(.title2)
                    Text(context.state.status).font(.headline)
                    Spacer()
                    Text(progress(context.state)).font(.headline.monospacedDigit())
                }
                Text(context.state.fileName).font(.subheadline).lineLimit(1)
                ProgressView(value: fraction(context.state))
                    .tint(context.state.isPaused ? .orange : .green)
                Text("\(bytes(context.state.receivedBytes)) จาก \(bytes(context.state.expectedBytes))")
                    .font(.caption).foregroundStyle(.secondary)
            }
            .padding()
            .activityBackgroundTint(Color.black.opacity(0.85))
            .activitySystemActionForegroundColor(.white)
        } dynamicIsland: { context in
            DynamicIsland {
                DynamicIslandExpandedRegion(.leading) {
                    Image(systemName: context.state.isPaused ? "pause.circle.fill" : "arrow.down.circle.fill")
                        .foregroundStyle(context.state.isPaused ? .orange : .green)
                }
                DynamicIslandExpandedRegion(.trailing) {
                    Text(progress(context.state)).font(.title3.monospacedDigit())
                }
                DynamicIslandExpandedRegion(.center) {
                    Text(context.state.fileName).lineLimit(1)
                }
                DynamicIslandExpandedRegion(.bottom) {
                    ProgressView(value: fraction(context.state)).tint(.green)
                    Text("\(bytes(context.state.receivedBytes)) / \(bytes(context.state.expectedBytes))")
                        .font(.caption2).foregroundStyle(.secondary)
                }
            } compactLeading: {
                Image(systemName: context.state.isPaused ? "pause.fill" : "arrow.down")
            } compactTrailing: {
                Text(progress(context.state)).font(.caption2.monospacedDigit())
            } minimal: {
                Image(systemName: "arrow.down")
            }
            .keylineTint(.green)
        }
    }

    private func fraction(_ state: PESDownloadAttributes.ContentState) -> Double {
        guard state.expectedBytes > 0 else { return 0 }
        return min(1, max(0, Double(state.receivedBytes) / Double(state.expectedBytes)))
    }

    private func progress(_ state: PESDownloadAttributes.ContentState) -> String {
        guard state.expectedBytes > 0 else { return state.isPaused ? "พัก" : "…" }
        return "\(Int(fraction(state) * 100))%"
    }

    private func bytes(_ value: Int64) -> String {
        ByteCountFormatter.string(fromByteCount: value, countStyle: .file)
    }
}

@main
struct PESDownloadActivityBundle: WidgetBundle {
    var body: some Widget { DownloadActivityWidget() }
}
