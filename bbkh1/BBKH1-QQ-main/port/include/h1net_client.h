#ifndef H1NET_CLIENT_H
#define H1NET_CLIENT_H
#include <stdint.h>
#include <stddef.h>
enum h1net_client_error { H1NET_IO=-1,H1NET_TIMEOUT=-2,H1NET_PROTOCOL=-3,H1NET_REMOTE=-4,H1NET_SINK=-5,H1NET_ABORTED=-6 };
enum { H1NET_FAILED=1,H1NET_CONNECTING=2,H1NET_DONE=3,H1NET_CANCELLED=4 };
#define H1NET_BUSY 2u
#define H1NET_CAP_TCP_STREAM 1u
#define H1NET_CAP_RELEASE 2u
#define H1NET_CAP_HTTP_REQUEST 4u
typedef struct {
    void *context;
    int (*write)(void *,const uint8_t *,unsigned);
    int (*read)(void *,uint8_t *,unsigned);
    int (*finish_write)(void *);
    void (*idle)(void *);
    uint32_t (*now_ms)(void *);
} h1net_io;
typedef struct {
    h1net_io io;
    int ready,broken;
    uint16_t remote_status;
    uint8_t response[16384];
    unsigned response_length;
    uint32_t rpc_timeout_ms,max_jobs,features;
} h1net_client;
typedef struct {
    uint32_t job,state,http_status,content_length;
    uint32_t received,delivered,buffered,error;
} h1net_info;
typedef int (*h1net_sink_fn)(void *context,const uint8_t *data,unsigned length);
typedef int (*h1net_progress_fn)(void *context,const h1net_info *info);
void h1net_client_init(h1net_client *client,const h1net_io *io,uint32_t rpc_timeout_ms);
int h1net_hello(h1net_client *client);
int h1net_capabilities(h1net_client *client);
int h1net_http_open(h1net_client *client,const char *url,uint32_t max_bytes,uint32_t timeout_ms,uint32_t *job);
int h1net_http_info(h1net_client *client,uint32_t job,h1net_info *info);
int h1net_http_read(h1net_client *client,uint32_t job,uint32_t offset,uint8_t *data,unsigned wanted,unsigned *received);
int h1net_http_cancel(h1net_client *client,uint32_t job);
int h1net_http_release(h1net_client *client,uint32_t job);
int h1net_download(h1net_client *client,const char *url,uint32_t max_bytes,uint32_t timeout_ms,
                   h1net_sink_fn sink,h1net_progress_fn progress,void *context,h1net_info *result);
void h1net_secure_clear(void *p,size_t n);
uint32_t h1net_u32(const uint8_t *p);
void h1net_put32(uint8_t *p,uint32_t v);
uint32_t h1net_crc32(const uint8_t *data,unsigned size);
#endif
