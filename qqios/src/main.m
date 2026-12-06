#import <UIKit/UIKit.h>
#import <Foundation/Foundation.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include "qq.h"
#include "avatars.h"
#include "h1_filesystem.h"

static char gStage[192] = "boot";
static char gCrashPath[512];
static char gUiLogPath[512];
static void raw_write(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { write(fd, text, strlen(text)); fsync(fd); close(fd); }
}
static void crash_handler(int sig)
{
    char msg[320];
    snprintf(msg, sizeof msg, "CRASH signal=%d stage=%s\n", sig, gStage);
    raw_write(gCrashPath, msg);
    _exit(128 + sig);
}
static void exception_handler(NSException *e)
{
    char msg[768];
    snprintf(msg, sizeof msg, "CRASH exception=%s reason=%s stage=%s\n",
        [[e name] UTF8String], [[e reason] UTF8String], gStage);
    raw_write(gCrashPath, msg);
}
static void ui_diag(NSString *fmt, ...)
{
    char line[512]; va_list ap; time_t t = time(NULL);
    va_start(ap, fmt);
    NSString *msg = [[NSString alloc] initWithFormat:fmt arguments:ap];
    va_end(ap);
    const char *utf = msg ? [msg UTF8String] : "";
    snprintf(line, sizeof line, "%s", utf ? utf : "");
    snprintf(gStage, sizeof gStage, "%s", line);
    char out[640];
    snprintf(out, sizeof out, "%ld %s\n", (long)t, line);
    raw_write(gUiLogPath, out);
    [msg release];
}

/* glue.c */
int  glue_qr_copy(uint8_t *out, unsigned cap);
int  glue_qr_phase(void);
void glue_status_copy(char *out, unsigned cap);
void glue_reset_qr(void);
void glue_login_refresh(void);
void h1_ios_start(const char *root);
void h1_ios_stop(void);
void host_bootstrap(void);
void qq_saved_session_forget(void);

static NSString *b64(const uint8_t *d, unsigned n)
{
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    NSMutableString *s = [NSMutableString stringWithCapacity:n * 4 / 3 + 8];
    unsigned i;
    for (i = 0; i + 2 < n; i += 3) {
        unsigned v = (d[i] << 16) | (d[i+1] << 8) | d[i+2];
        [s appendFormat:@"%c%c%c%c", t[(v>>18)&63], t[(v>>12)&63], t[(v>>6)&63], t[v&63]];
    }
    if (i < n) {
        unsigned v = d[i] << 16;
        if (i + 1 < n) v |= d[i+1] << 8;
        [s appendFormat:@"%c%c", t[(v>>18)&63], t[(v>>12)&63]];
        [s appendString:(i + 1 < n) ? @"==" : @"="];
    }
    return s;
}

static NSString *J(NSDictionary *d)
{
    NSData *data = [NSJSONSerialization dataWithJSONObject:d options:0 error:NULL];
    if (!data) return @"{}";
    NSString *s = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    return s ? [s autorelease] : @"{}";
}

static NSString *dec(NSString *s)
{
    return [s stringByReplacingPercentEscapesUsingEncoding:NSUTF8StringEncoding];
}

/* 彻底清空 App 的 Documents：会话、身份、二维码、历史、头像和日志全部删掉。
   之后由 host_bootstrap 重新建目录和 H1QQ.ID。 */
static void purge_app_documents(void)
{
    NSString *doc = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
    if (!doc) return;
    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm removeItemAtPath:doc error:NULL]) {
        NSArray *items = [fm contentsOfDirectoryAtPath:doc error:NULL];
        for (NSString *item in items) [fm removeItemAtPath:[doc stringByAppendingPathComponent:item] error:NULL];
    }
    [fm createDirectoryAtPath:doc withIntermediateDirectories:YES attributes:nil error:NULL];
}

