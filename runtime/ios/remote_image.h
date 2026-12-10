#pragma once
// Installing straight from a download link: the disc image stays on the web
// server and the installer reads the parts it needs with HTTP range requests
// (launcher/disc.h, RandomAccess), so the 8.7 GB image is never stored.
#import <Foundation/Foundation.h>
#include <cstdint>
#include <string>

namespace ios::remote
{
    // Asks the server for the first byte of `url` with these headers (the
    // cookies, referrer and user agent the download page used). True when it
    // answers with that byte and the whole size, which a range reader needs;
    // false with a reason for the log when it does not.
    bool Probe(NSURL* url, NSDictionary<NSString*, NSString*>* headers, uint64_t& size, std::string& why);

    // Remembers the link under a short name the installer is given instead
    // of the URL ("remote:1"), so links with tokens stay out of the log.
    std::string Register(NSURL* url, NSDictionary<NSString*, NSString*>* headers, uint64_t size);

    // Hands install::Source::Open the reader for such names. Once, at start.
    void Install();
}
