/* 无界面宿主：给 H1QQ 协议引擎补上 UI 侧符号 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <mach/mach_time.h>
#include "qq.h"

int qq_cancel;
static uint64_t t0;
uint32_t qq_time(void)
{
    static double scale;
    if (!t0) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        scale = (double)tb.numer / (double)tb.denom;
        t0 = mach_absolute_time();
    }
    return (uint32_t)((double)(mach_absolute_time() - t0) * scale / 1000000.0);
}

void qq_idle(void *unused) { (void)unused; usleep(1000); }

/* 原生界面不存在，占位 */
int h1_app_main(void) { return 0; }
int h1_ios_input_text(char *utf8, unsigned cap, const char *caption)
{
    (void)utf8; (void)cap; (void)caption; return 0;
}

/* ---- 登录二维码/状态缓存 ---- */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t g_qr[16384];
static unsigned g_qr_size;
static int g_phase;
static char g_status[192];
static volatile int g_refresh;

int qq_login_refresh_requested(void)
{
    int r;
    pthread_mutex_lock(&g_lock);
    r = g_refresh; g_refresh = 0;
    pthread_mutex_unlock(&g_lock);
    return r;
}

void glue_login_refresh(void)
{
    pthread_mutex_lock(&g_lock);
    g_refresh = 1;
    pthread_mutex_unlock(&g_lock);
}

int qq_login_display(enum qq_login_phase phase, const uint8_t *png, unsigned size, const char *status)
{
    pthread_mutex_lock(&g_lock);
    g_phase = (int)phase;
    if (status && status[0]) {
        snprintf(g_status, sizeof g_status, "%s", status);
    }
    if (png && size && size <= sizeof g_qr) {
        memcpy(g_qr, png, size);
        g_qr_size = size;
    }
    pthread_mutex_unlock(&g_lock);
    return 1; /* 不落盘 H1QQIMG，由界面直接显示 */
}

int glue_qr_copy(uint8_t *out, unsigned cap)
{
    int n = 0;
    pthread_mutex_lock(&g_lock);
    n = (int)g_qr_size;
    if (n > (int)cap) n = (int)cap;
    if (out && n > 0) memcpy(out, g_qr, (size_t)n);
    pthread_mutex_unlock(&g_lock);
    return n;
}

int glue_qr_phase(void)
{
    int p;
    pthread_mutex_lock(&g_lock);
    p = g_phase;
    pthread_mutex_unlock(&g_lock);
    return p;
}

void glue_status_copy(char *out, unsigned cap)
{
    pthread_mutex_lock(&g_lock);
    snprintf(out, cap, "%s", g_status);
    pthread_mutex_unlock(&g_lock);
}

void glue_reset_qr(void)
{
    pthread_mutex_lock(&g_lock);
    g_qr_size = 0; g_phase = 0; g_status[0] = 0; g_refresh = 0;
    pthread_mutex_unlock(&g_lock);
}
