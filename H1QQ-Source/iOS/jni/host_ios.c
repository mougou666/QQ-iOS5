/* iOS host layer: framebuffer, input queue, filesystem, clock, text input.
 * The H1 application code is compiled unchanged; UIKit lives in the .m files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include <pthread.h>
#include <mach/mach_time.h>
#include "h1_types.h"
#include "h1_runtime.h"
#include "h1_draw.h"
#include "h1_input.h"
#include "h1_touch.h"
#include "h1_text_input.h"
#include "h1_filesystem.h"
#include "h1net_client.h"

extern int h1_app_main(void);
extern void host_bootstrap(void);

#define FB_W 480
#define FB_H 272

static uint32_t g_fb[FB_W*FB_H];
static volatile uint32_t g_seq;
static volatile int g_quit;
static char g_root[512];

static unsigned char g_gui[8];
int h1_host_touch(h1_u16 *x,h1_u16 *y);
int h1_event_fetch(int *code,int *value);
static void host_timer_start(void);
static void host_timer_stop(void);
static uint32_t host_timer_read(void);
static uint32_t host_raw_tick(void);

static int host_open_gui(void){ return 1; }
static void host_close_gui(void){}
static volatile uint32_t *host_frame(uint16_t *info,void *ctx)
{
    (void)ctx;
    if(info){ info[0]=0; info[1]=FB_W; info[2]=FB_H; info[3]=FB_W*4; info[4]=0; info[5]=32; }
    g_seq++;
    return (volatile uint32_t *)g_fb;
}
void *h1_host_table(h1_u32 slot)
{
    if(slot==H1_RUNTIME_GUI_TABLE_SLOT) return g_gui;
    return 0;
}
void *h1_host_entry(void *table,h1_u32 offset)
{
    if(!table) return 0;
    switch(offset){
    case 0x84c: return (void *)host_open_gui;
    case 0x850: return (void *)host_close_gui;
    case 0x8f4: return (void *)host_frame;
    case 0x6c0: return (void *)h1_host_touch;
    case 0x6d8: return (void *)host_raw_tick;
    case 0x714: return (void *)host_timer_start;
    case 0x718: return (void *)host_timer_stop;
    case 0x71c: return (void *)host_timer_read;
    case 0x750: return (void *)h1_event_fetch;
    }
    return 0;
}

/* ---------- input ---------- */
static struct { int code,value; } g_events[512];
static volatile int g_ev_head,g_ev_tail;
static int g_touch_x,g_touch_y,g_touch_down;

static void push_event(int code,int value)
{
    int next=(g_ev_tail+1)&511;
    if(next==g_ev_head) return;
    g_events[g_ev_tail].code=code; g_events[g_ev_tail].value=value;
    g_ev_tail=next;
}
int h1_event_fetch(int *code,int *value)
{
    if(!code||!value) return 0;
    *code=*value=-1;
    if(g_ev_head==g_ev_tail) return 0;
    *code=g_events[g_ev_head].code; *value=g_events[g_ev_head].value;
    g_ev_head=(g_ev_head+1)&511;
    return 1;
}
int h1_input_poll_key(int *pressed,int *key)
{
    if(!pressed||!key) return 0;
    int head=g_ev_head;
    while(head!=g_ev_tail){
        int c=g_events[head].code;
        if(c==H1_EVENT_KEY_DOWN||c==H1_EVENT_KEY_UP){
            *pressed=c==H1_EVENT_KEY_DOWN; *key=g_events[head].value;
            g_ev_head=head; g_ev_tail=(head+1)&511;
            return 1;
        }
        head=(head+1)&511;
    }
    return 0;
}
int h1_host_touch(h1_u16 *x,h1_u16 *y)
{
    if(!x||!y) return 0;
    *x=(h1_u16)g_touch_x; *y=(h1_u16)g_touch_y;
    return g_touch_down;
}