/* 引擎里的 char 数组不保证结尾有 0，按容量截断，非法 UTF-8 也不崩 */
static NSString *S(const char *p, unsigned cap)
{
    if (!p) return @"";
    unsigned n = 0;
    while (n < cap && p[n]) n++;
    NSString *s = [[[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding] autorelease];
    return s ? s : @"";
}

@interface QQApp : UIResponder <UIApplicationDelegate, UIWebViewDelegate>
{
    UIWindow *_window;
    UIWebView *_web;
    dispatch_queue_t _q;
    BOOL _loginRunning;
    BOOL _loggedIn;
    NSString *_selfId;
    NSString *_selfName;
    NSString *_loginError;
    NSTimer *_timer;
}
- (void)startLogin;
- (void)reply:(NSString *)cb json:(NSString *)json;
@end

@implementation QQApp

- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)opt
{
    (void)opt;
    _q = dispatch_queue_create("qq.engine", NULL);
    _window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    _web = [[UIWebView alloc] initWithFrame:_window.bounds];
    _web.delegate = self;
    _web.scalesPageToFit = NO;
    _web.opaque = NO;
    _web.backgroundColor = [UIColor whiteColor];
    _web.userInteractionEnabled = YES;
    _web.scrollView.bounces = NO;
    _web.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    UIViewController *vc = [[[UIViewController alloc] init] autorelease];
    vc.view = _web;
    _window.rootViewController = vc;
    [_window makeKeyAndVisible];
    [[UIApplication sharedApplication] setStatusBarHidden:YES];

    NSString *root = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
    snprintf(gCrashPath, sizeof gCrashPath, "%s/qq-crash.log", [root UTF8String]);
    snprintf(gUiLogPath, sizeof gUiLogPath, "%s/qq-ui.log", [root UTF8String]);
    NSSetUncaughtExceptionHandler(&exception_handler);
    signal(SIGSEGV, crash_handler); signal(SIGABRT, crash_handler); signal(SIGBUS, crash_handler);
    signal(SIGILL, crash_handler); signal(SIGFPE, crash_handler);
    ui_diag(@"launch root=%@", root);
    h1_ios_start([root UTF8String]);
    ui_diag(@"engine started");
    NSString *prev = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:gCrashPath] encoding:NSUTF8StringEncoding error:NULL];
    if ([prev length]) {
        if ([prev length] > 1500) prev = [prev substringFromIndex:[prev length] - 1500];
        qq_app_diag("PREVCRASH %s", [prev UTF8String]);
        qq_native_save_report();
        unlink(gCrashPath);
    }

    NSString *page = [[NSBundle mainBundle] pathForResource:@"index" ofType:@"html"];
    [_web loadRequest:[NSURLRequest requestWithURL:[NSURL fileURLWithPath:page]]];

    _timer = [NSTimer scheduledTimerWithTimeInterval:3.0 target:self selector:@selector(onTick:) userInfo:nil repeats:YES];
    return YES;
}

- (void)dealloc
{
    [_timer invalidate]; [_selfId release]; [_selfName release]; [_loginError release];
    [_web release]; [_window release];
    [super dealloc];
}

- (void)onTick:(NSTimer *)t
{
    (void)t;
    if (!_loggedIn) return;
    dispatch_async(_q, ^{
        @autoreleasepool {
            qq_config cfg = {1};
            qq_tick();
            qq_avatar_tick();
        }
    });
}

- (void)touchesBegan:(NSSet *)touches withEvent:(UIEvent *)event {}

/* ---------- JS 桥 ---------- */
- (BOOL)webView:(UIWebView *)web shouldStartLoadWithRequest:(NSURLRequest *)req navigationType:(UIWebViewNavigationType)nt
{
    (void)web; (void)nt;
    NSURL *u = [req URL];
    if (![[u scheme] isEqualToString:@"qqx"]) return YES;
    NSMutableDictionary *p = [NSMutableDictionary dictionary];
    NSString *q = [u query];
    if (q) {
        NSArray *parts = [q componentsSeparatedByString:@"&"];
        for (NSString *part in parts) {
            NSRange r = [part rangeOfString:@"="];
            if (r.location == NSNotFound) continue;
            NSString *k = [part substringToIndex:r.location];
            NSString *v = dec([part substringFromIndex:r.location + 1]);
            if (k && v) [p setObject:v forKey:k];
        }
    }
    NSString *cmd = [[u host] lowercaseString];
    NSString *cb = [p objectForKey:@"cb"];
    if (!cb) return NO;
    [self handle:cmd p:p cb:cb];
    return NO;
}

