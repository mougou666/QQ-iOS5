#import <UIKit/UIKit.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <sys/mman.h>
#include <errno.h>
extern void sys_icache_invalidate(void *, size_t);
extern void sys_dcache_flush(void *, size_t);
extern int h1_ios_http_get(const char *url, unsigned max, uint8_t **out, unsigned *out_size);
#include "qq.h"
#include "avatars.h"
#include "h1_filesystem.h"
#include "qq_business.h"
static NSString *S(const char *p, unsigned cap);
static void ui_diag(NSString *fmt, ...);

static char gStage[192] = "boot";
static char gCrashPath[512];
static char gUiLogPath[512];
static char gNotifyPrefsPath[512];
static int gNotifyOn = 1;
static NSMutableSet *gNotifyOff = nil;
static NSMutableSet *gNotifySeenMsg = nil;
static NSMutableSet *gEngineSeenMsg = nil;

/* 引擎收到新消息时回调（native_backend.c 弱符号调用） */
void h1_ios_message_notify(const qq_text_message *m)
{
    if (!m) return;
    int group = m->group ? 1 : 0;
    char keybuf[64];
    snprintf(keybuf, sizeof keybuf, "%d:%llu", group, (unsigned long long)m->peer);
    NSString *chatKey = [NSString stringWithUTF8String:keybuf];
    NSString *sender = S(m->sender_name, sizeof m->sender_name);
    NSString *text = S(m->text, sizeof m->text);
    if ([text rangeOfString:@"[[IMG:"].location != NSNotFound) text = @"[图片]";
    NSString *body = sender && [sender length] ? [NSString stringWithFormat:@"%@: %@", sender, text] : text;
    NSString *msgId = [NSString stringWithFormat:@"%d:%llu:%llu:%u", group, (unsigned long long)m->peer, (unsigned long long)m->sender, (unsigned)m->sequence];
    /* 去重后把会话自动写入“最近”，历史消息仍由引擎按会话保存 */
    if ([gEngineSeenMsg containsObject:msgId]) return;
    [gEngineSeenMsg addObject:msgId];
    if ([gEngineSeenMsg count] > 500) [gEngineSeenMsg removeAllObjects];
    qq_person rp; memset(&rp, 0, sizeof rp);
    snprintf(rp.id, sizeof rp.id, "%llu", (unsigned long long)m->peer);
    const char *nm = sender && [sender length] ? [sender UTF8String] : rp.id;
    if (group) nm = rp.id; /* 群会话不用最后发言人名字冒充群名，群名由群列表提供 */
    snprintf(rp.name, sizeof rp.name, "%s", nm);
    snprintf(rp.nick, sizeof rp.nick, "%s", nm);
    qq_recent_save(&rp, (unsigned)group);
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            if ([gNotifySeenMsg containsObject:msgId]) return;
            [gNotifySeenMsg addObject:msgId];
            if ([gNotifySeenMsg count] > 500) [gNotifySeenMsg removeAllObjects];
            if (!gNotifyOn || [gNotifyOff containsObject:chatKey]) return;
            if ([UIApplication sharedApplication].applicationState == UIApplicationStateActive) return;
            UILocalNotification *n = [[UILocalNotification alloc] init];
            n.alertBody = body;
            n.soundName = UILocalNotificationDefaultSoundName;
            n.userInfo = [NSDictionary dictionaryWithObject:chatKey forKey:@"chat"];
            [[UIApplication sharedApplication] presentLocalNotificationNow:n];
            [n release];
        }
    });
}
static void raw_write(const char *path, const char *text)
{
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 131072) unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { write(fd, text, strlen(text)); fsync(fd); close(fd); }
}
static void protect_path(const char *p)
{
    NSFileManager *fm = [NSFileManager defaultManager];
    NSString *s = [fm stringWithFileSystemRepresentation:p length:strlen(p)];
    if (!s) return;
    NSDictionary *a = [NSDictionary dictionaryWithObject:NSFileProtectionCompleteUntilFirstUserAuthentication forKey:NSFileProtectionKey];
    [fm setAttributes:a ofItemAtPath:s error:NULL];
}
static void protect_tree(const char *p)
{
    protect_path(p);
    DIR *d = opendir(p);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char q[1024];
        snprintf(q, sizeof q, "%s/%s", p, e->d_name);
        protect_tree(q);
    }
    closedir(d);
}
static void rm_tree(const char *path)
{
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[1024]; snprintf(p, sizeof p, "%s/%s", path, e->d_name);
        rm_tree(p); unlink(p); rmdir(p);
    }
    closedir(d);
    rmdir(path);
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

static NSData *make_thumb_jpeg(UIImage *img, unsigned pw, unsigned ph)
{
    if (!img || pw < 1 || ph < 1 || pw > 20000 || ph > 20000) return nil;
    CGFloat ow = (CGFloat)pw, oh = (CGFloat)ph, maxs = 180.0f, k = 1.0f;
    if (ow > maxs || oh > maxs) k = maxs / (ow > oh ? ow : oh);
    CGSize ts = CGSizeMake(ow * k, oh * k);
    UIGraphicsBeginImageContext(ts);
    [img drawInRect:CGRectMake(0, 0, ts.width, ts.height)];
    UIImage *t = UIGraphicsGetImageFromCurrentImageContext();
    UIGraphicsEndImageContext();
    if (!t) return nil;
    NSData *d = UIImageJPEGRepresentation(t, 0.62);
    if (d && [d length] > 60000) d = UIImageJPEGRepresentation(t, 0.35);
    return d;
}

static NSString *J(NSDictionary *d)
{
    NSData *data = [NSJSONSerialization dataWithJSONObject:d options:0 error:NULL];
    if (!data) return @"{}";
    NSString *s = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    return s ? [s autorelease] : @"{}";
}

