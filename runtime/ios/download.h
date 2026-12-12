#pragma once
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const PESDownloadStateDidChangeNotification;

typedef void (^PESDownloadProgress)(int64_t received, int64_t expected, double bytesPerSecond);
typedef void (^PESDownloadCompletion)(NSURL * _Nullable fileURL, NSString * _Nullable sha256,
                                      NSError * _Nullable error);

@interface PESDownloadManager : NSObject
@property(nonatomic, readonly, getter=isRunning) BOOL running;
@property(nonatomic, readonly, getter=isPaused) BOOL paused;
+ (instancetype)sharedManager;
- (void)startURL:(NSURL *)url progress:(PESDownloadProgress)progress
      completion:(PESDownloadCompletion)completion;
- (void)startURL:(NSURL *)url headers:(NSDictionary<NSString *, NSString *> *)headers
        progress:(PESDownloadProgress)progress completion:(PESDownloadCompletion)completion;
// Like -startURL:progress:completion: but skips the Xbox 360 / XDVDFS image
// validation, so it can fetch non-ISO payloads such as patch archives
// (.zip / .cpk / CON packages) for the in-app patch store.
- (void)startPatchURL:(NSURL *)url progress:(PESDownloadProgress)progress
           completion:(PESDownloadCompletion)completion;
- (void)pause;
- (void)resume;
- (void)cancel;
- (void)setBackgroundEventsCompletionHandler:(void (^)(void))completion;
- (void)publishCurrentState;
@end

NS_ASSUME_NONNULL_END
