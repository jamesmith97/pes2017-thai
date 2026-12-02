import ActivityKit
import SwiftUI
import WidgetKit
import PESLiveActivity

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
                progressBar(context.state)
                Text(byteSummary(context.state))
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
                    progressBar(context.state)
                    Text(byteSummary(context.state))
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

    @ViewBuilder
    private func progressBar(_ state: PESDownloadAttributes.ContentState) -> some View {
        if state.expectedBytes > 0 {
            ProgressView(value: fraction(state))
                .tint(state.isPaused ? .orange : .green)
        } else {
            ProgressView()
                .tint(state.isPaused ? .orange : .green)
        }
    }

    private func byteSummary(_ state: PESDownloadAttributes.ContentState) -> String {
        let received = bytes(max(0, state.receivedBytes))
        guard state.expectedBytes > 0 else { return "ได้รับ \(received)" }
        return "\(received) / \(bytes(state.expectedBytes))"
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