static NSString *fav_dir_path(void)
{
    NSString *doc = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
    if (!doc) return @"";
    NSString *dir = [doc stringByAppendingPathComponent:@"favstickers"];
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:NULL];
    return dir;
}
static BOOL fav_id_ok(NSString *s)
{
    if (!s || ![s length] || [s length] > 80) return NO;
    NSCharacterSet *ok = [NSCharacterSet characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSCharacterSet *bad = [ok invertedSet];
    return [s rangeOfCharacterFromSet:bad].location == NSNotFound && [s rangeOfString:@".."].location == NSNotFound;
}
static NSString *fav_thumb_url(UIImage *img, unsigned pw, unsigned ph)
{
    if (!img || pw < 1 || ph < 1) return @"";
    CGFloat ow = (CGFloat)pw, oh = (CGFloat)ph, maxs = 96.0f, k = 1.0f;
    if (ow > maxs || oh > maxs) k = maxs / (ow > oh ? ow : oh);
    CGSize ts = CGSizeMake(ow * k, oh * k);
    UIGraphicsBeginImageContext(ts);
    [img drawInRect:CGRectMake(0, 0, ts.width, ts.height)];
    UIImage *t = UIGraphicsGetImageFromCurrentImageContext();
    UIGraphicsEndImageContext();
    NSData *d = t ? UIImageJPEGRepresentation(t, 0.62) : nil;
    if (!d || ![d length] || [d length] > 30000) return @"";
    return [@"data:image/jpeg;base64," stringByAppendingString:b64((const uint8_t *)[d bytes], (unsigned)[d length])];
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

/* ---------- 1.3.0 设备 / 资料 / 空间辅助 ---------- */
static NSString *urlenc(NSString *s)
{
    if (!s) return @"";
    NSString *e = (NSString *)CFURLCreateStringByAddingPercentEscapes(kCFAllocatorDefault, (CFStringRef)s, NULL,
        CFSTR("!*'();:@&=+$,/?%#[]\""), kCFStringEncodingUTF8);
    return e ? [e autorelease] : @"";
}
static NSString *fmtSize(unsigned long long n)
{
    if (n < 1024) return [NSString stringWithFormat:@"%llu B", n];
    if (n < 1024ULL * 1024) return [NSString stringWithFormat:@"%.1f KB", (double)n / 1024.0];
    if (n < 1024ULL * 1024 * 1024) return [NSString stringWithFormat:@"%.1f MB", (double)n / 1048576.0];
    return [NSString stringWithFormat:@"%.2f GB", (double)n / 1073741824.0];
}
static unsigned long long treeSize(NSString *path)
{
    if (![path length]) return 0;
    NSFileManager *fm = [NSFileManager defaultManager];
    BOOL isDir = NO;
    if (![fm fileExistsAtPath:path isDirectory:&isDir]) return 0;
    if (!isDir) {
        NSDictionary *a = [fm attributesOfItemAtPath:path error:NULL];
        return a ? [[a objectForKey:NSFileSize] unsignedLongLongValue] : 0;
    }
    unsigned long long total = 0;
    NSDirectoryEnumerator *en = [fm enumeratorAtPath:path];
    NSString *rel;
    while ((rel = [en nextObject])) {
        NSDictionary *a = [[en fileAttributes] retain];
        if ([[a objectForKey:NSFileType] isEqualToString:NSFileTypeRegular])
            total += [[a objectForKey:NSFileSize] unsignedLongLongValue];
        [a release];
    }
    return total;
}
static NSString *deviceModelName(NSString *machine)
{
    if (![machine length]) return @"未知";
    NSDictionary *map = [NSDictionary dictionaryWithObjectsAndKeys:
        @"iPhone 4S", @"iPhone4,1",
        @"iPhone 5", @"iPhone5,1", @"iPhone 5", @"iPhone5,2",
        @"iPhone 5c", @"iPhone5,3", @"iPhone 5c", @"iPhone5,4",
        @"iPhone 5s", @"iPhone6,1", @"iPhone 5s", @"iPhone6,2",
        @"iPhone 4", @"iPhone3,1", @"iPhone 4", @"iPhone3,2", @"iPhone 4", @"iPhone3,3",
        @"iPhone 3GS", @"iPhone2,1", @"iPhone 3G", @"iPhone1,2", @"iPhone", @"iPhone1,1",
        @"iPod touch 5", @"iPod5,1", @"iPod touch 4", @"iPod4,1",
        @"iPad 1", @"iPad1,1",
        @"iPad 2", @"iPad2,1", @"iPad 2", @"iPad2,2", @"iPad 2", @"iPad2,3", @"iPad 2", @"iPad2,4",
        @"iPad mini", @"iPad2,5", @"iPad mini", @"iPad2,6", @"iPad mini", @"iPad2,7",
        @"iPad 3", @"iPad3,1", @"iPad 3", @"iPad3,2", @"iPad 3", @"iPad3,3",
        @"iPad 4", @"iPad3,4", @"iPad 4", @"iPad3,5", @"iPad 4", @"iPad3,6",
        @"iPad Air", @"iPad4,1", @"iPad Air", @"iPad4,2", @"iPad Air", @"iPad4,3",
        @"iPad mini 2", @"iPad4,4", @"iPad mini 2", @"iPad4,5", @"iPad mini 2", @"iPad4,6",
        @"iPad mini 3", @"iPad4,7", @"iPad mini 3", @"iPad4,8", @"iPad mini 3", @"iPad4,9",
        nil];
    NSString *n = [map objectForKey:machine];
    return n ? [NSString stringWithFormat:@"%@ (%@)", n, machine] : machine;
}
static NSString *cpuArchName(void)
{
    int type = 0, sub = 0;
    size_t sz = sizeof type;
    sysctlbyname("hw.cputype", &type, &sz, NULL, 0);
    sz = sizeof sub;
    sysctlbyname("hw.cpusubtype", &sub, &sz, NULL, 0);
    if (type == 12) {
        if (sub == 6) return @"armv6";
        if (sub == 9) return @"armv7";
        if (sub == 11) return @"armv7s";
        if (sub == 12) return @"armv7k";
        return [NSString stringWithFormat:@"arm(sub%d)", sub];
    }
    if (type == 16777228) return (sub == 2) ? @"arm64e" : @"arm64";
    return [NSString stringWithFormat:@"cpu(%d/%d)", type, sub];
}
static NSData *hget(NSString *url, NSString *cookie, NSString *referer, long *statusOut)
{
    if (![url length]) return nil;
    NSURL *u = [NSURL URLWithString:url];
    if (!u) return nil;
    NSMutableURLRequest *rq = [NSMutableURLRequest requestWithURL:u cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:6.0];
    [rq setValue:@"Mozilla/5.0 (iPhone; CPU iPhone OS 6_1_3 like Mac OS X) AppleWebKit/536.26 (KHTML, like Gecko) Mobile/10B329 QQ/6.5.0" forHTTPHeaderField:@"User-Agent"];
    [rq setValue:@"zh-CN,zh;q=0.8" forHTTPHeaderField:@"Accept-Language"];
    if ([cookie length]) [rq setValue:cookie forHTTPHeaderField:@"Cookie"];
    if ([referer length]) [rq setValue:referer forHTTPHeaderField:@"Referer"];
    NSURLResponse *resp = nil;
    NSError *err = nil;
    NSData *d = [NSURLConnection sendSynchronousRequest:rq returningResponse:&resp error:&err];
    long st = 0;
    if ([resp isKindOfClass:[NSHTTPURLResponse class]]) st = (long)[(NSHTTPURLResponse *)resp statusCode];
    if (statusOut) *statusOut = st;
    ui_diag(@"http %@ status=%ld len=%lu err=%ld", [u host], st, (unsigned long)[d length], (long)[err code]);
    return (d && !err) ? d : nil;
}
static unsigned gtkOf(const char *skey)
{
    unsigned h = 5381;
    if (skey) while (*skey) { h += (h << 5) + (unsigned char)(*skey); skey++; }
    return h & 0x7fffffffU;
}
static id jfind(id o, NSString *key, int depth)
{
    if (!o || depth < 0) return nil;
    if ([o isKindOfClass:[NSDictionary class]]) {
        id v = [o objectForKey:key];
        if (v) return v;
        NSEnumerator *e = [o keyEnumerator];
        id k;
        while ((k = [e nextObject])) {
            id r = jfind([o objectForKey:k], key, depth - 1);
            if (r) return r;
        }
    } else if ([o isKindOfClass:[NSArray class]]) {
        NSEnumerator *e = [o objectEnumerator];
        id x;
        while ((x = [e nextObject])) {
            id r = jfind(x, key, depth - 1);
            if (r) return r;
        }
    }
    return nil;
}
static long long jnum(id o, NSString *key)
{
    id v = jfind(o, key, 4);
    if ([v isKindOfClass:[NSNumber class]]) return [v longLongValue];
    if ([v isKindOfClass:[NSString class]]) return [v longLongValue];
    return 0;
}
static NSString *jstr(id o, NSString *key)
{
    id v = jfind(o, key, 4);
    if ([v isKindOfClass:[NSString class]]) return v;
    if ([v isKindOfClass:[NSNumber class]]) return [v stringValue];
    return nil;
}
static NSString *reFirst(NSString *s, NSString *pat)
{
    if (![s length]) return nil;
    NSRegularExpression *re = [NSRegularExpression regularExpressionWithPattern:pat options:NSRegularExpressionCaseInsensitive error:NULL];
    if (!re) return nil;
    NSTextCheckingResult *m = [re firstMatchInString:s options:0 range:NSMakeRange(0, [s length])];
    if (!m || [m numberOfRanges] < 2) return nil;
    NSRange r = [m rangeAtIndex:1];
    if (r.location == NSNotFound) return nil;
    return [s substringWithRange:r];
}
static void putNum(NSMutableDictionary *d, NSString *k, long long v, long long base)
{
    if (v >= base) [d setObject:[NSNumber numberWithLongLong:v] forKey:k];
}
static void putStr(NSMutableDictionary *d, NSString *k, NSString *v)
{
    if ([v length]) [d setObject:v forKey:k];
}

/* 解析空间主页内嵌的 ownerProfileSummary 数组：
   [0]昵称 [1]性别(0男/1女) [2]年龄 [3]地区 [4]空间昵称 [5]个性签名 [6]生日 */
static void parseOwnerSummary(NSString *hs, NSMutableDictionary *d)
{
    if (![hs length]) return;
    NSRange r = [hs rangeOfString:@"ownerProfileSummary="];
    if (r.location == NSNotFound) return;
    NSUInteger p = r.location + r.length;
    NSRange rb = [hs rangeOfString:@"[" options:0 range:NSMakeRange(p, [hs length] - p)];
    if (rb.location == NSNotFound) return;
    NSUInteger e = rb.location + 1, lim = [hs length];
    if (lim - rb.location > 4000) lim = rb.location + 4000;
    BOOL inStr = NO, esc = NO;
    for (; e < lim; e++) {
        unichar ch = [hs characterAtIndex:e];
        if (inStr) {
            if (esc) esc = NO;
            else if (ch == '\\') esc = YES;
            else if (ch == '"') inStr = NO;
        } else {
            if (ch == '"') inStr = YES;
            else if (ch == ']') break;
        }
    }
    if (e >= lim) return;
    NSString *js = [hs substringWithRange:NSMakeRange(rb.location, e - rb.location + 1)];
    NSData *jd = [js dataUsingEncoding:NSUTF8StringEncoding];
    if (!jd) return;
    id arr = [NSJSONSerialization JSONObjectWithData:jd options:0 error:NULL];
    if (![arr isKindOfClass:[NSArray class]] || [arr count] < 4) return;
    id v;
    v = [arr objectAtIndex:0];
    if ([v isKindOfClass:[NSString class]] && [v length] && ![d objectForKey:@"xlname"])
        [d setObject:v forKey:@"xlname"];
    v = [arr objectAtIndex:1];
    if ([v isKindOfClass:[NSNumber class]]) {
        int g = [v intValue];
        if (g == 0 || g == 1) [d setObject:[NSNumber numberWithInt:(g == 1 ? 2 : 1)] forKey:@"xsex"];
    }
    v = [arr objectAtIndex:2];
    if ([v isKindOfClass:[NSNumber class]] && [v intValue] > 0) putNum(d, @"xage", [v intValue], 1);
    v = [arr objectAtIndex:3];
    if ([v isKindOfClass:[NSString class]] && [v length]) {
        NSString *rg = v;
        NSRange q = [rg rangeOfString:@"@@"];
        if (q.location != NSNotFound) rg = [rg substringToIndex:q.location];
        while ([rg hasSuffix:@"@"]) rg = [rg substringToIndex:[rg length] - 1];
        rg = [rg stringByReplacingOccurrencesOfString:@"@" withString:@" "];
        putStr(d, @"region", rg);
    }
    if ([arr count] > 4) {
        v = [arr objectAtIndex:4];
        if ([v isKindOfClass:[NSString class]] && [v length]) putStr(d, @"qzname", v);
    }
    if ([arr count] > 5) {
        v = [arr objectAtIndex:5];
        if ([v isKindOfClass:[NSString class]] && [v length]) putStr(d, @"sign", v);
    }
    if ([arr count] > 6) {
        v = [arr objectAtIndex:6];
        if ([v isKindOfClass:[NSString class]]) {
            NSString *bv = reFirst(v, @"([0-9]{4})[-/.年]([0-9]{1,2})[-/.月]([0-9]{1,2})");
            (void)bv;
            NSRegularExpression *bre = [NSRegularExpression regularExpressionWithPattern:@"([0-9]{4})[-/.年]([0-9]{1,2})[-/.月]([0-9]{1,2})" options:0 error:NULL];
            NSTextCheckingResult *bm = bre ? [bre firstMatchInString:v options:0 range:NSMakeRange(0, [v length])] : nil;
            if (bm && [bm numberOfRanges] >= 4) {
                int yy = [[v substringWithRange:[bm rangeAtIndex:1]] intValue];
                int mm = [[v substringWithRange:[bm rangeAtIndex:2]] intValue];
                int dd = [[v substringWithRange:[bm rangeAtIndex:3]] intValue];
                if (yy >= 1900 && yy <= 2100 && mm >= 1 && mm <= 12 && dd >= 1 && dd <= 31)
                    putStr(d, @"birthday", [NSString stringWithFormat:@"%04d-%02d-%02d", yy, mm, dd]);
            }
        }
    }
}

/* 空间信息（xiaoapi 公开接口）+ 登录态下会员/QQ等级（club.vip）与空间主页（qzone） */
static void fetchQzoneData(NSString *uid, BOOL selfFlag, NSMutableDictionary *d)
{
    NSData *xd = hget([NSString stringWithFormat:@"https://xiaoapi.cn/v1/qzone_info.php?qq=%@", urlenc(uid)], nil, nil, NULL);
    if (xd) {
        id root = [NSJSONSerialization JSONObjectWithData:xd options:0 error:NULL];
        id data = [root isKindOfClass:[NSDictionary class]] ? [root objectForKey:@"data"] : nil;
        if ([data isKindOfClass:[NSDictionary class]]) {
            id ui = [data objectForKey:@"user_info"];
            if ([ui isKindOfClass:[NSDictionary class]]) {
                putStr(d, @"xlname", jstr(ui, @"name"));
                putStr(d, @"qzname", jstr(ui, @"qzone_name"));
                putStr(d, @"qzdesc", jstr(ui, @"qzone_desc"));
                putStr(d, @"constellation", jstr(ui, @"constellation"));
                NSString *g = jstr(ui, @"gender");
                if ([g isEqualToString:@"男"]) [d setObject:[NSNumber numberWithInt:1] forKey:@"xsex"];
                else if ([g isEqualToString:@"女"]) [d setObject:[NSNumber numberWithInt:2] forKey:@"xsex"];
                putNum(d, @"xage", jnum(ui, @"age"), 1);
            }
            id qi = [data objectForKey:@"qzone_info"];
            if ([qi isKindOfClass:[NSDictionary class]]) {
                putNum(d, @"qzpic", jnum(qi, @"pic_count"), 0);
                putNum(d, @"qzshuo", jnum(qi, @"shuoshuo_count"), 0);
                putNum(d, @"qzvtoday", jnum(qi, @"visitor_today_count"), 0);
                putNum(d, @"qzvall", jnum(qi, @"visitor_all_count"), 0);
            }
            id vi = [data objectForKey:@"vip_info"];
            if ([vi isKindOfClass:[NSDictionary class]]) {
                long long isv = jnum(vi, @"isVip"), lv = jnum(vi, @"level"), sc = jnum(vi, @"vip_score"), sp = jnum(vi, @"vip_speed");
                if (isv > 0) [d setObject:[NSNumber numberWithInt:1] forKey:@"xvip"];
                putNum(d, @"xviplevel", lv, 1);
                putNum(d, @"xvipgrowth", sc, 0);
                putNum(d, @"xvipspeed", sp, 1);
                putNum(d, @"xvipratio", jnum(vi, @"vip_ratio"), 0);
            }
        }
    }
    if (!xd) return; /* 网络不可用时直接返回协议资料，避免连续超时 */
    if (!selfFlag) return;
    char skey[300] = "", vpsk[300] = "", qpsk[300] = "", pt4[300] = "";
    int sn = qq_web_skey(skey, sizeof skey);
    int vn = qq_web_pskey("vip", vpsk, sizeof vpsk, NULL, 0);
    int qn = qq_web_pskey("qzone", qpsk, sizeof qpsk, pt4, sizeof pt4);
    if (sn <= 0 && vn <= 0 && qn <= 0) { ui_diag(@"qzone no tickets"); return; }
    NSString *ref = @"https://club.vip.qq.com/";
    if (vn > 0 || sn > 0) {
        const char *useKey = vn > 0 ? vpsk : skey;
        unsigned gtk = gtkOf(useKey);
        NSString *cookie;
        if (vn > 0)
            cookie = [NSString stringWithFormat:@"p_skey=%s; p_uin=o%@; uin=o%@; skey=%s", vpsk, uid, uid, skey];
        else
            cookie = [NSString stringWithFormat:@"uin=o%@; p_uin=o%@; skey=%s", uid, uid, skey];
        NSData *pd = hget([NSString stringWithFormat:@"https://club.vip.qq.com/api/getPrivileges?g_tk=%u", gtk], cookie, ref, NULL);
        if (pd) {
            id root = [NSJSONSerialization JSONObjectWithData:pd options:0 error:NULL];
            long long gv = jnum(root, @"iGrowthValue"), gs = jnum(root, @"iGrowthSpeed"), sr = jnum(root, @"iVipSpeedRate");
            if (jnum(root, @"iOpenVip") || jnum(root, @"iVip")) [d setObject:[NSNumber numberWithInt:1] forKey:@"vipopen"];
            if (jnum(root, @"iOpenSVip") || jnum(root, @"iSVip")) [d setObject:[NSNumber numberWithInt:1] forKey:@"svipopen"];
            putNum(d, @"viplevel", jnum(root, @"iVipLevel"), 1);
            putNum(d, @"vipgrowth", gv, 0);
            putNum(d, @"vipspeed", gs ? gs : sr, 1);
            putStr(d, @"vipexp", jstr(root, @"expireTime"));
        }
        NSString *body = [NSString stringWithFormat:@"{\"iUin\":%@,\"iKeyType\":0,\"iPCLogin\":0,\"sSessionKey\":\"%s\"}", uid, skey];
        NSData *ld = hget([NSString stringWithFormat:@"https://club.vip.qq.com/api/vip/getQQLevelInfo?g_tk=%u&requestBody=%@", gtk, urlenc(body)], cookie, ref, NULL);
        if (ld) {
            id root = [NSJSONSerialization JSONObjectWithData:ld options:0 error:NULL];
            putNum(d, @"qqlevel", jnum(root, @"iQQLevel"), 1);
            putNum(d, @"active", jnum(root, @"iTotalActiveDay"), 0);
            putNum(d, @"nextday", jnum(root, @"iNextLevelDay"), 0);
            if (jnum(root, @"iSVip")) [d setObject:[NSNumber numberWithInt:1] forKey:@"svipopen"];
            if (jnum(root, @"iVip")) [d setObject:[NSNumber numberWithInt:1] forKey:@"vipopen"];
            putNum(d, @"viplevel", jnum(root, @"iVipLevel"), 1);
            putNum(d, @"vipspeed", jnum(root, @"iVipSpeedRate"), 1);
        }
    }
    if (qn <= 0) return;
    /* 空间主页 HTML（必须带 qzone.qq.com 域的 p_skey 与 pt4_token 才是登录态） */
    NSString *qck = [NSString stringWithFormat:@"p_skey=%s; p_uin=o%@; uin=o%@; skey=%s", qpsk, uid, uid, skey];
    if (pt4[0]) qck = [qck stringByAppendingFormat:@"; pt4_token=%s", pt4];
    NSData *hd = hget([NSString stringWithFormat:@"https://user.qzone.qq.com/%@", uid], qck, @"https://user.qzone.qq.com/", NULL);
    if (hd) {
        NSString *hs = [[[NSString alloc] initWithData:hd encoding:NSUTF8StringEncoding] autorelease];
        if (!hs) hs = [[[NSString alloc] initWithData:hd encoding:NSISOLatin1StringEncoding] autorelease];
        if ([hs rangeOfString:@"ownerProfileSummary="].location == NSNotFound && [hs rangeOfString:@"ptlogin"].location != NSNotFound)
            ui_diag(@"qzone login page len=%lu", (unsigned long)[hs length]);
        parseOwnerSummary(hs, d);
        NSString *v;
        if ((v = reFirst(hs, @"flower:\\{[\\s\\S]{0,600}?score:\\+\"([0-9]{1,9})\""))) putNum(d, @"qzpts", [v longLongValue], 0);
        if ((v = reFirst(hs, @"flower:\\{[\\s\\S]{0,600}?gardener:\\+\"([0-9]{1,6})\""))) putNum(d, @"qzlv", [v longLongValue], 0);
        if ((v = reFirst(hs, @"(space_item/orig/[^\"'\\)\\]<>]{0,160}?_top\\.jpg)"))) {
            NSString *cov = [@"https://i.gtimg.cn/qzone/" stringByAppendingString:v];
            [d setObject:cov forKey:@"cover"];
        }
        if ((v = reFirst(hs, @"(?:medal[_-]?count|medalCount)[\"']?\\s*[:=]\\s*\"?([0-9]{1,4})"))) putNum(d, @"medal", [v longLongValue], 0);
        else if ((v = reFirst(hs, @"([0-9]{1,4})\\s*枚勋章"))) putNum(d, @"medal", [v longLongValue], 0);
        NSMutableArray *ph = [NSMutableArray array];
        NSString *cov = [d objectForKey:@"cover"];
        if (cov) [ph addObject:cov];
        NSRegularExpression *pre = [NSRegularExpression regularExpressionWithPattern:@"https?://[A-Za-z0-9./_%?=&;:\\-]+(?:qpic\\.cn|photo\\.store\\.qq\\.com)[A-Za-z0-9./_%?=&;:\\-]*" options:0 error:NULL];
        if (pre && [hs length]) {
            NSArray *ms = [pre matchesInString:hs options:0 range:NSMakeRange(0, [hs length])];
            NSUInteger i;
            for (i = 0; i < [ms count] && [ph count] < 6; i++) {
                NSRange r = [[ms objectAtIndex:i] range];
                NSString *u = [hs substringWithRange:r];
                NSString *lu = [u lowercaseString];
                if ([lu rangeOfString:@"qlogo"].location != NSNotFound) continue;
                if ([lu rangeOfString:@".jpg"].location == NSNotFound && [lu rangeOfString:@".jpeg"].location == NSNotFound && [lu rangeOfString:@".png"].location == NSNotFound && [lu rangeOfString:@"/photo/"].location == NSNotFound) continue;
                if (![ph containsObject:u]) [ph addObject:u];
            }
        }
        if ([ph count]) [d setObject:ph forKey:@"photos"];
    }
}

/* iPad 支持横竖屏；iPhone 保持竖屏 */
@interface RootVC : UIViewController
@end
@implementation RootVC
- (BOOL)shouldAutorotateToInterfaceOrientation:(UIInterfaceOrientation)o
{
    if (UI_USER_INTERFACE_IDIOM() == UIUserInterfaceIdiomPad) return YES;
    return (o == UIInterfaceOrientationPortrait);
}
- (BOOL)shouldAutorotate { return YES; }
- (NSUInteger)supportedInterfaceOrientations
{
    if (UI_USER_INTERFACE_IDIOM() == UIUserInterfaceIdiomPad) return UIInterfaceOrientationMaskAll;
    return UIInterfaceOrientationMaskPortrait;
}
@end

@interface QQApp : UIResponder <UIApplicationDelegate, UIWebViewDelegate, UIImagePickerControllerDelegate, UINavigationControllerDelegate>
{
    UIWindow *_window;
    UIWebView *_web;
    UIImageView *_splash;
    dispatch_queue_t _q;
    BOOL _loginRunning;
    BOOL _loggedIn;
    NSTimeInterval _loginRetryAt;
    NSString *_selfId;
    NSString *_selfName;
    NSString *_loginError;
    NSTimer *_timer;
    UIBackgroundTaskIdentifier _bgTask;
    UIImagePickerController *_picker;
    UIView *_qz;
    UIWebView *_qzWeb;
    UIActivityIndicatorView *_qzSpin;
    UILabel *_qzTitle;
    BOOL _qzLoaded;
    NSString *_qzUrl;
    NSString *_qzName;
    NSString *_pickCb;
    int _pickGroup;
    int _pickMode;
    NSString *_pickId;
}
- (void)startLogin;
- (void)openQzone;
- (void)qzBack;
- (void)qzReload;
- (void)reply:(NSString *)cb json:(NSString *)json;
- (void)saveNotifyPrefs;
@end

@implementation QQApp

- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)opt
{
    (void)opt;
    _q = dispatch_queue_create("qq.engine", NULL);
    _bgTask = UIBackgroundTaskInvalid;
    _pickGroup = 0;
    _pickMode = 0;
    _window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    _web = [[UIWebView alloc] initWithFrame:_window.bounds];
    _web.delegate = self;
    _web.scalesPageToFit = NO;
    _web.opaque = NO;
    _web.backgroundColor = [UIColor whiteColor];
    _web.userInteractionEnabled = YES;
    _web.scrollView.bounces = NO;
    _web.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    UIViewController *vc = [[[RootVC alloc] init] autorelease];
    vc.view = _web;
    _window.rootViewController = vc;
    [_window makeKeyAndVisible];
    [[UIApplication sharedApplication] setStatusBarHidden:YES];
    _splash = [[UIImageView alloc] initWithFrame:_window.bounds];
    _splash.backgroundColor = [UIColor whiteColor];
    _splash.contentMode = UIViewContentModeScaleAspectFit;
    _splash.clipsToBounds = YES;
    NSString *spath = [[NSBundle mainBundle] pathForResource:@"start" ofType:@"png"];
    UIImage *simg = spath ? [UIImage imageWithContentsOfFile:spath] : [UIImage imageNamed:@"start.png"];
    _splash.image = simg;
    _splash.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [_window addSubview:_splash];
    [_window bringSubviewToFront:_splash];
    [self performSelector:@selector(hideSplash) withObject:nil afterDelay:1.6];

    NSString *root = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
    snprintf(gCrashPath, sizeof gCrashPath, "%s/qq-crash.log", [root UTF8String]);
    snprintf(gUiLogPath, sizeof gUiLogPath, "%s/qq-ui.log", [root UTF8String]);
    snprintf(gNotifyPrefsPath, sizeof gNotifyPrefsPath, "%s/qq-notify-prefs.plist", [root UTF8String]);
    protect_tree([root UTF8String]);
    gNotifyOn = 1;
    gNotifyOff = [[NSMutableSet alloc] init];
    gNotifySeenMsg = [[NSMutableSet alloc] init];
    gEngineSeenMsg = [[NSMutableSet alloc] init];
    NSDictionary *np = [NSDictionary dictionaryWithContentsOfFile:[NSString stringWithUTF8String:gNotifyPrefsPath]];
    if (np) {
        gNotifyOn = [[np objectForKey:@"on"] intValue] ? 1 : 0;
        NSString *off = [np objectForKey:@"off"];
        if ([off isKindOfClass:[NSString class]] && [off length]) {
            NSArray *parts = [off componentsSeparatedByString:@","];
            for (NSString *x in parts) if ([x length]) [gNotifyOff addObject:x];
        }
    }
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
    [_web loadRequest:[NSURLRequest requestWithURL:[NSURL fileURLWithPath:page] cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:30]];

    _timer = [NSTimer scheduledTimerWithTimeInterval:3.0 target:self selector:@selector(onTick:) userInfo:nil repeats:YES];
    return YES;
}

- (void)hideSplash
{
    if (!_splash) return;
    UIImageView *sp = _splash;
    _splash = nil;
    [UIView animateWithDuration:0.25 animations:^{
        sp.alpha = 0.0;
    } completion:^(BOOL finished) {
        [sp removeFromSuperview];
        [sp release];
    }];
}

- (void)dealloc
{
    [_timer invalidate]; [_selfId release]; [_selfName release]; [_loginError release];
    [_picker release]; [_pickCb release]; [_pickId release];
    if (_bgTask != UIBackgroundTaskInvalid) {
        [[UIApplication sharedApplication] endBackgroundTask:_bgTask];
        _bgTask = UIBackgroundTaskInvalid;
    }
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [_splash release];
    [_web release]; [_qz release]; [_window release];
    [super dealloc];
}

- (void)onTick:(NSTimer *)t
{
    (void)t;
    /* 和参考包一样：退后台不跑网络，让系统挂起，避免收到踢下线把票据作废 */
    if ([UIApplication sharedApplication].applicationState != UIApplicationStateActive) return;
    if (!_loggedIn) {
        if (!_loginRunning && [[NSDate date] timeIntervalSince1970] >= _loginRetryAt) [self startLogin];
        return;
    }
    dispatch_async(_q, ^{
        @autoreleasepool {
            qq_config cfg = {1};
            if (qq_tick_due()) qq_tick();
            if (qq_avatar_tick_due()) qq_avatar_tick();
        }
    });
}

/* 切后台后不退出：申请后台任务让引擎线程继续跑，心跳和收消息不中断 */
- (void)applicationDidEnterBackground:(UIApplication *)application
{
    ui_diag(@"enter background");
    if (_bgTask != UIBackgroundTaskInvalid) return;
    _bgTask = [application beginBackgroundTaskWithExpirationHandler:^{
        ui_diag(@"background task expired");
        if (_bgTask != UIBackgroundTaskInvalid) {
            [application endBackgroundTask:_bgTask];
            _bgTask = UIBackgroundTaskInvalid;
        }
    }];
}

- (void)applicationWillEnterForeground:(UIApplication *)application
{
    ui_diag(@"enter foreground");
    _loginRetryAt = 0;
    if (_bgTask != UIBackgroundTaskInvalid) {
        [application endBackgroundTask:_bgTask];
        _bgTask = UIBackgroundTaskInvalid;
    }
}

- (void)applicationDidBecomeActive:(UIApplication *)application
{
    (void)application;
    NSString *root = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
    if (root) protect_tree([root UTF8String]);
    _loginRetryAt = 0;
    if (!_loggedIn) [self startLogin];
    [UIApplication sharedApplication].applicationIconBadgeNumber = 0;
}

- (void)touchesBegan:(NSSet *)touches withEvent:(UIEvent *)event {}

/* ---------- JS 桥 ---------- */
- (BOOL)webView:(UIWebView *)web shouldStartLoadWithRequest:(NSURLRequest *)req navigationType:(UIWebViewNavigationType)nt
{
    (void)nt;
    NSURL *u = [req URL];
    if (web == _qzWeb) {
        NSString *sc = [[u scheme] lowercaseString];
        return ([sc isEqualToString:@"http"] || [sc isEqualToString:@"https"] || [sc isEqualToString:@"about"]);
    }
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
    if ([cmd isEqualToString:@"deviceinfo"]) {
        UIDevice *ud = [UIDevice currentDevice];
        if (![ud isBatteryMonitoringEnabled]) [ud setBatteryMonitoringEnabled:YES];
        float bl = [ud batteryLevel];
        int bat = (bl < 0) ? -1 : (int)(bl * 100.0f + 0.5f);
        NSString *bst = @"未知";
        switch ([ud batteryState]) {
            case UIDeviceBatteryStateCharging: bst = @"充电中"; break;
            case UIDeviceBatteryStateFull: bst = @"已充满"; break;
            case UIDeviceBatteryStateUnplugged: bst = @"未充电"; break;
            default: break;
        }
        char mach[64] = "";
        size_t msz = sizeof mach;
        sysctlbyname("hw.machine", mach, &msz, NULL, 0);
        NSString *machine = [NSString stringWithUTF8String:mach];
        if (!machine) machine = @"";
        CGRect sb = [UIScreen mainScreen].bounds;
        CGFloat sc = [UIScreen mainScreen].scale;
        if (sc < 1) sc = 1;
        int pw = (int)(sb.size.width * sc + 0.5f), ph = (int)(sb.size.height * sc + 0.5f);
        NSDictionary *fs = [[NSFileManager defaultManager] attributesOfFileSystemForPath:NSHomeDirectory() error:NULL];
        unsigned long long ffree = fs ? [[fs objectForKey:NSFileSystemFreeSize] unsignedLongLongValue] : 0;
        unsigned long long ftotal = fs ? [[fs objectForKey:NSFileSystemSize] unsignedLongLongValue] : 0;
        unsigned long long cache = treeSize([NSHomeDirectory() stringByAppendingPathComponent:@"Library/Caches"]) + treeSize(NSTemporaryDirectory());
        NSString *screen = [NSString stringWithFormat:@"%d×%d 点 @%.0fx（像素 %d×%d）", (int)sb.size.width, (int)sb.size.height, sc, pw, ph];
        NSString *storage = ftotal ? [NSString stringWithFormat:@"可用 %@ / 共 %@", fmtSize(ffree), fmtSize(ftotal)] : fmtSize(ffree);
        NSString *battery = (bat < 0) ? @"未知" : [NSString stringWithFormat:@"%d%%（%@）", bat, bst];
        NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
            deviceModelName(machine), @"model",
            ([ud.name length] ? ud.name : @"未知"), @"name",
            [NSString stringWithFormat:@"%@ %@", ud.systemName, ud.systemVersion], @"system",
            screen, @"screen",
            cpuArchName(), @"arch",
            fmtSize(cache), @"cache",
            storage, @"storage",
            battery, @"battery", nil];
        [self reply:cb json:J(d)];
        return;
    }
    if ([cmd isEqualToString:@"openurl"]) {
        NSString *url = [p objectForKey:@"url"];
        NSString *title = [p objectForKey:@"title"];
        NSString *lo = [url lowercaseString];
        if (![lo hasPrefix:@"http://"] && ![lo hasPrefix:@"https://"]) {
            [self reply:cb json:@"{\"ok\":0,\"err\":\"链接无效\"}"];
            return;
        }
        [self openPage:url title:([title length] ? title : @"网页")];
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    if ([cmd isEqualToString:@"profile"] || [cmd isEqualToString:@"qzone"]) {
        BOOL isProfile = [cmd isEqualToString:@"profile"];
        NSString *uid = [[p objectForKey:@"id"] copy];
        NSString *selfId = [_selfId retain];
        NSString *selfName = [_selfName retain];
        if (![uid length]) { [uid release]; uid = [selfId copy]; }
        if (![uid length]) {
            [uid release]; [selfId release]; [selfName release];
            [self reply:cb json:@"{\"ok\":0,\"err\":\"未登录\"}"];
            return;
        }
        BOOL selfFlag = (selfId && [uid isEqualToString:selfId]);
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                NSMutableDictionary *d = [NSMutableDictionary dictionary];
                [d setObject:[NSNumber numberWithInt:1] forKey:@"ok"];
                [d setObject:uid forKey:@"id"];
                if (selfFlag && selfName) [d setObject:selfName forKey:@"name"];
                if (isProfile) {
                    qq_config cfg = {1};
                    qq_profile *pf = (qq_profile *)malloc(sizeof(qq_profile));
                    if (pf) {
                        memset(pf, 0, sizeof *pf);
                        enum qq_result e = qq_search_user(&cfg, [uid UTF8String], pf);
                        if (e == QQ_OK) {
                            putStr(d, @"name", S(pf->name, sizeof pf->name));
                            putStr(d, @"city", S(pf->city, sizeof pf->city));
                            putStr(d, @"sign", S(pf->sign, sizeof pf->sign));
                            if (pf->sex) [d setObject:[NSNumber numberWithInt:pf->sex] forKey:@"sex"];
                            if (pf->age > 0) [d setObject:[NSNumber numberWithInt:pf->age] forKey:@"age"];
                        }
                        free(pf);
                    }
                }
                fetchQzoneData(uid, selfFlag, d);
                if (isProfile) {
                    if (![[d objectForKey:@"name"] length]) { NSString *xl = [d objectForKey:@"xlname"]; if ([xl length]) [d setObject:xl forKey:@"name"]; }
                    if (![[d objectForKey:@"sign"] length]) { NSString *qd = [d objectForKey:@"qzdesc"]; if ([qd length]) [d setObject:qd forKey:@"sign"]; }
                    if (![d objectForKey:@"sex"]) { id xs = [d objectForKey:@"xsex"]; if (xs) [d setObject:xs forKey:@"sex"]; }
                    if (![d objectForKey:@"age"]) { id xa = [d objectForKey:@"xage"]; if (xa) [d setObject:xa forKey:@"age"]; }
                } else {
                    if (![[d objectForKey:@"name"] length]) { NSString *xl = [d objectForKey:@"xlname"]; if ([xl length]) [d setObject:xl forKey:@"name"]; }
                }
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)];
                    [uid release]; [selfId release]; [selfName release]; [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"openqzone"]) {
        [self openQzone];
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    if ([cmd isEqualToString:@"openmusic"]) {
        [self openMusic];
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    if ([cmd isEqualToString:@"saveimage"]) {
        NSString *url = [p objectForKey:@"url"];
        if (![url length]) { [self reply:cb json:@"{\"ok\":0}"]; return; }
        dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
            @autoreleasepool {
                NSData *data = [NSData dataWithContentsOfURL:[NSURL URLWithString:url]];
                UIImage *img = data ? [UIImage imageWithData:data] : nil;
                if (img) { [img retain]; dispatch_async(dispatch_get_main_queue(), ^{
                    UIImageWriteToSavedPhotosAlbum(img, nil, NULL, NULL);
                    [self reply:cb json:@"{\"ok\":1}"];
                    [img release];
                }); }
                else dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:@"{\"ok\":0}"]; });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"clearcache"]) {
        [[NSURLCache sharedURLCache] removeAllCachedResponses];
        NSFileManager *fm = [NSFileManager defaultManager];
        NSString *home = NSHomeDirectory();
        NSString *cacheDir = [home stringByAppendingPathComponent:@"Library/Caches"];
        NSArray *items = [fm contentsOfDirectoryAtPath:cacheDir error:NULL];
        for (NSString *name in items) rm_tree([[cacheDir stringByAppendingPathComponent:name] UTF8String]);
        NSString *doc = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
        char av[1024];
        snprintf(av, sizeof av, "%s/%s", [doc UTF8String], QQ_AVATAR_DIR + 3);
        for (char *x = av; *x; x++) if (*x == '\\') *x = '/';
        rm_tree(av);
        NSDirectoryEnumerator *en = [fm enumeratorAtPath:doc];
        NSMutableArray *avs = [NSMutableArray array];
        NSString *rel;
        while ((rel = [en nextObject])) {
            if ([[rel lastPathComponent] caseInsensitiveCompare:@"AVATAR"] == NSOrderedSame) {
                NSString *full = [doc stringByAppendingPathComponent:rel];
                if ([[[fm attributesOfItemAtPath:full error:NULL] objectForKey:NSFileType] isEqualToString:NSFileTypeDirectory])
                    [avs addObject:full];
            }
        }
        for (NSString *full in avs) rm_tree([full UTF8String]);
        [self reply:cb json:@"{\"ok\":1}"];
        return;
    }
    if ([cmd isEqualToString:@"notifyprefs"]) {
        NSString *on = [p objectForKey:@"on"];
        gNotifyOn = on ? ([on intValue] ? 1 : 0) : 1;
        [gNotifyOff removeAllObjects];
        NSString *off = [p objectForKey:@"off"];
        if ([off length]) {
            NSArray *parts = [off componentsSeparatedByString:@","];
            for (NSString *x in parts) if ([x length]) [gNotifyOff addObject:x];
        }
        [self saveNotifyPrefs];
        return;
    }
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
    if ([cmd isEqualToString:@"qzalbums"]) {
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                NSMutableDictionary *d = [NSMutableDictionary dictionary];
                char skey[300] = "", qpsk[300] = "", pt4[300] = "";
                qq_web_skey(skey, sizeof skey);
                int qn = qq_web_pskey("qzone", qpsk, sizeof qpsk, pt4, sizeof pt4);
                NSString *uid = _selfId;
                if (qn <= 0 || ![uid length]) {
                    [d setObject:[NSNumber numberWithInt:0] forKey:@"ok"];
                    [d setObject:@"空间登录态不可用，请重新扫码登录" forKey:@"err"];
                } else {
                    unsigned gtk = gtkOf(qpsk);
                    NSString *qck = [NSString stringWithFormat:@"p_skey=%s; p_uin=o%@; uin=o%@; skey=%s", qpsk, uid, uid, skey];
                    if (pt4[0]) qck = [qck stringByAppendingFormat:@"; pt4_token=%s", pt4];
                    NSString *ref = @"https://user.qzone.qq.com/";
                    /* 相册列表：mobile 版接口，返回 JSON */
                    NSString *alu = [NSString stringWithFormat:
                        @"https://mobile.qzone.qq.com/list?qzonetoken=&g_tk=%u&format=json&res_type=2&res_uin=%@&action=0&count=50", gtk, uid];
                    long ast = 0;
                    NSData *ad = hget(alu, qck, ref, &ast);
                    NSMutableArray *albums = [NSMutableArray array];
                    id root = ad ? [NSJSONSerialization JSONObjectWithData:ad options:0 error:NULL] : nil;
                    id data = [root isKindOfClass:[NSDictionary class]] ? [root objectForKey:@"data"] : nil;
                    id vlist = [data isKindOfClass:[NSDictionary class]] ? [data objectForKey:@"album"] : nil;
                    /* 回退1：h5 相册列表接口 */
                    if (![vlist isKindOfClass:[NSArray class]]) {
                        NSString *alu2 = [NSString stringWithFormat:
                            @"https://h5.qzone.qq.com/proxy/domain/photo.qzone.qq.com/fcgi-bin/fcg_list_album_v3?g_tk=%u&hostUin=%@&uin=%@&inCharset=utf-8&outCharset=utf-8&format=jsonp&notice=0&filter=1&handset=4&pageNumModeSort=40&pageNumModeClass=15&needUserInfo=1&idcNum=0&callbackFun=", gtk, uid, uid];
                        NSData *ad2 = hget(alu2, qck, ref, &ast);
                        if (ad2) {
                            NSString *txt = [[[NSString alloc] initWithData:ad2 encoding:NSUTF8StringEncoding] autorelease];
                            if (txt) {
                                /* 去掉 jsonp 包裹与 _Callback( ... ); */
                                NSRange ob = [txt rangeOfString:@"{"];
                                NSRange cb = [txt rangeOfString:@"}" options:NSBackwardsSearch];
                                if (ob.location != NSNotFound && cb.location != NSNotFound && cb.location > ob.location) {
                                    NSString *js = [txt substringWithRange:NSMakeRange(ob.location, cb.location - ob.location + 1)];
                                    ad = [js dataUsingEncoding:NSUTF8StringEncoding];
                                    root = [NSJSONSerialization JSONObjectWithData:ad options:0 error:NULL];
                                    data = [root isKindOfClass:[NSDictionary class]] ? [root objectForKey:@"data"] : nil;
                                    vlist = [data isKindOfClass:[NSDictionary class]] ? [data objectForKey:@"albumListModeSort"] : nil;
                                    if (![vlist isKindOfClass:[NSArray class]])
                                        vlist = [data isKindOfClass:[NSDictionary class]] ? [data objectForKey:@"albumListModeClass"] : nil;
                                }
                            }
                        }
                    }
                    if ([vlist isKindOfClass:[NSArray class]]) {
                        NSUInteger i;
                        for (i = 0; i < [vlist count] && i < 50; i++) {
                            id al = [vlist objectAtIndex:i];
                            if (![al isKindOfClass:[NSDictionary class]]) continue;
                            id aid = [al objectForKey:@"albumid"];
                            if (![aid isKindOfClass:[NSString class]]) aid = [al objectForKey:@"id"];
                            id nm = [al objectForKey:@"name"];
                            id num = [al objectForKey:@"picnum"];
                            if (![num isKindOfClass:[NSNumber class]]) num = [al objectForKey:@"picNum"];
                            id cov = [al objectForKey:@"coverurl"];
                            if (![cov isKindOfClass:[NSString class]]) cov = [al objectForKey:@"url"];
                            if (![aid isKindOfClass:[NSString class]]) continue;
                            [albums addObject:[NSDictionary dictionaryWithObjectsAndKeys:
                                aid, @"id",
                                ([nm isKindOfClass:[NSString class]] ? nm : @"相册"), @"name",
                                ([num isKindOfClass:[NSNumber class]] ? num : [NSNumber numberWithInt:0]), @"num",
                                ([cov isKindOfClass:[NSString class]] ? cov : @""), @"cover", nil]];
                        }
                    }
                    if (![albums count]) {
                        [d setObject:[NSNumber numberWithInt:0] forKey:@"ok"];
                        NSString *frag = @"";
                        if (ad) {
                            NSString *txt = [[[NSString alloc] initWithData:ad encoding:NSUTF8StringEncoding] autorelease];
                            if (txt) frag = [txt substringToIndex:([txt length] > 240 ? 240 : [txt length])];
                        }
                        [d setObject:[NSString stringWithFormat:@"未取到相册 http=%ld %@", ast, frag] forKey:@"err"];
                    } else {
                        /* 逐相册取照片（最多前5个相册、每册50张，控制请求量） */
                        NSUInteger i;
                        for (i = 0; i < [albums count] && i < 5; i++) {
                            NSMutableDictionary *al = [[albums objectAtIndex:i] mutableCopy];
                            NSString *aid = [al objectForKey:@"id"];
                            NSString *pu = [NSString stringWithFormat:
                                @"https://mobile.qzone.qq.com/photo_list?g_tk=%u&format=json&hostuin=%@&topicId=%@_100&count=50&start=0", gtk, uid, aid];
                            NSData *pd = hget(pu, qck, ref, NULL);
                            NSMutableArray *pics = [NSMutableArray array];
                            id pr = pd ? [NSJSONSerialization JSONObjectWithData:pd options:0 error:NULL] : nil;
                            id pdata = [pr isKindOfClass:[NSDictionary class]] ? [pr objectForKey:@"data"] : nil;
                            id plist = [pdata isKindOfClass:[NSDictionary class]] ? [pdata objectForKey:@"photolist"] : nil;
                            NSString *pfrag = @"";
                            if (![plist isKindOfClass:[NSArray class]]) {
                                NSString *pu2 = [NSString stringWithFormat:
                                    @"https://h5.qzone.qq.com/proxy/domain/photo.qzone.qq.com/fcgi-bin/cgi_list_photo?g_tk=%u&mode=0&idcNum=4&hostUin=%@&topicId=%@&noTopic=0&uin=%@&pageStart=0&pageNum=50&skipCmtCount=0&singleurl=1&batchId=&notice=0&appid=4&inCharset=utf-8&outCharset=utf-8&source=qzone&plat=qzone&outstyle=json&format=jsonp&json_esc=1&callbackFun=", gtk, uid, aid, uid];
                                NSData *pd2 = hget(pu2, qck, ref, NULL);
                                if (pd2) {
                                    NSString *txt = [[[NSString alloc] initWithData:pd2 encoding:NSUTF8StringEncoding] autorelease];
                                    if (txt) {
                                        pfrag = [txt substringToIndex:([txt length] > 160 ? 160 : [txt length])];
                                        NSRange ob = [txt rangeOfString:@"{"];
                                        NSRange cb = [txt rangeOfString:@"}" options:NSBackwardsSearch];
                                        if (ob.location != NSNotFound && cb.location != NSNotFound && cb.location > ob.location) {
                                            NSString *js = [txt substringWithRange:NSMakeRange(ob.location, cb.location - ob.location + 1)];
                                            NSData *jd = [js dataUsingEncoding:NSUTF8StringEncoding];
                                            pr = [NSJSONSerialization JSONObjectWithData:jd options:0 error:NULL];
                                            pdata = [pr isKindOfClass:[NSDictionary class]] ? [pr objectForKey:@"data"] : nil;
                                            plist = [pdata isKindOfClass:[NSDictionary class]] ? [pdata objectForKey:@"photoList"] : nil;
                                        }
                                    }
                                }
                            }
                            if ([plist isKindOfClass:[NSArray class]]) {
                                NSUInteger j;
                                for (j = 0; j < [plist count] && j < 50; j++) {
                                    id ph = [plist objectAtIndex:j];
                                    if (![ph isKindOfClass:[NSDictionary class]]) continue;
                                    id pic = [ph objectForKey:@"picinfo"];
                                    if (![pic isKindOfClass:[NSDictionary class]]) pic = ph;
                                    NSString *u = nil;
                                    NSArray *keys = [NSArray arrayWithObjects:@"url", @"preurl", @"raw", @"origin_url", nil];
                                    NSUInteger k;
                                    for (k = 0; k < [keys count]; k++) {
                                        id v = [pic objectForKey:[keys objectAtIndex:k]];
                                        if ([v isKindOfClass:[NSString class]] && [v length]) { u = v; break; }
                                    }
                                    if (!u) {
                                        id pu3 = [ph objectForKey:@"url"];
                                        if ([pu3 isKindOfClass:[NSString class]] && [pu3 length]) u = pu3;
                                    }
                                    if (!u) {
                                        id p1 = [pic objectForKey:@"1"];
                                        if (![p1 isKindOfClass:[NSDictionary class]]) p1 = [ph objectForKey:@"photourl"];
                                        if ([p1 isKindOfClass:[NSDictionary class]]) {
                                            NSArray *szs = [NSArray arrayWithObjects:@"0", @"1", @"2", @"11", @"400", @"800", nil];
                                            NSUInteger z;
                                            for (z = 0; z < [szs count]; z++) {
                                                id sz = [p1 objectForKey:[szs objectAtIndex:z]];
                                                if ([sz isKindOfClass:[NSDictionary class]]) {
                                                    id v = [sz objectForKey:@"url"];
                                                    if ([v isKindOfClass:[NSString class]] && [v length]) { u = v; break; }
                                                }
                                            }
                                        }
                                    }
                                    if (u) [pics addObject:u];
                                }
                            }
                            [al setObject:pics forKey:@"pics"];
                            if (![pics count] && [pfrag length]) [al setObject:pfrag forKey:@"diag"];
                            [albums replaceObjectAtIndex:i withObject:al];
                            [al release];
                        }
                        if ([albums count] > 5) [albums removeObjectsInRange:NSMakeRange(5, [albums count] - 5)];
                        [d setObject:[NSNumber numberWithInt:1] forKey:@"ok"];
                        [d setObject:albums forKey:@"albums"];
                    }
                }
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)];
                    [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"favlist"]) {
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                qq_fav_list *fl = (qq_fav_list *)malloc(sizeof(qq_fav_list));
                NSMutableDictionary *d = [NSMutableDictionary dictionary];
                enum qq_result e = QQ_NETWORK;
                if (fl) e = qq_fav_fetch(&cfg, fl);
                [d setObject:[NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)] forKey:@"ok"];
                if (e == QQ_OK) {
                    NSMutableArray *items = [NSMutableArray array];
                    unsigned i;
                    for (i = 0; i < fl->count; i++) {
                        NSString *n = [NSString stringWithUTF8String:fl->items[i].name];
                        NSString *u = [NSString stringWithUTF8String:fl->items[i].url];
                        if (!n || !u) continue;
                        [items addObject:[NSDictionary dictionaryWithObjectsAndKeys:
                            n, @"id", u, @"u", u, @"t", nil]];
                    }
                    [d setObject:items forKey:@"items"];
                    ui_diag(@"favcloud count=%u", fl->count);
                } else {
                    [d setObject:S(qq_last_error, sizeof qq_last_error) forKey:@"err"];
                }
                if (fl) free(fl);
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)];
                    [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"favsend"]) {
        int group = [[p objectForKey:@"group"] intValue];
        NSString *pid = [[p objectForKey:@"id"] copy];
        NSString *url = [[p objectForKey:@"url"] copy];
        if (!url || ![url hasPrefix:@"https://p.qpic.cn/"] || ![pid length]) {
            [pid release]; [url release];
            [self reply:cb json:@"{\"ok\":0,\"err\":\"表情地址不可用\"}"];
            return;
        }
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                NSData *data = [[NSData alloc] initWithContentsOfURL:[NSURL URLWithString:url]];
                UIImage *im = data ? [UIImage imageWithData:data] : nil;
                if (!data || ![data length] || (unsigned long)[data length] > 6 * 1024 * 1024 || !im) {
                    [data release]; [url release]; [pid release];
                    dispatch_async(dispatch_get_main_queue(), ^{
                        [self reply:cb json:@"{\"ok\":0,\"err\":\"表情下载失败\"}"];
                        [cb release];
                    });
                    return;
                }
                CGImageRef cg = im.CGImage;
                unsigned w = cg ? (unsigned)CGImageGetWidth(cg) : (unsigned)im.size.width;
                unsigned h = cg ? (unsigned)CGImageGetHeight(cg) : (unsigned)im.size.height;
                if (w < 1 || h < 1) { w = 200; h = 200; }
                qq_config cfg = {1};
                ui_diag(@"favsend cloud group=%d bytes=%lu", group, (unsigned long)[data length]);
                enum qq_result e = qq_image_send(&cfg, group, [pid UTF8String], (const uint8_t *)[data bytes], (unsigned)[data length], w, h, 1000);
                NSString *msg = (e == QQ_OK) ? @"" : S(qq_last_error, sizeof qq_last_error);
                NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                    [NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)], @"ok",
                    (msg ? msg : @""), @"err",
                    (e == QQ_OK ? url : @""), @"data", nil];
                [data release];
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)];
                    [url release]; [pid release]; [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"sendimageurl"]) {
        int group = [[p objectForKey:@"group"] intValue] ? 1 : 0;
        NSString *pid = [p objectForKey:@"id"];
        NSString *url = [p objectForKey:@"url"];
        if (![pid length] || ![url length] || [url length] > 600) {
            [self reply:cb json:@"{\"ok\":0,\"err\":\"参数无效\"}"];
            return;
        }
        NSString *lo = [url lowercaseString];
        if (![lo hasPrefix:@"http://"] && ![lo hasPrefix:@"https://"]) {
            [self reply:cb json:@"{\"ok\":0,\"err\":\"图片地址不可用\"}"];
            return;
        }
        [cb retain]; [pid retain]; [url retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                NSData *data = [[NSData alloc] initWithContentsOfURL:[NSURL URLWithString:url]];
                UIImage *im = data ? [UIImage imageWithData:data] : nil;
                NSDictionary *d;
                if (!data || ![data length] || (unsigned long)[data length] > 6 * 1024 * 1024 || !im) {
                    d = [NSDictionary dictionaryWithObjectsAndKeys:
                        [NSNumber numberWithInt:0], @"ok", @"图片下载失败", @"err", nil];
                } else {
                    CGImageRef cg = im.CGImage;
                    unsigned w = cg ? (unsigned)CGImageGetWidth(cg) : (unsigned)im.size.width;
                    unsigned h = cg ? (unsigned)CGImageGetHeight(cg) : (unsigned)im.size.height;
                    if (w < 1 || h < 1) { w = 100; h = 100; }
                    qq_config cfg = {1};
                    enum qq_result e = qq_image_send(&cfg, group, [pid UTF8String], (const uint8_t *)[data bytes], (unsigned)[data length], w, h, 1000);
                    NSString *msg = (e == QQ_OK) ? @"" : S(qq_last_error, sizeof qq_last_error);
                    d = [NSDictionary dictionaryWithObjectsAndKeys:
                        [NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)], @"ok",
                        (msg ? msg : @""), @"err", nil];
                    ui_diag(@"forward image group=%d id=%@ e=%d", group, pid, (int)e);
                }
                [data release];
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)];
                    [pid release]; [url release]; [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"searchuser"]) {
        NSString *uid = [[p objectForKey:@"id"] copy];
        if (![uid length]) { [uid release]; [self reply:cb json:@"{\"ok\":0,\"err\":\"请输入QQ号\"}"]; return; }
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                qq_profile *pf = (qq_profile *)malloc(sizeof(qq_profile));
                NSMutableDictionary *d = [NSMutableDictionary dictionary];
                enum qq_result e = QQ_NETWORK;
                if (pf) e = qq_search_user(&cfg, [uid UTF8String], pf);
                [d setObject:[NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)] forKey:@"ok"];
                if (e == QQ_OK && pf) {
                    NSString *sid=[NSString stringWithUTF8String:pf->id];
                    NSString *sname=[NSString stringWithUTF8String:pf->name];
                    NSString *ssign=[NSString stringWithUTF8String:pf->sign];
                    NSString *scity=[NSString stringWithUTF8String:pf->city];
                    [d setObject:(sid?sid:@"") forKey:@"id"];
                    [d setObject:(sname?sname:@"") forKey:@"name"];
                    [d setObject:(ssign?ssign:@"") forKey:@"sign"];
                    [d setObject:(scity?scity:@"") forKey:@"city"];
                    [d setObject:[NSNumber numberWithInt:pf->sex] forKey:@"sex"];
                    [d setObject:[NSNumber numberWithInt:pf->age] forKey:@"age"];
                } else {
                    NSString *msg = [NSString stringWithUTF8String:qq_last_error];
                    [d setObject:(msg ? msg : @"搜索失败") forKey:@"err"];
                }
                if (pf) free(pf);
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)]; [uid release]; [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"searchgroup"]) {
        NSString *kw = [[p objectForKey:@"kw"] copy];
        if (![kw length]) { [kw release]; [self reply:cb json:@"{\"ok\":0,\"err\":\"请输入群号\"}"]; return; }
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                qq_group_search_list *gl = (qq_group_search_list *)malloc(sizeof(qq_group_search_list));
                NSMutableDictionary *d = [NSMutableDictionary dictionary];
                enum qq_result e = QQ_NETWORK;
                if (gl) e = qq_search_group(&cfg, [kw UTF8String], gl);
                [d setObject:[NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)] forKey:@"ok"];
                if (e == QQ_OK && gl) {
                    NSMutableArray *items = [NSMutableArray array];
                    unsigned i;
                    for (i = 0; i < gl->count; i++) {
                        [items addObject:[NSDictionary dictionaryWithObjectsAndKeys:
                            [NSString stringWithUTF8String:gl->items[i].id], @"id",
                            [NSString stringWithUTF8String:gl->items[i].name], @"name",
                            [NSString stringWithUTF8String:gl->items[i].memo], @"memo", nil]];
                    }
                    [d setObject:items forKey:@"items"];
                } else {
                    NSString *msg = [NSString stringWithUTF8String:qq_last_error];
                    [d setObject:(msg ? msg : @"搜索失败") forKey:@"err"];
                }
                if (gl) free(gl);
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)]; [kw release]; [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"joingroup"]) {
        NSString *gid = [[p objectForKey:@"id"] copy];
        NSString *gmsg = [[p objectForKey:@"msg"] copy];
        if (![gid length]) {
            [gid release]; [gmsg release];
            [self reply:cb json:@"{\"ok\":0,\"err\":\"请输入群号\"}"];
            return;
        }
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                enum qq_result e = qq_join_group(&cfg, [gid UTF8String], gmsg ? [gmsg UTF8String] : "");
                NSString *msg = (e == QQ_OK) ? @"加群申请已发送" : [NSString stringWithUTF8String:qq_last_error];
                if (![msg length]) msg = @"加群申请失败";
                NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                    [NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)], @"ok",
                    msg, @"err", nil];
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)]; [gid release]; [gmsg release]; [cb release];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"addfriend"]) {
        NSString *uid = [[p objectForKey:@"id"] copy];
        NSString *comment = [[p objectForKey:@"msg"] copy];
        if (![uid length]) {
            [uid release]; [comment release];
            [self reply:cb json:@"{\"ok\":0,\"err\":\"请输入QQ号\"}"];
            return;
        }
        [cb retain];
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                int setting = 0;
                enum qq_result e = qq_add_friend(&cfg, [uid UTF8String], comment ? [comment UTF8String] : "", &setting);
                NSString *msg = (e == QQ_OK) ? @"" : S(qq_last_error, sizeof qq_last_error);
                ui_diag(@"addfriend target=%@ e=%d %@", uid, (int)e, msg);
                NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                    [NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)], @"ok",
                    (msg ? msg : @""), @"err",
                    [NSNumber numberWithInt:(int)e], @"code", nil];
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self reply:cb json:J(d)];
                    [uid release]; [comment release]; [cb release];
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
                                [NSNumber numberWithInt:group], @"group",
                                [NSNumber numberWithInt:(int)x->category], @"cat", nil];
                            [a addObject:o];
                        }
                        NSMutableArray *cats = [NSMutableArray array];
                        unsigned ci;
                        for (ci = 0; ci < people->category_count; ci++) {
                            qq_category *ct = &people->categories[ci];
                            [cats addObject:[NSDictionary dictionaryWithObjectsAndKeys:
                                S(ct->name, sizeof ct->name), @"name",
                                [NSNumber numberWithInt:(int)ct->id], @"id", nil]];
                        }
                        [d setObject:cats forKey:@"cats"];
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
                            [NSNumber numberWithUnsignedInt:x->time], @"time",
                            [NSNumber numberWithUnsignedInt:x->sequence], @"seq",
                            [NSNumber numberWithUnsignedLongLong:x->uid], @"uid", nil];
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
    if ([cmd isEqualToString:@"pickimage"]) {
        _pickMode = 0;
        _pickGroup = [[p objectForKey:@"group"] intValue] ? 1 : 0;
        [_pickId release]; _pickId = [[p objectForKey:@"id"] copy];
        [_pickCb release]; _pickCb = [cb copy];
        if (_picker) { [self reply:cb json:@"{\"ok\":0,\"err\":\"正在选择图片\"}"]; return; }
        _picker = [[UIImagePickerController alloc] init];
        _picker.delegate = self;
        _picker.sourceType = UIImagePickerControllerSourceTypePhotoLibrary;
        _picker.allowsEditing = NO;
        [_window.rootViewController presentViewController:_picker animated:YES completion:nil];
        return;
    }
    if ([cmd isEqualToString:@"send"]) {
        int group = [[p objectForKey:@"group"] intValue];
        NSString *pid = [p objectForKey:@"id"];
        NSString *text = [p objectForKey:@"text"];
        if (!text) text = @"";
        NSString *atName = [p objectForKey:@"atname"];
        unsigned long long atUin = [[p objectForKey:@"at"] longLongValue];
        if (![atName isKindOfClass:[NSString class]]) atName = nil;
        if (!group || !atUin || ![atName length]) { atUin = 0; atName = nil; }
        if (atUin) {
            NSString *pfx = [NSString stringWithFormat:@"@%@", atName];
            if ([text hasPrefix:pfx]) text = [text substringFromIndex:[pfx length]];
        }
        ui_diag(@"send enter group=%d id=%@ at=%llu", group, pid, atUin);
        dispatch_async(_q, ^{
            @autoreleasepool {
                qq_config cfg = {1};
                ui_diag(@"send engine call");
                enum qq_result e;
                if (atUin) e = qq_send_at(&cfg, group, [pid UTF8String], [text UTF8String], (uint64_t)atUin, [atName UTF8String]);
                else e = qq_send(&cfg, group, [pid UTF8String], [text UTF8String]);
                ui_diag(@"send engine ret=%d", (int)e);
                NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                    [NSNumber numberWithBool:(e == QQ_OK)], @"ok",
                    [NSNumber numberWithInt:(int)e], @"code",
                    [NSNumber numberWithUnsignedInt:qq_last_sequence()], @"seq",
                    (e == QQ_OK ? @"" : S(qq_last_error, sizeof qq_last_error)), @"err", nil];
                dispatch_async(dispatch_get_main_queue(), ^{ [self reply:cb json:J(d)]; });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"saverecent"]) {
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
                    gNotifyOn = 1;
                    [gNotifyOff removeAllObjects];
                    [gNotifySeenMsg removeAllObjects];
                    [self saveNotifyPrefs];
                    glue_reset_qr();
                    [self reply:cb json:@"{\"ok\":1}"];
                });
            }
        });
        return;
    }
    if ([cmd isEqualToString:@"logout"]) {
        qq_cancel = 1;
        {
            NSString *doc = [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES) objectAtIndex:0];
            if (doc) {
                char sesp[1024];
                snprintf(sesp, sizeof sesp, "%s/应用/数据/QQ/H1QQ.SES", [doc UTF8String]);
                unlink(sesp);
            }
        }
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

