/* iOS host network: direct BSD sockets for the QQ TCP channel; HTTPS goes
 * through NSURLConnection (Objective-C). */
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <time.h>
#include <mach/mach_time.h>
#include "h1net_client.h"
#include "h1net_tcp.h"
#include "transport.h"

int h1_ios_http_get(const char *url, unsigned max, uint8_t **out, unsigned *out_size);

static int g_sock=-1;
static uint32_t g_state=H1NET_TCP_CLOSED,g_error;
static uint32_t g_sent,g_recv;

static uint64_t mono_ms(void)
{
    static double scale;
    if(scale==0.0){ mach_timebase_info_data_t tb; mach_timebase_info(&tb); scale=(double)tb.numer/(double)tb.denom; }
    return (uint64_t)((double)mach_absolute_time()*scale/1000000.0);
}

void h1net_client_init(h1net_client *c,const h1net_io *io,uint32_t timeout)
{
    memset(c,0,sizeof *c);
    if(io) c->io=*io;
    c->rpc_timeout_ms=timeout; c->max_jobs=1;
    c->features=H1NET_CAP_TCP_STREAM|H1NET_CAP_RELEASE;
    c->ready=1;
}
int h1net_hello(h1net_client *c){ if(!c) return -1; c->ready=1; c->features=H1NET_CAP_TCP_STREAM|H1NET_CAP_RELEASE; return 0; }
int h1net_capabilities(h1net_client *c){ if(!c) return -1; c->features=H1NET_CAP_TCP_STREAM|H1NET_CAP_RELEASE; return 0; }
static void close_sock(void)
{
    if(g_sock>=0){ close(g_sock); g_sock=-1; }
    g_state=H1NET_TCP_CLOSED;
}

int h1net_tcp_open(h1net_client *c,const char *host,unsigned port,uint32_t timeout,uint32_t *id)
{
    (void)c; close_sock();
    if(!host||!port||!id) return H1NET_IO;
    struct addrinfo hints,*res=0;
    char service[16]; snprintf(service,sizeof service,"%u",port);
    memset(&hints,0,sizeof hints);
    hints.ai_family=AF_INET; hints.ai_socktype=SOCK_STREAM;
    if(getaddrinfo(host,service,&hints,&res)||!res){ g_state=H1NET_TCP_FAILED; g_error=1; return H1NET_IO; }
    int s=socket(res->ai_family,res->ai_socktype,res->ai_protocol);
    if(s<0){ freeaddrinfo(res); g_state=H1NET_TCP_FAILED; return H1NET_IO; }
    fcntl(s,F_SETFL,fcntl(s,F_GETFL,0)|O_NONBLOCK);
    int rc=connect(s,res->ai_addr,res->ai_addrlen);
    freeaddrinfo(res);
    if(rc<0&&errno!=EINPROGRESS){ close(s); g_state=H1NET_TCP_FAILED; g_error=(uint32_t)errno; return H1NET_IO; }
    fd_set wr; FD_ZERO(&wr); FD_SET(s,&wr);
    struct timeval tv; uint32_t ms=timeout?timeout:10000;
    tv.tv_sec=(long)(ms/1000); tv.tv_usec=(long)((ms%1000)*1000);
    if(select(s+1,0,&wr,0,&tv)<=0){ close(s); g_state=H1NET_TCP_FAILED; g_error=3; return H1NET_TIMEOUT; }
    int err=0; socklen_t len=sizeof err;
    getsockopt(s,SOL_SOCKET,SO_ERROR,&err,&len);
    if(err){ close(s); g_state=H1NET_TCP_FAILED; g_error=(uint32_t)err; return H1NET_IO; }
    int nodelay=1; setsockopt(s,IPPROTO_TCP,TCP_NODELAY,&nodelay,sizeof nodelay);
    g_sock=s; g_state=H1NET_TCP_CONNECTED; g_error=0; g_sent=g_recv=0;
    *id=1; return 0;
}
int h1net_tcp_get_info(h1net_client *c,uint32_t id,h1net_tcp_info *info)
{
    (void)c;
    if(!info||id!=1) return H1NET_IO;
    memset(info,0,sizeof *info);
    info->id=1; info->state=g_state; info->error=g_error;
    info->sent=g_sent; info->received=g_recv;
    return 0;
}
int h1net_tcp_write(h1net_client *c,uint32_t id,uint32_t offset,const uint8_t *data,unsigned size)
{
    (void)offset;
    if(!data||id!=1||g_sock<0||g_state!=H1NET_TCP_CONNECTED) return H1NET_IO;
    unsigned done=0; uint64_t start=mono_ms();
    while(done<size){
        ssize_t n=send(g_sock,data+done,(size_t)(size-done),0);
        if(n>0){ done+=(unsigned)n; g_sent+=(uint32_t)n; continue; }
        if(n==0) break;
        if(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR){
            fd_set wr; FD_ZERO(&wr); FD_SET(g_sock,&wr);
            struct timeval tv={0,100000};
            select(g_sock+1,0,&wr,0,&tv);
            if(mono_ms()-start>15000){ c->remote_status=H1NET_BUSY; return H1NET_REMOTE; }
            continue;
        }
        g_state=H1NET_TCP_FAILED; g_error=(uint32_t)errno; return H1NET_IO;
    }
    return done==size?0:H1NET_IO;
}
int h1net_tcp_read(h1net_client *c,uint32_t id,uint32_t offset,uint8_t *data,unsigned wanted,unsigned *received)
{
    (void)offset;
    if(received) *received=0;
    if(!data||!received||id!=1) return H1NET_IO;
    if(g_sock<0) return H1NET_IO;
    ssize_t n=recv(g_sock,data,(size_t)wanted,0);
    if(n>0){ *received=(unsigned)n; g_recv+=(uint32_t)n; return 0; }
    if(n==0){ g_state=H1NET_TCP_EOF; return 0; }
    if(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR){ *received=0; return 0; }
    g_state=H1NET_TCP_FAILED; g_error=(uint32_t)errno; return H1NET_IO;
}
int h1net_tcp_close(h1net_client *c,uint32_t id){ (void)c;(void)id; close_sock(); return 0; }