/* ---------- clock ---------- */
static uint64_t g_base;
static int g_running;
static uint64_t mono_ns(void)
{
    static mach_timebase_info_data_t tb;
    if(!tb.denom) mach_timebase_info(&tb);
    uint64_t t=mach_absolute_time();
    return t*tb.numer/tb.denom;
}
static void host_timer_start(void){ g_base=mono_ns(); g_running=1; }
static void host_timer_stop(void){ g_running=0; }
static uint32_t host_timer_read(void){ return (uint32_t)((mono_ns()-g_base)/1000000u); }
static uint32_t host_raw_tick(void){ return (uint32_t)((mono_ns()-g_base)*80u/1000000000u); }
int fw_matches(void){ return 1; }
void fw_delay(uint32_t ticks)
{
    if(!ticks) ticks=1;
    uint64_t until=mono_ns()+(uint64_t)ticks*1000000u;
    while(!g_quit){
        uint64_t now=mono_ns();
        if(now>=until) break;
        uint32_t left=(uint32_t)((until-now)/1000000u);
        usleep((useconds_t)((left>8?8:left)*1000));
    }
}

static uint32_t local_seconds(void)
{
    time_t t=time(0);
    struct tm lt,gt;
    localtime_r(&t,&lt); gmtime_r(&t,&gt);
    int64_t diff=(int64_t)((lt.tm_hour-gt.tm_hour)*3600+(lt.tm_min-gt.tm_min)*60+(lt.tm_sec-gt.tm_sec));
    if(diff>43200) diff-=86400; if(diff<-43200) diff+=86400;
    return (uint32_t)((int64_t)t+diff);
}
int h1_rtc_read_local_seconds(uint32_t *seconds)
{
    if(!seconds) return 0;
    *seconds=local_seconds();
    return 1;
}

/* ---------- filesystem ---------- */
static void map_path(const char *path,char *out,int cap)
{
    if(path&&(path[0]=='A'||path[0]=='a')&&path[1]==':'&&(path[2]=='\\'||path[2]=='/')) path+=3;
    snprintf(out,(size_t)cap,"%s/%s",g_root,path?path:"");
    for(char *p=out;*p;++p) if(*p=='\\') *p='/';
}
FILE *host_fopen(const char *path,const char *mode)
{
    char p[1024]; map_path(path,p,sizeof p);
    return fopen(p,mode);
}
h1_file *h1_fopen(const char *path,const char *mode){ return (h1_file *)host_fopen(path,mode); }
int h1_fclose(h1_file *f){ return f?fclose((FILE *)f):-1; }
h1_size_t h1_fread(void *b,h1_size_t size,h1_size_t count,h1_file *f)
{ return (h1_size_t)fread(b,(size_t)size,(size_t)count,(FILE *)f); }
h1_size_t h1_fwrite(const void *b,h1_size_t size,h1_size_t count,h1_file *f)
{ return (h1_size_t)fwrite(b,(size_t)size,(size_t)count,(FILE *)f); }
int h1_fseek(h1_file *f,int off,int whence)
{
    if(!f) return -1;
    if(fseek((FILE *)f,off,whence?whence==1?SEEK_CUR:SEEK_END:SEEK_SET)) return -1;
    return (int)ftell((FILE *)f);
}
int h1_ftell(h1_file *f){ return f?(int)ftell((FILE *)f):-1; }
int h1_remove(const char *path)
{
    char p[1024]; map_path(path,p,sizeof p);
    return remove(p)?-1:0;
}
int h1_mkdir(const char *path)
{
    char p[1024]; map_path(path,p,sizeof p);
    return mkdir(p,0755);
}
int h1_rename(const char *old_path,const char *new_path)
{
    char a[1024],b[1024]; map_path(old_path,a,sizeof a); map_path(new_path,b,sizeof b);
    return rename(a,b);
}

static uint32_t crc32_bytes(const uint8_t *data,unsigned size)
{
    uint32_t crc=0xffffffffu;
    for(unsigned i=0;i<size;++i){ crc^=data[i]; for(int j=0;j<8;++j) crc=(crc>>1)^(0xedb88320u&(uint32_t)(-(int)(crc&1))); }
    return ~crc;
}