- (void)openQzone { [self openPage:@"https://qzone.qq.com/" title:@"QQ空间"]; }
- (void)openMusic { [self openPage:@"http://7891vip.top/music/" title:@"音乐"]; }
- (void)openPage:(NSString *)url title:(NSString *)title
{
    if (!_qz) {
        CGRect b = _window.bounds;
        _qz = [[UIView alloc] initWithFrame:b];
        _qz.backgroundColor = [UIColor whiteColor];
        _qz.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        UIView *bar = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, b.size.width, 48)] autorelease];
        bar.backgroundColor = [UIColor colorWithRed:0.125 green:0.392 blue:0.529 alpha:1.0];
        bar.autoresizingMask = UIViewAutoresizingFlexibleWidth;
        UIButton *bk = [UIButton buttonWithType:UIButtonTypeCustom];
        bk.frame = CGRectMake(0, 0, 68, 48);
        [bk setTitle:@"‹ 返回" forState:UIControlStateNormal];
        [bk setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
        bk.titleLabel.font = [UIFont boldSystemFontOfSize:16];
        [bk addTarget:self action:@selector(qzBack) forControlEvents:UIControlEventTouchUpInside];
        [bar addSubview:bk];
        _qzTitle = [[UILabel alloc] initWithFrame:CGRectMake(68, 0, b.size.width - 136, 48)];
        _qzTitle.backgroundColor = [UIColor clearColor];
        _qzTitle.textColor = [UIColor whiteColor];
        _qzTitle.textAlignment = UITextAlignmentCenter;
        _qzTitle.font = [UIFont boldSystemFontOfSize:17];
        _qzTitle.text = title;
        _qzTitle.autoresizingMask = UIViewAutoresizingFlexibleWidth;
        [bar addSubview:_qzTitle];
        UIButton *rf = [UIButton buttonWithType:UIButtonTypeCustom];
        rf.frame = CGRectMake(b.size.width - 68, 0, 68, 48);
        rf.autoresizingMask = UIViewAutoresizingFlexibleLeftMargin;
        [rf setTitle:@"刷新" forState:UIControlStateNormal];
        [rf setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
        rf.titleLabel.font = [UIFont boldSystemFontOfSize:15];
        [rf addTarget:self action:@selector(qzReload) forControlEvents:UIControlEventTouchUpInside];
        [bar addSubview:rf];
        [_qz addSubview:bar];
        _qzWeb = [[UIWebView alloc] initWithFrame:CGRectMake(0, 48, b.size.width, b.size.height - 48)];
        _qzWeb.delegate = self;
        _qzWeb.scalesPageToFit = YES;
        _qzWeb.backgroundColor = [UIColor whiteColor];
        _qzWeb.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        [_qz addSubview:_qzWeb];
        _qzSpin = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleGray];
        _qzSpin.center = CGPointMake(b.size.width / 2, (b.size.height + 48) / 2);
        _qzSpin.hidesWhenStopped = YES;
        [_qz addSubview:_qzSpin];
        _qzLoaded = NO;
    }
    [_window addSubview:_qz];
    [_window bringSubviewToFront:_qz];
    if (![_qzUrl isEqualToString:url]) {
        [_qzUrl release]; _qzUrl = [url copy];
        [_qzName release]; _qzName = [title copy];
        _qzTitle.text = title;
        /* 每个新链接新建 UIWebView，避免 QQ空间/打赏页共用返回历史互相串页 */
        [_qzWeb removeFromSuperview];
        [_qzWeb release];
        _qzWeb = nil;
        CGRect wf = CGRectMake(0, 48, _window.bounds.size.width, _window.bounds.size.height - 48);
        _qzWeb = [[UIWebView alloc] initWithFrame:wf];
        _qzWeb.delegate = self;
        _qzWeb.scalesPageToFit = YES;
        _qzWeb.backgroundColor = [UIColor whiteColor];
        _qzWeb.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        [_qz addSubview:_qzWeb];
        [_qz bringSubviewToFront:_qzSpin];
        _qzLoaded = NO;
        NSURL *u = [NSURL URLWithString:url];
        [_qzWeb loadRequest:[NSURLRequest requestWithURL:u cachePolicy:NSURLRequestUseProtocolCachePolicy timeoutInterval:30]];
    }
}
- (void)qzBack
{
    if ([_qzWeb canGoBack]) [_qzWeb goBack];
    else {
        [_qzWeb stopLoading];
        [_qzSpin stopAnimating];
        [_qz removeFromSuperview];
    }
}
- (void)qzReload
{
    if (_qzName) _qzTitle.text = _qzName;
    if ([_qzWeb request]) [_qzWeb reload];
    else if (_qzUrl) [_qzWeb loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:_qzUrl]]];
}
- (void)webViewDidStartLoad:(UIWebView *)web
{
    if (web == _qzWeb) [_qzSpin startAnimating];
}
- (void)webViewDidFinishLoad:(UIWebView *)web
{
    if (web != _qzWeb) return;
    [_qzSpin stopAnimating];
    NSString *t = [web stringByEvaluatingJavaScriptFromString:@"document.title"];
    if ([t length]) {
        if ([t length] > 12) t = [t substringToIndex:12];
        _qzTitle.text = [NSString stringWithFormat:@"%@ · %@", (_qzName ? _qzName : @"网页"), t];
    }
}
- (void)webView:(UIWebView *)web didFailLoadWithError:(NSError *)error
{
    if (web != _qzWeb) return;
    [_qzSpin stopAnimating];
    if ([error code] == NSURLErrorCancelled) return;
    _qzTitle.text = @"加载失败，点刷新重试";
}