- (void)handle:(NSString *)cmd p:(NSDictionary *)p cb:(NSString *)cb
{
    if ([cmd isEqualToString:@"status"]) {
        uint8_t qr[16384];
        int n = glue_qr_copy(qr, sizeof qr);
        NSString *img = n > 0 ? b64(qr, (unsigned)n) : @"";
        char st[192]; glue_status_copy(st, sizeof st);
        NSMutableDictionary *d = [NSMutableDictionary dictionary];
        [d setObject:[NSNumber numberWithInt:(int)glue_qr_phase()] forKey:@"phase"];
        [d setObject:img forKey:@"qr"];
        [d setObject:[NSString stringWithUTF8String:st] forKey:@"status"];
        [d setObject:[NSNumber numberWithBool:_loggedIn] forKey:@"logged"];
        [d setObject:(_selfId ? _selfId : @"") forKey:@"id"];
        [d setObject:(_selfName ? _selfName : @"") forKey:@"name"];
        [d setObject:(_loginError ? _loginError : @"") forKey:@"err"];
        [d setObject:[NSNumber numberWithUnsignedInt:qq_history_revision()] forKey:@"rev"];
        [self reply:cb json:J(d)];
        return;
    }
    if ([cmd isEqualToString:@"diag"]) {
        const char *eng = qq_diagnostics();
        NSString *e = eng ? [NSString stringWithUTF8String:eng] : @"";
        if (!e) e = @"";
        NSString *ui = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:gUiLogPath] encoding:NSUTF8StringEncoding error:NULL];
        NSString *cr = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:gCrashPath] encoding:NSUTF8StringEncoding error:NULL];
        if (!ui) ui = @"";
        if (!cr) cr = @"";
        if ([ui length] > 6000) ui = [ui substringFromIndex:[ui length] - 6000];
        if ([e length] > 9000) e = [e substringFromIndex:[e length] - 9000];
        NSMutableDictionary *d = [NSMutableDictionary dictionary];
        [d setObject:e forKey:@"engine"];
        [d setObject:ui forKey:@"ui"];
        [d setObject:cr forKey:@"crash"];
        [self reply:cb json:J(d)];
        return;
    }
    if ([cmd isEqualToString:@"copy"]) {
        NSString *text = [p objectForKey:@"text"];
        if (!text) text = @"";
        [[UIPasteboard generalPasteboard] setString:text];
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    if ([cmd isEqualToString:@"avatar"]) {
        NSString *aid = [p objectForKey:@"g"];
        if (!aid || ![aid length]) { [self reply:cb json:@"{\"ok\":0}"]; return; }
        dispatch_async(_q, ^{
            @autoreleasepool {
                const uint16_t *px = 0; unsigned w = 0, h = 0;
                int ok = qq_avatar_peek(1, [aid UTF8String], &px, &w, &h);
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J([NSDictionary dictionaryWithObject:[NSNumber numberWithInt:ok] forKey:@"ok"])];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"start"]) {
        [self startLogin];
        [self reply:cb json:J([NSDictionary dictionaryWithObject:[NSNumber numberWithInt:1] forKey:@"ok"])];
        return;
    }
    if ([cmd isEqualToString:@"refresh"]) {
        glue_login_refresh();
        [self reply:cb json:J([NSDictionary dictionaryWithObject:[NSNumber numberWithInt:1] forKey:@"ok"])];
        return;
    }
    if ([cmd isEqualToString:@"contacts"]) {
        int group = [[p objectForKey:@"group"] intValue];
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                qq_people *people = (qq_people *)malloc(sizeof(qq_people));
                enum qq_result e = QQ_NETWORK;
                if (people) {
                    e = qq_contacts(&cfg, group, people);
                    NSMutableDictionary *d = [NSMutableDictionary dictionary];
                    [d setObject:[NSNumber numberWithBool:(e == QQ_OK)] forKey:@"ok"];
                    [d setObject:[NSNumber numberWithInt:(int)e] forKey:@"code"];
                    if (e != QQ_OK) [d setObject:S(qq_last_error, sizeof qq_last_error) forKey:@"err"];
                    NSMutableArray *a = [NSMutableArray array];
                    if (e == QQ_OK) {
                        unsigned i;
                        for (i = 0; i < people->count; i++) {
                            qq_person *x = &people->items[i];
                            NSDictionary *o = [NSDictionary dictionaryWithObjectsAndKeys:
                                S(x->id, sizeof x->id), @"id",
                                S(x->name, sizeof x->name), @"name",
                                S(x->nick, sizeof x->nick), @"nick",
                                [NSNumber numberWithInt:group], @"group", nil];
                            [a addObject:o];
                        }
                    }
                    [d setObject:a forKey:@"items"];
                    free(people);
                    dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:J(d)]; });
                } else {
                    dispatch_async(dispatch_get_main_queue(), ^{
                        [self reply:cb json:J([NSDictionary dictionaryWithObjectsAndKeys:[NSNumber numberWithInt:0], @"ok", @"内存不足", @"err", nil])];
                    });
                }
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"recent"]) {
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_people *people = (qq_people *)malloc(sizeof(qq_people));
                uint8_t *kinds = (uint8_t *)malloc(QQ_PEOPLE_MAX);
                if (people && kinds) {
                    qq_recent_restore(people, kinds);
                    ui_diag(@"recent count=%u", people ? people->count : 0);
                    NSMutableArray *a = [NSMutableArray array];
                    unsigned i;
                    for (i = 0; i < people->count; i++) {
                        qq_person *x = &people->items[i];
                        NSDictionary *o = [NSDictionary dictionaryWithObjectsAndKeys:
                            S(x->id, sizeof x->id), @"id",
                            S((x->name[0] ? x->name : x->id), sizeof x->name), @"name",
                            [NSNumber numberWithInt:(int)kinds[i]], @"group", nil];
                        [a addObject:o];
                    }
                    NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                        [NSNumber numberWithInt:1], @"ok", a, @"items", nil];
                    dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:J(d)]; });
                }
                free(people); free(kinds);
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"history"]) {
        int group = [[p objectForKey:@"group"] intValue];
        NSString *pid = [p objectForKey:@"id"];
        ui_diag(@"history enter group=%d id=%@", group, pid);
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_messages *m = (qq_messages *)malloc(sizeof(qq_messages));
                enum qq_result e = QQ_NETWORK;
                ui_diag(@"history engine call group=%d", group);
                if (m) e = qq_history_cached(group, [pid UTF8String], m);
                ui_diag(@"history engine ret=%d count=%u", (int)e, m ? m->count : 0);
                NSMutableDictionary *d = [NSMutableDictionary dictionary];
                [d setObject:[NSNumber numberWithBool:(e == QQ_OK)] forKey:@"ok"];
                [d setObject:[NSNumber numberWithInt:(int)e] forKey:@"code"];
                if (e != QQ_OK) [d setObject:S(qq_last_error, sizeof qq_last_error) forKey:@"err"];
                NSMutableArray *a = [NSMutableArray array];
                if (e == QQ_OK) {
                    unsigned i;
                    for (i = 0; i < m->count; i++) {
                        qq_message *x = &m->items[i];
                        NSDictionary *o = [NSDictionary dictionaryWithObjectsAndKeys:
                            S(x->sender, sizeof x->sender), @"sender",
                            S(x->text, sizeof x->text), @"text",
                            S(x->sender_id, sizeof x->sender_id), @"sid",
                            [NSNumber numberWithBool:(x->mine != 0)], @"mine",
                            [NSNumber numberWithUnsignedInt:x->time], @"time", nil];
                        [a addObject:o];
                    }
                }
                [d setObject:a forKey:@"items"];
                if (m) free(m);
                dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:J(d)]; });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"send"]) {
        int group = [[p objectForKey:@"group"] intValue];
        NSString *pid = [p objectForKey:@"id"];
        NSString *text = [p objectForKey:@"text"];
        if (!text) text = @"";
        ui_diag(@"send enter group=%d id=%@", group, pid);
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                ui_diag(@"send engine call");
                enum qq_result e = qq_send(&cfg, group, [pid UTF8String], [text UTF8String]);
                ui_diag(@"send engine ret=%d", (int)e);
                NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                    [NSNumber numberWithBool:(e == QQ_OK)], @"ok",
                    [NSNumber numberWithInt:(int)e], @"code",
                    (e == QQ_OK ? @"" : S(qq_last_error, sizeof qq_last_error)), @"err", nil];
                dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:J(d)]; });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"saveRecent"]) {
        NSString *pid = [p objectForKey:@"id"];
        NSString *name = [p objectForKey:@"name"];
        int group = [[p objectForKey:@"group"] intValue];
        dispatch_async(_q, ^{
            @autoreleasepool {
                ui_diag(@"saveRecent engine id=%@ group=%d", pid, group);
                qq_person x; memset(&x, 0, sizeof x);
                snprintf(x.id, sizeof x.id, "%s", [pid UTF8String]);
                snprintf(x.name, sizeof x.name, "%s", [(name ? name : pid) UTF8String]);
                snprintf(x.nick, sizeof x.nick, "%s", [(name ? name : pid) UTF8String]);
                int ok = qq_recent_save(&x, group);
                ui_diag(@"saveRecent ret=%d id=%@ group=%d", ok, pid, group);
            }
        });
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    if ([cmd isEqualToString:@"clear"]) {
        dispatch_async(_q, ^{
            @autoreleasepool {
                int ok = qq_clear_local_history();
                NSDictionary *d = [NSDictionary dictionaryWithObject:[NSNumber numberWithInt:ok] forKey:@"ok"];
                dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:J(d)]; });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"purge"]) {
        qq_cancel = 1;
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_clear_local_history();
                qq_native_shutdown();
                qq_saved_session_forget();
                purge_app_documents();
                host_bootstrap();
                dispatch_async(dispatch_get_main_queue(), ^{
                    _loggedIn = NO;
                    [_selfId release]; _selfId = nil;
                    [_selfName release]; _selfName = nil;
                    [_loginError release]; _loginError = nil;
                    _loginRunning = NO;
                    glue_reset_qr();
                    [self reply:cb json:@"{\"ok\":1}"];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"logout"]) {
        qq_cancel = 1;
        dispatch_async(_q, ^{
            @autoreleasepool { qq_native_shutdown(); qq_saved_session_forget(); }
        });
        _loggedIn = NO;
        [_selfId release]; _selfId = nil;
        [_selfName release]; _selfName = nil;
        [_loginError release]; _loginError = nil;
        _loginRunning = NO;
        glue_reset_qr();
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    [self reply:cb json:@"{\"ok\":0,\"err\":\"未知命令\"}"];
}

- (void)reply:(NSString *)cb json:(NSString *)json
{
    if (!cb) return;
    NSString *js = [NSString stringWithFormat:@"window.__qq_reply(%@,%@);", cb, json];
    /* 不能从 shouldStartLoadWithRequest 里同步执行 JS，会重入 WebView 直接闪退 */
    dispatch_async(dispatch_get_main_queue(), ^{
        [_web stringByEvaluatingJavaScriptFromString:js];
    });
}

- (void)startLogin
{
    if (_loginRunning || _loggedIn) return;
    _loginRunning = YES;
    [_loginError release]; _loginError = nil;
    glue_reset_qr();
    dispatch_async(_q, ^{
        @autoreleasepool {
            qq_config cfg = {1};
            qq_person me; memset(&me, 0, sizeof me);
            qq_cancel = 0;
            enum qq_result e = qq_identity(&cfg, &me);
            dispatch_async(dispatch_get_main_queue(), ^{
                _loginRunning = NO;
                if (e == QQ_OK && me.id[0]) {
                    _loggedIn = YES;
                    [_selfId release]; _selfId = [S(me.id, sizeof me.id) copy];
                    [_selfName release];
                    _selfName = [S((me.nick[0] ? me.nick : (me.name[0] ? me.name : me.id)), sizeof me.nick) copy];
                } else {
                    _loginError = [[NSString alloc] initWithFormat:@"登录失败（%d）%s", (int)e, qq_last_error];
                }
            });
        }
    });
}

@end

int main(int argc, char **argv)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    int rc = UIApplicationMain(argc, argv, nil, @"QQApp");
    [pool drain];
    return rc;
}