void host_bootstrap(void)
{
    const char *dirs[]={ "A:\\\xd3\xa6\xd3\xc3", "A:\\\xd3\xa6\xd3\xc3\\\xca\xfd\xbe\xdd",
                         "A:\\\xd3\xa6\xd3\xc3\\\xca\xfd\xbe\xdd\\QQ",
                         "A:\\\xd3\xa6\xd3\xc3\\\xca\xfd\xbe\xdd\\QQ\\AVATAR" };
    for(unsigned i=0;i<sizeof dirs/sizeof dirs[0];++i) h1_mkdir(dirs[i]);
    const char *path="A:\\\xd3\xa6\xd3\xc3\\\xca\xfd\xbe\xdd\\QQ\\H1QQ.ID";
    FILE *f=host_fopen(path,"rb");
    if(f){ uint8_t probe[80]; unsigned n=(unsigned)fread(probe,1,80,f); fclose(f);
        if(n==80 && !memcmp(probe,"H1QQID1",7)){
            uint32_t want=(uint32_t)probe[76]|((uint32_t)probe[77]<<8)|((uint32_t)probe[78]<<16)|((uint32_t)probe[79]<<24);
            if(crc32_bytes(probe,76)==want) return;
        }
    }
    uint8_t rec[80]; memset(rec,0,sizeof rec);
    memcpy(rec,"H1QQID1",7);
    for(unsigned i=0;i<32;++i) rec[24+i]=(uint8_t)(arc4random()&0xff);
    uint32_t local=local_seconds(),utc=(uint32_t)time(0);
    int32_t offset=(int32_t)(((int64_t)local-(int64_t)utc)/60);
    if(offset<-840||offset>840) offset=480;
    rec[64]=(uint8_t)(offset&0xff);rec[65]=(uint8_t)((offset>>8)&0xff);
    rec[66]=(uint8_t)((offset>>16)&0xff);rec[67]=(uint8_t)((uint32_t)offset>>24);
    rec[72]=2;
    uint32_t crc=crc32_bytes(rec,76);
    rec[76]=(uint8_t)crc;rec[77]=(uint8_t)(crc>>8);rec[78]=(uint8_t)(crc>>16);rec[79]=(uint8_t)(crc>>24);
    f=host_fopen(path,"wb");
    if(f){ fwrite(rec,1,80,f); fclose(f); }
}

/* ---------- modal text input (UIKit side blocks, then calls back) ---------- */
extern int h1_ios_input_text(char *utf8,unsigned capacity,const char *caption);
int h1_input_text(char *utf8,unsigned capacity,const char *caption)
{
    return h1_ios_input_text(utf8,capacity,caption);
}

/* ---------- entry points used by UIKit ---------- */
static void *app_thread(void *arg)
{
    (void)arg;
    host_bootstrap();
    host_timer_start();
    h1_app_main();
    return 0;
}
void h1_ios_start(const char *root)
{
    if(root) snprintf(g_root,sizeof g_root,"%s",root);
    host_bootstrap();
    static pthread_t th; static int started;
    if(!started){ started=1; pthread_create(&th,0,app_thread,0); }
}
void h1_ios_stop(void){ g_quit=1; }
unsigned h1_ios_frame_seq(void){ return g_seq; }
uint32_t *h1_ios_frame_ptr(void){ return g_fb; }
void h1_ios_touch(int action,int x,int y)
{
    g_touch_x=x; g_touch_y=y;
    if(action==0){ g_touch_down=1; push_event(H1_EVENT_TOUCH_DOWN,0); }
    else if(action==1){ push_event(H1_EVENT_TOUCH_MOVE,0); }
    else { g_touch_down=0; push_event(H1_EVENT_TOUCH_UP,0); }
}
void h1_ios_key(int down,int key)
{
    push_event(down?H1_EVENT_KEY_DOWN:H1_EVENT_KEY_UP,key);
}

void h1ns_io_init(void){}
void h1ns_io_release(void){}
void h1ns_heap_release(void){}