- (void)saveNotifyPrefs
{
    if (!gNotifyPrefsPath[0]) return;
    NSArray *arr = [gNotifyOff allObjects];
    NSString *off = [arr componentsJoinedByString:@","];
    NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
        [NSNumber numberWithInt:(gNotifyOn ? 1 : 0)], @"on", (off ? off : @""), @"off", nil];
    [d writeToFile:[NSString stringWithUTF8String:gNotifyPrefsPath] atomically:YES];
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
                    _loginRetryAt = [[NSDate date] timeIntervalSince1970] + 6.0;
                }
            });
        }
    });
}

- (void)imagePickerController:(UIImagePickerController *)picker didFinishPickingMediaWithInfo:(NSDictionary *)info
{
    UIImage *img = [info objectForKey:UIImagePickerControllerOriginalImage];
    [picker dismissViewControllerAnimated:YES completion:nil];
    [_picker release]; _picker = nil;
    NSString *cb = _pickCb; _pickCb = nil;
    int group = _pickGroup;
    NSString *pid = _pickId; _pickId = nil;
    int mode = _pickMode; _pickMode = 0;
    if (mode == 1) {
        if (!img) { if (cb) [self reply:cb json:@"{\"ok\":0,\"err\":\"未选择图片\"}"]; [cb release]; [pid release]; return; }
        NSData *jd = UIImageJPEGRepresentation(img, 0.92);
        NSString *dir = fav_dir_path();
        if (!jd || ![jd length] || ![dir length]) { if (cb) [self reply:cb json:@"{\"ok\":0,\"err\":\"保存失败\"}"]; [cb release]; [pid release]; return; }
        char nb[64];
        snprintf(nb, sizeof nb, "fav_%ld.jpg", (long)([[NSDate date] timeIntervalSince1970] * 1000.0));
        NSString *name = [NSString stringWithUTF8String:nb];
        NSString *path = [dir stringByAppendingPathComponent:name];
        BOOL ok = [jd writeToFile:path atomically:YES];
        if (cb) [self reply:cb json:J([NSDictionary dictionaryWithObjectsAndKeys:
            [NSNumber numberWithInt:(ok ? 1 : 0)], @"ok",
            (ok ? @"" : @"保存失败"), @"err", nil])];
        [cb release]; [pid release];
        return;
    }
    if (!img || !pid) { if (cb) [self reply:cb json:@"{\"ok\":0,\"err\":\"未选择图片\"}"]; [pid release]; return; }
    NSData *jpeg = UIImageJPEGRepresentation(img, 0.85);
    if (!jpeg || ![jpeg length]) { if (cb) [self reply:cb json:@"{\"ok\":0,\"err\":\"图片编码失败\"}"]; [pid release]; return; }
    CGImageRef cg = img.CGImage;
    unsigned w = cg ? (unsigned)CGImageGetWidth(cg) : 0;
    unsigned h = cg ? (unsigned)CGImageGetHeight(cg) : 0;
    if (!w || !h) { CGSize sz = img.size; w = (unsigned)sz.width; h = (unsigned)sz.height; }
    NSString *du = @"";
    NSData *thumb = make_thumb_jpeg(img, w, h);
    if (thumb && [thumb length] && [thumb length] <= 90000)
        du = [@"data:image/jpeg;base64," stringByAppendingString:b64((const uint8_t *)[thumb bytes], (unsigned)[thumb length])];
    NSString *duKeep = [du copy];
    [jpeg retain]; [cb retain];
    dispatch_async(_q, ^{
        @autoreleasepool {
            qq_config cfg = {1};
            enum qq_result e = qq_image_send(&cfg, group, [pid UTF8String], (const uint8_t *)[jpeg bytes], (unsigned)[jpeg length], w, h, 1000);
            NSString *msg = (e == QQ_OK) ? @"" : S(qq_last_error, sizeof qq_last_error);
            NSDictionary *d = [NSDictionary dictionaryWithObjectsAndKeys:
                [NSNumber numberWithInt:(e == QQ_OK ? 1 : 0)], @"ok",
                (msg ? msg : @""), @"err",
                (e == QQ_OK ? duKeep : @""), @"data", nil];
            dispatch_async(dispatch_get_main_queue(), ^{
                if (cb) [self reply:cb json:J(d)];
                [duKeep release];
                [cb release];
                [jpeg release];
                [pid release];
            });
        }
    });
}
- (void)imagePickerControllerDidCancel:(UIImagePickerController *)picker
{
    [picker dismissViewControllerAnimated:YES completion:nil];
    [_picker release]; _picker = nil;
    _pickMode = 0;
    if (_pickCb) [self reply:_pickCb json:@"{\"ok\":0,\"cancel\":1}"];
    [_pickCb release]; _pickCb = nil;
    [_pickId release]; _pickId = nil;
}

@end

int main(int argc, char **argv)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    int rc = UIApplicationMain(argc, argv, nil, @"QQApp");
    [pool drain];
    return rc;
}
