#import <Foundation/Foundation.h>
#include <stdlib.h>
#include <string.h>

int h1_ios_http_get(const char *url, unsigned max, uint8_t **out, unsigned *out_size) {
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    int rc = -1;
    if (url && out && out_size) {
        NSURL *u = [NSURL URLWithString:[NSString stringWithUTF8String:url]];
        if (u) {
            NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:u];
            [req setTimeoutInterval:15.0];
            NSURLResponse *resp = nil;
            NSError *err = nil;
            NSData *d = [NSURLConnection sendSynchronousRequest:req returningResponse:&resp error:&err];
            if (d && !err) {
                unsigned n = (unsigned)[d length];
                if (n > max) n = max;
                uint8_t *buf = (uint8_t *)malloc(n ? n : 1);
                if (buf) {
                    if (n) memcpy(buf, [d bytes], n);
                    *out = buf; *out_size = n; rc = 0;
                }
            }
        }
    }
    [pool drain];
    return rc;
}
