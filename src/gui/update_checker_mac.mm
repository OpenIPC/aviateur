#import <Foundation/Foundation.h>

#include <dispatch/dispatch.h>
#include <string>

bool fetch_https_get_mac(const std::string& url, std::string& response_body, std::string& error_message) {
    @autoreleasepool {
        NSString* url_str = [NSString stringWithUTF8String:url.c_str()];
        NSURL* ns_url = [NSURL URLWithString:url_str];
        if (!ns_url) {
            error_message = "Invalid URL";
            return false;
        }

        NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:ns_url
                                                               cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                           timeoutInterval:10.0];
        [request setHTTPMethod:@"GET"];
        [request setValue:@"application/vnd.github+json" forHTTPHeaderField:@"Accept"];
        [request setValue:@"Aviateur" forHTTPHeaderField:@"User-Agent"];

        __block NSData* result_data = nil;
        __block NSURLResponse* result_response = nil;
        __block NSError* result_error = nil;

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        NSURLSessionDataTask* task = [[NSURLSession sharedSession]
            dataTaskWithRequest:request
              completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                  result_data = data;
                  result_response = response;
                  result_error = error;
                  dispatch_semaphore_signal(sem);
              }];
        [task resume];
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 12 * NSEC_PER_SEC));

        if (result_error) {
            error_message = [[result_error localizedDescription] UTF8String];
            return false;
        }
        if ([result_response isKindOfClass:[NSHTTPURLResponse class]]) {
            NSHTTPURLResponse* http_resp = (NSHTTPURLResponse*)result_response;
            NSInteger status = [http_resp statusCode];
            if (status >= 200 && status < 300 && result_data && [result_data length] > 0) {
                response_body.assign(static_cast<const char*>([result_data bytes]), [result_data length]);
                return true;
            }
            error_message = "HTTP status " + std::to_string(status);
            return false;
        }
        error_message = "Unexpected response";
        return false;
    }
}
