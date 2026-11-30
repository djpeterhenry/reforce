// HTTPS GET for the guest feed (web/Guests.hpp): NSURLSession, blocking the calling (feed) thread.

#import <Foundation/Foundation.h>

#include <memory>
#include <mutex>

#include "web/Guests.hpp"

namespace reforce::web {

std::optional<std::string> httpGet(const std::string& url, double timeoutSeconds, std::string* error,
                                   const std::string& bearer) {
    @autoreleasepool {
        // (nil for text that is not UTF-8: NSURL and the header would throw on it.)
        NSString* urlText = [NSString stringWithUTF8String:url.c_str()];
        NSURL* u = urlText ? [NSURL URLWithString:urlText] : nil;
        if (!u) {
            if (error) *error = "bad URL";
            return std::nullopt;
        }
        NSMutableURLRequest* req = [NSMutableURLRequest requestWithURL:u
                                                           cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                       timeoutInterval:timeoutSeconds];
        [req setValue:@"reforce" forHTTPHeaderField:@"User-Agent"];
        if (!bearer.empty()) {
            NSString* key = [NSString stringWithUTF8String:bearer.c_str()];
            if (!key) {
                if (error) *error = "the key is not UTF-8 text";
                return std::nullopt;
            }
            [req setValue:[@"Bearer " stringByAppendingString:key] forHTTPHeaderField:@"Authorization"];
        }
        // Shared with the completion handler, which may still run after a timeout here: it writes under the lock,
        // and once we have given up (abandoned) it writes nothing.
        struct Result {
            std::mutex m;
            std::optional<std::string> body;
            std::string err;
            bool abandoned = false;
        };
        auto result = std::make_shared<Result>();
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        NSURLSessionDataTask* task = [[NSURLSession sharedSession]
            dataTaskWithRequest:req
              completionHandler:^(NSData* data, NSURLResponse* response, NSError* e) {
                  const NSInteger status =
                      [response isKindOfClass:[NSHTTPURLResponse class]] ? ((NSHTTPURLResponse*)response).statusCode : 0;
                  std::lock_guard<std::mutex> lock(result->m);
                  if (!result->abandoned) {
                      if (e) result->err = e.localizedDescription.UTF8String ?: "request failed";
                      else if (status < 200 || status >= 300) result->err = "HTTP " + std::to_string(status);
                      else result->body = data.length ? std::string(static_cast<const char*>(data.bytes), data.length)
                                                      : std::string();
                  }
                  dispatch_semaphore_signal(done);
              }];
        [task resume];
        const bool timedOut =
            dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, int64_t((timeoutSeconds + 2) * NSEC_PER_SEC))) != 0;
        if (timedOut) [task cancel];
        std::lock_guard<std::mutex> lock(result->m);
        result->abandoned = true;
        if (timedOut) {
            if (error) *error = "timed out";
            return std::nullopt;
        }
        if (!result->body && error) *error = result->err.empty() ? "request failed" : result->err;
        return std::move(result->body);
    }
}

}  // namespace reforce::web