typedef struct {
    uint32_t id,state,http_status;
    uint8_t *data; unsigned size,delivered;
} http_job;
static http_job g_http;
static uint32_t g_next_job=1;

static void http_free(void){ free(g_http.data); memset(&g_http,0,sizeof g_http); }

static int http_get(const char *url,unsigned max,uint8_t **out,unsigned *out_size,uint32_t *status)
{
    int rc=h1_ios_http_get(url,max?max:4096,out,out_size);
    if(rc==0&&status) *status=200;
    return rc;
}

int h1net_http_open(h1net_client *c,const char *url,uint32_t max_bytes,uint32_t timeout_ms,uint32_t *job)
{
    (void)c;(void)timeout_ms;
    if(job) *job=0;
    if(!url||!job) return -1;
    http_free();
    uint8_t *data=0; unsigned size=0; uint32_t status=0;
    if(http_get(url,max_bytes,&data,&size,&status)) return -1;
    g_http.id=g_next_job++; g_http.data=data; g_http.size=size; g_http.http_status=status;
    g_http.state=H1NET_DONE;
    *job=g_http.id;
    return 0;
}
int h1net_http_info(h1net_client *c,uint32_t job,h1net_info *info)
{
    (void)c;
    if(!info||!job||job!=g_http.id) return -1;
    memset(info,0,sizeof *info);
    info->job=job; info->state=g_http.state; info->http_status=g_http.http_status;
    info->content_length=g_http.size; info->received=g_http.size;
    info->delivered=g_http.delivered;
    info->buffered=g_http.size>g_http.delivered?g_http.size-g_http.delivered:0;
    return 0;
}
int h1net_http_read(h1net_client *c,uint32_t job,uint32_t offset,uint8_t *data,unsigned wanted,unsigned *received)
{
    (void)c;
    if(received) *received=0;
    if(!data||!received||job!=g_http.id||!g_http.data) return -1;
    if(offset>=g_http.size) return 0;
    unsigned avail=g_http.size-offset;
    if(wanted>avail) wanted=avail;
    memcpy(data,g_http.data+offset,wanted);
    *received=wanted;
    if(offset+wanted>g_http.delivered) g_http.delivered=offset+wanted;
    return 0;
}
int h1net_http_cancel(h1net_client *c,uint32_t job){ (void)c;(void)job; http_free(); return 0; }
int h1net_http_release(h1net_client *c,uint32_t job){ (void)c;(void)job; http_free(); return 0; }
int h1net_download(h1net_client *c,const char *url,uint32_t max_bytes,uint32_t timeout_ms,
                   h1net_sink_fn sink,h1net_progress_fn progress,void *context,h1net_info *result)
{
    uint32_t job=0; h1net_info info;
    if(!url||!sink) return -1;
    if(h1net_http_open(c,url,max_bytes,timeout_ms,&job)) return -1;
    h1net_http_info(c,job,&info);
    if(info.state!=H1NET_DONE){ h1net_http_release(c,job); return -1; }
    unsigned done=0;
    while(done<g_http.size){
        unsigned n=0,want=g_http.size-done;
        if(want>1024) want=1024;
        if(h1net_http_read(c,job,(uint32_t)done,g_http.data+done,want,&n)){ h1net_http_release(c,job); return -1; }
        if(!n) break;
        if(sink(context,g_http.data+done,n)){ h1net_http_release(c,job); return H1NET_SINK; }
        done+=n;
        if(progress&&progress(context,&info)){ h1net_http_release(c,job); return H1NET_ABORTED; }
    }
    if(result) *result=info;
    h1net_http_release(c,job);
    return 0;
}

int h1net_transport_open(void){ return 0; }
int h1net_transport_open_attached(void){ return 0; }
void h1net_transport_close(void){ close_sock(); }

void h1net_transport_poll(void){}
int h1net_transport_needs_unplug(void){ return 0; }
int h1net_transport_faulted(void){ return 0; }
int h1net_transport_connected(void){ return 1; }
uint32_t h1net_transport_epoch(void){ return 1; }
void h1net_transport_bind(void){}
int h1net_transport_write(void *ctx,const uint8_t *d,unsigned n){ (void)ctx;(void)d;(void)n; return 0; }
int h1net_transport_read(void *ctx,uint8_t *d,unsigned n){ (void)ctx;(void)d;(void)n; return 0; }
int h1net_transport_finish(void *ctx){ (void)ctx; return 1; }

void h1net_secure_clear(void *p,size_t n){ if(p) memset(p,0,n); }
uint32_t h1net_u32(const uint8_t *p){ return p?(uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]:0; }
void h1net_put32(uint8_t *p,uint32_t v){ if(p){ p[0]=(uint8_t)(v>>24);p[1]=(uint8_t)(v>>16);p[2]=(uint8_t)(v>>8);p[3]=(uint8_t)v; } }
uint32_t h1net_crc32(const uint8_t *data,unsigned size)
{
    uint32_t crc=0xffffffffu;
    for(unsigned i=0;i<size;++i){ crc^=data[i]; for(int j=0;j<8;++j) crc=(crc>>1)^(0xedb88320u&(uint32_t)(-(int)(crc&1))); }
    return ~crc;
}
