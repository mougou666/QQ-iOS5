#include "qq.h"
#include "qq_codec.h"
#include "qq_business.h"
#include "qq_crypto.h"
#include "qq_profile.h"
#include "qq_energy.h"
#include "h1net_tcp.h"
#include "transport.h"
#include "h1_inputs.h"
#include "h1_sign_clock.h"
#include "h1_filesystem.h"
#include "signer.h"
#include "cJSON.h"
#include "avatars.h"
#include "saved_session.h"
#include "local_history.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wparentheses"
#include "zlib.h"
#pragma GCC diagnostic pop
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
extern void h1_ios_message_notify(const qq_text_message *) __attribute__((weak));
char qq_last_error[256];
static char diag_buf[32768];static unsigned diag_used;static int diag_quiet;
void qq_app_diag(const char *fmt,...)
{
    char line[512];va_list ap;unsigned n;
    if(diag_used>sizeof diag_buf-700){unsigned drop=diag_used/2;memmove(diag_buf,diag_buf+drop,diag_used-drop);diag_used-=drop;}
    va_start(ap,fmt);n=(unsigned)vsnprintf(line,sizeof line,fmt,ap);va_end(ap);
    if(n>=sizeof line)n=sizeof line-1;
    if(diag_used+n>=sizeof diag_buf)n=sizeof diag_buf-1-diag_used;
    memcpy(diag_buf+diag_used,line,n);diag_used+=n;diag_buf[diag_used]=0;
    (void)h1_mkdir(QQ_DATA_DIR);
    {h1_file *probe=h1_fopen(QQ_LOG_PATH,"rb");if(probe){int end=h1_fseek(probe,0,H1_SEEK_END);(void)h1_fclose(probe);if(end>131072)(void)h1_remove(QQ_LOG_PATH);}}
    h1_file *f=h1_fopen(QQ_LOG_PATH,"ab");
    if(f){(void)h1_fwrite(line,1,n,f);(void)h1_fwrite("\n",1,1,f);(void)h1_fclose(f);}
}
const char *qq_diagnostics(void){diag_buf[diag_used]=0;return diag_buf;}
static int quiet_command(const char *c){return !strcmp(c,"MessageSvc.PbGetMsg")||!strcmp(c,"MessageSvc.PbDeleteMsg")||!strcmp(c,"Heartbeat.Alive")||!strcmp(c,"MessageSvc.PushNotify");}

static struct qq_recent_entry {qq_person person;unsigned group;};
static struct {
    h1net_client rpc;h1qq_identity identity;h1qq_signer signer;
    qq_qr_session qr;qq_account account;qq_packet_work work;
    uint8_t tx[QQ_PACKET_MAX+64],rx[QQ_PACKET_MAX],body[196608],expanded[196608],login[16384],plain[16384],png[16384],cookie[1024];
    uint32_t stream,epoch,sent,received,rx_used,rx_need,last_heartbeat,last_sync,message_seq,retry_after,poll_retry_after,last_push_poll,cache_revision;
    uint32_t resets,cancel_resets,registrations,background_failures,last_failure,last_reset_reason,last_tcp_state,last_tcp_error;
    int last_rpc_error;uint32_t last_remote_status;int32_t last_sso_return;
    char active_command[64],last_failure_command[64];
    unsigned png_size,qr_sig_size,cookie_size,sync_flag,need_sync,cache_count,phase,sent_acks,friend_count,group_count,qr_credential_mode;
    unsigned session_checked,session_restored,session_saved,session_fallbacks,auth_tries;
    uint64_t history_account;
    qq_text_message cache[96];qq_contact_list contacts;
    struct qq_recent_entry recent_mem[64];unsigned recent_mem_count;
} c;
static uint32_t now_ms(void *unused){(void)unused;return qq_time();}
static int random_bytes(uint8_t *out,unsigned n){return h1qq_identity_random(&c.identity,out,n);}
static void history_bind(void)
{
    if(!c.account.uin||c.history_account==c.account.uin)return;
    if(!qq_local_bind(&c.identity,c.account.uin))return;
    c.cache_count=qq_local_restore(c.cache,96);c.history_account=c.account.uin;++c.cache_revision;
}
static uint64_t number(const char *s)
{uint64_t x=0;if(!s||!*s)return 0;while(*s){if(*s<'0'||*s>'9'||x>(UINT64_MAX-(unsigned)(*s-'0'))/10)return 0;x=x*10+(unsigned)(*s++-'0');}return x;}
static void decimal(uint64_t x,char out[21])
{char r[20];unsigned n=0;do{r[n++]=(char)('0'+x%10);x/=10;}while(x);for(unsigned i=0;i<n;++i)out[i]=r[n-1-i];out[n]=0;}
static enum qq_result error(enum qq_result code,const char *text)
{if(text)qq_copy_text(qq_last_error,sizeof qq_last_error,qq_string(text));qq_native_save_report();return code;}
void qq_native_save_report(void)
{
    static char report[49152];uint32_t seconds=0,local=0;h1qq_sign_clock clock;
    if(c.identity.ready&&h1qq_h1_sign_clock(&c.identity,&local,&clock))seconds=clock.seconds;
    int n=snprintf(report,sizeof report,"H1QQ_NATIVE/1\nphase=%u\nauthenticated=%u\nregistered=%u\nfriends=%u\ngroups=%u\nmessage_cache=%u\nsent_acks=%u\nutc=%lu\nerror=%s\nactive_command=%s\nlast_failure_command=%s\nlast_failure=%lu\nlast_rpc_error=%d\nlast_remote_status=%lu\nlast_tcp_state=%lu\nlast_tcp_error=%lu\nlast_sso_return=%ld\nreset_count=%lu\ncancel_reset_count=%lu\nregistration_count=%lu\nbackground_failure_count=%lu\nlast_reset_reason=%lu\n",c.phase,c.account.authenticated,c.account.registered,c.friend_count,c.group_count,c.cache_count,c.sent_acks,(unsigned long)seconds,qq_last_error,c.active_command,c.last_failure_command,(unsigned long)c.last_failure,c.last_rpc_error,(unsigned long)c.last_remote_status,(unsigned long)c.last_tcp_state,(unsigned long)c.last_tcp_error,(long)c.last_sso_return,(unsigned long)c.resets,(unsigned long)c.cancel_resets,(unsigned long)c.registrations,(unsigned long)c.background_failures,(unsigned long)c.last_reset_reason);
    if(n>0&&(unsigned)n<sizeof report){int extra=snprintf(report+n,sizeof report-(unsigned)n,"session_restored=%u\nsession_saved=%u\nsession_fallbacks=%u\n",c.session_restored,c.session_saved,c.session_fallbacks);if(extra<0||(unsigned)extra>=sizeof report-(unsigned)n)return;n+=extra;}
    if(n>0&&(unsigned)n<sizeof report){int extra=snprintf(report+n,sizeof report-(unsigned)n,"\n---- diag ----\n%s\n",diag_buf);if(extra>0&&(unsigned)extra<sizeof report-(unsigned)n)n+=extra;}
    if(n<=0||(unsigned)n>=sizeof report)return;h1_file *file=h1_fopen(QQ_LOG_PATH,"wb");if(file){(void)h1_fwrite(report,1,(unsigned)n,file);(void)h1_fclose(file);}qq_clear(report,sizeof report);
}
static int utc(uint32_t *now,h1qq_sign_clock *clock)
{uint32_t local;if(!h1qq_h1_sign_clock(&c.identity,&local,clock))return 0;*now=clock->seconds;return 1;}
enum {RESET_USER=1,RESET_TRANSPORT,RESET_NETWORK,RESET_CANCEL,RESET_SHUTDOWN};
static void net_reset(unsigned reason)
{
    qq_avatars_network_reset();
    if(c.stream||c.rpc.ready||c.account.registered){++c.resets;c.last_reset_reason=reason;if(reason==RESET_CANCEL)++c.cancel_resets;}
    if(c.stream&&c.rpc.ready&&!c.rpc.broken&&h1net_transport_connected()&&c.epoch==h1net_transport_epoch())(void)h1net_tcp_close(&c.rpc,c.stream);
    c.stream=0;c.rpc.ready=0;c.account.registered=0;c.rx_used=0;c.rx_need=4;c.sent=c.received=0;c.retry_after=qq_time()+10000;
}
void qq_net_reset(void){net_reset(RESET_USER);}
void qq_native_shutdown(void){qq_avatars_close(c.rpc.ready&&!c.rpc.broken?&c.rpc:0);net_reset(RESET_SHUTDOWN);qq_local_close();h1qq_signer_close(&c.signer);h1qq_identity_close(&c.identity);qq_clear(&c,sizeof c);qq_clear(qq_last_error,sizeof qq_last_error);}
static enum qq_result transport(void)
{
    if(!h1net_transport_connected())return error(QQ_OFFLINE,"等待 ESP32 连接");
    if(c.rpc.ready&&!c.rpc.broken&&c.epoch==h1net_transport_epoch())return QQ_OK;
    net_reset(RESET_TRANSPORT);c.epoch=h1net_transport_epoch();h1net_transport_bind();h1net_io io={0,h1net_transport_write,h1net_transport_read,h1net_transport_finish,qq_idle,now_ms};h1net_client_init(&c.rpc,&io,2500);
    if(h1net_hello(&c.rpc)||h1net_capabilities(&c.rpc))return error(QQ_NETWORK,"ESP32 握手失败");
    if(!(c.rpc.features&H1NET_CAP_TCP_STREAM))return error(QQ_FIRMWARE,"请更新支持 TCP 的 ESP32 固件");
    if(!c.identity.ready){
        if(!h1qq_h1_identity_open(&c.identity)||!h1qq_signer_init(&c.signer,&c.identity))return error(QQ_AUTH,"H1QQ.ID 不可用，请先初始化身份");
    }
    if(!c.session_checked){
        c.session_checked=1;c.session_restored=(unsigned)qq_saved_session_load(&c.identity,&c.account);c.session_saved=c.session_restored;
        if(c.session_restored){uint8_t seed[8];if(!random_bytes(seed,sizeof seed))return QQ_AUTH;memcpy(c.qr.guid,c.identity.uuid,16);c.qr.sequence=10000+((unsigned)seed[0]*256+seed[1])%20000;c.message_seq=((uint32_t)seed[2]<<24|(uint32_t)seed[3]<<16|(uint32_t)seed[4]<<8|seed[5])&0x7fffffffu;qq_clear(seed,sizeof seed);}
    }
    return QQ_OK;
}
static enum qq_result stream_open(void)
{
    enum qq_result e=transport();if(e)return e;if(c.stream)return QQ_OK;
    c.phase=1;
    if(h1net_tcp_open(&c.rpc,"msfwifi.3g.qq.com",8080,10000,&c.stream))return error(QQ_NETWORK,"QQ TCP 建连请求失败");
    uint32_t begin=qq_time();for(;;){
        if(qq_cancel)return QQ_CANCELLED;h1net_tcp_info info;if(h1net_tcp_get_info(&c.rpc,c.stream,&info))return error(QQ_NETWORK,"无法读取 QQ 连接状态");
        c.last_tcp_state=info.state;c.last_tcp_error=info.error;if(info.state==H1NET_TCP_CONNECTED)break;if(info.state>=H1NET_TCP_EOF||qq_time()-begin>13000)return error(QQ_NETWORK,"QQ 网关连接失败");qq_idle(0);
    }
    c.sent=c.received=c.rx_used=0;c.rx_need=4;return QQ_OK;
}
static enum qq_result send_bytes(const uint8_t *packet,unsigned size)
{
    unsigned offset=0;uint32_t begin=qq_time();while(offset<size){
        if(qq_cancel)return QQ_CANCELLED;unsigned n=size-offset;if(n>504)n=504;
        int e=h1net_tcp_write(&c.rpc,c.stream,c.sent,packet+offset,n);
        if(e==H1NET_REMOTE&&c.rpc.remote_status==H1NET_BUSY){if(qq_time()-begin>15000)return error(QQ_NETWORK,"QQ 发送缓冲等待超时");qq_idle(0);continue;}
        if(e){c.last_rpc_error=e;c.last_remote_status=c.rpc.remote_status;return error(QQ_NETWORK,"发送状态未知，请核对消息，勿重复发送");}offset+=n;c.sent+=n;begin=qq_time();
    }return QQ_OK;
}
static int next_frame(unsigned wait_ms)
{
    uint32_t begin=qq_time();for(;;){
        if(qq_cancel)return -QQ_CANCELLED;unsigned wanted=c.rx_need-c.rx_used;if(wanted>500)wanted=500;unsigned n=0;
        int e=h1net_tcp_read(&c.rpc,c.stream,c.received,c.rx+c.rx_used,wanted,&n);if(e){c.last_rpc_error=e;c.last_remote_status=c.rpc.remote_status;return -QQ_NETWORK;}
        c.rx_used+=n;c.received+=n;
        if(c.rx_used==c.rx_need){
            if(c.rx_need==4){c.rx_need=(uint32_t)c.rx[0]<<24|(uint32_t)c.rx[1]<<16|(uint32_t)c.rx[2]<<8|c.rx[3];if(c.rx_need<15||c.rx_need>sizeof c.rx)return -QQ_TOO_LARGE;}
            else {unsigned size=c.rx_need;c.rx_used=0;c.rx_need=4;return (int)size;}
        }
        if(!n){h1net_tcp_info info;e=h1net_tcp_get_info(&c.rpc,c.stream,&info);if(e){c.last_rpc_error=e;c.last_remote_status=c.rpc.remote_status;return -QQ_NETWORK;}c.last_tcp_state=info.state;c.last_tcp_error=info.error;if(info.state>=H1NET_TCP_EOF)return -QQ_NETWORK;
            if(qq_time()-begin>=wait_ms)return 0;qq_idle(0);}
    }
}
static int store_message(void *unused,const qq_text_message *message)
{
    (void)unused;
    if(message->sender!=c.account.uin&&h1_ios_message_notify)h1_ios_message_notify(message);
    history_bind();for(unsigned i=0;i<c.cache_count;++i){int found=qq_message_reconcile(&c.cache[i],message,c.account.uin);if(found){if(found==2){(void)qq_local_message(&c.cache[i]);++c.cache_revision;}return 0;}}
    if(c.cache_count==96){memmove(c.cache,c.cache+1,95*sizeof *c.cache);--c.cache_count;}c.cache[c.cache_count++]=*message;(void)qq_local_message(message);++c.cache_revision;return 0;
}
static int signing(const char *command){return !strcmp(command,"wtlogin.login")||!strcmp(command,"MessageSvc.PbSendMsg")||!strcmp(command,"SummaryCard.ReqSummaryCard")||!strcmp(command,"SummaryCard.ReqSearch")||!strcmp(command,"friendlist.addFriend")||!strcmp(command,"OidbSvcTrpcTcp.0x90ce")||!strcmp(command,"ProfileService.GetSimpleInfo")||!strcmp(command,"friendlist.getUserAddFriendSetting")||!strcmp(command,"OidbSvcTrpcTcp.0x88d_0");}
static int reserve(qq_view body,uint8_t out[1024],unsigned *size)
{
    uint32_t seconds;h1qq_sign_clock clock;if(!utc(&seconds,&clock))return 0;
    if(h1qq_signer_poll(&c.signer,seconds)<0||h1qq_signer_poll(&c.signer,seconds)<0)return 0;
    h1qq_cached_result result;uint8_t extra[512],secure[768];qq_view q=qq_string(QQ_NATIVE_QUA);h1qq_bytes qua={q.data,q.size},data={body.data,body.size};
    if(!h1qq_signer_request(&c.signer,qua,data,&clock,&result,extra,sizeof extra))return 0;
    qq_writer sec={secure,0,sizeof secure,1};qq_pb_bytes(&sec,1,(qq_view){result.sign,68});qq_pb_bytes(&sec,2,(qq_view){result.token,result.token_size});qq_pb_bytes(&sec,3,(qq_view){extra,result.extra_size});
    qq_writer w={out,0,1024,1};char uin[21];decimal(c.account.uin,uin);qq_pb_bytes(&w,16,qq_string(uin));qq_pb_uint(&w,19,1);qq_pb_uint(&w,20,1);qq_pb_bytes(&w,24,(qq_view){secure,sec.size});*size=w.size;
    qq_clear(&result,sizeof result);qq_clear(extra,sizeof extra);qq_clear(secure,sizeof secure);return sec.ok&&w.ok;
}
static enum qq_result packet_send(const char *command,qq_view body,unsigned login_type,uint32_t *sequence)
{
    h1qq_sign_clock clock;uint32_t now;if(!utc(&now,&clock))return error(QQ_AUTH,"应用 UTC 时钟不可用");
    c.qr.seconds=now;c.qr.sequence=(c.qr.sequence+1)&0x7fffffffu;if(!random_bytes(c.qr.pad,18))return QQ_AUTH;uint8_t sec[1024];unsigned sec_size=0;qq_view secure={0,0};
    if(signing(command)){if(!reserve(body,sec,&sec_size))return error(QQ_AUTH,"原生签名不可用");secure=(qq_view){sec,sec_size};}
    uint32_t size;if(!qq_session_packet(&c.work,&c.qr,&c.account,login_type,command,body,secure,c.tx,sizeof c.tx,&size))return QQ_TOO_LARGE;
    *sequence=c.qr.sequence;if(!quiet_command(command))qq_app_diag("SEND %s seq=%u bytes=%u body=%u",command,(unsigned)*sequence,size,body.size);enum qq_result e=send_bytes(c.tx,size);qq_clear(sec,sizeof sec);return e;
}
static enum qq_result push(qq_sso_reply *reply)
{
    qq_view data={c.body,reply->body_size};
    if(!strcmp(reply->command,"OnlinePush.PbPushGroupMsg")){
        qq_field f;qq_text_message message;if(qq_pb_find(data,1,&f)&&f.type==2&&qq_text_message_parse(f.bytes,c.account.uin,1,&message))store_message(0,&message);
    }else if(!strcmp(reply->command,"MessageSvc.PushNotify"))c.need_sync=1;
    else if(!strcmp(reply->command,"MessageSvc.PushForceOffline")||!strcmp(reply->command,"StatSvc.ReqMSFOffline")){
        c.account.registered=0;c.retry_after=qq_time()+15000;return error(QQ_NETWORK,"QQ 账号暂时离线，稍后自动重连");
    }else if(!strcmp(reply->command,"ConfigPushSvc.PushReq")){
        qq_view payload;qq_jce_field t,buffer,seq;
        if(qq_jce_payload(data,"PushReq",&payload)&&qq_jce_find(payload,1,&t)&&qq_jce_find(payload,2,&buffer)&&qq_jce_find(payload,3,&seq)&&buffer.type==13){
            uint8_t fields[12288],packet[14000];qq_writer w={fields,0,sizeof fields,1};qq_jce_int(&w,1,t.value);qq_jce_int(&w,2,seq.value);qq_jce_bytes(&w,3,buffer.bytes);qq_writer req={packet,0,sizeof packet,1};uint32_t s;
            if(w.ok&&qq_jce_request(&req,c.qr.sequence+1,"QQService.ConfigPushSvc.MainServant","PushResp","PushResp",(qq_view){fields,w.size},0))return packet_send("ConfigPushSvc.PushResp",(qq_view){packet,req.size},0,&s);
        }
    }return QQ_OK;
}
static void qq_inflate_log(const char *fmt,...)
{
    if(diag_quiet)return;
    char buf[320];va_list ap;
    va_start(ap,fmt);vsnprintf(buf,sizeof buf,fmt,ap);va_end(ap);
    qq_app_diag("INFLATE %s",buf);
}
static void qq_hex_log(const char *tag,const uint8_t *data,unsigned n)
{
    if(diag_quiet)return;
    char hex[3*24+1];unsigned i,used=0;if(n>24)n=24;
    for(i=0;i<n;++i){int c=snprintf(hex+used,sizeof hex-used,"%02x",data[i]);if(c<0)break;used+=(unsigned)c;}
    qq_app_diag("%s hex=%s",tag,hex);
}
static int inflate_any(const uint8_t *src,unsigned src_len,uint8_t *dst,unsigned dst_cap,unsigned *out_len)
{
    int modes[12]={15,31,-15, 15,31,-15, 15,31,-15, 15,31,-15};
    unsigned offsets[12]={0,0,0, 4,4,4, 5,5,5, 8,8,8};unsigned k;
    qq_inflate_log("INFLATE begin in=%u cap=%u",src_len,dst_cap);
    for(k=0;k<12;++k){
        unsigned off=offsets[k];int mode=modes[k];
        if(off>=src_len)continue;
        z_stream s;int ret;memset(&s,0,sizeof s);
        s.next_in=(Bytef *)src+off;s.avail_in=src_len-off;s.next_out=dst;s.avail_out=dst_cap;
        if(inflateInit2(&s,mode)!=Z_OK){qq_inflate_log("INFLATE mode=%d off=%u initfail",mode,off);continue;}
        ret=inflate(&s,Z_FINISH);
        if(ret==Z_STREAM_END&&s.total_out>0){*out_len=(unsigned)s.total_out;qq_inflate_log("INFLATE OK mode=%d off=%u out=%u",mode,off,(unsigned)s.total_out);inflateEnd(&s);return 1;}
        qq_inflate_log("INFLATE fail mode=%d off=%u ret=%d out=%u avail_in=%u",mode,off,ret,(unsigned)s.total_out,(unsigned)s.avail_in);
        inflateEnd(&s);
    }
    qq_inflate_log("INFLATE ALLFAILED");
    return 0;
}
static enum qq_result decode_frame(unsigned n,qq_sso_reply *reply)
{
    if(!qq_sso_decode(c.rx,n,c.account.d2_key,reply,c.body,sizeof c.body))return error(QQ_RESPONSE,"QQ SSO 响应格式不支持");
    diag_quiet=quiet_command(reply->command);
    if(reply->sso_return){diag_quiet=0;c.last_sso_return=reply->sso_return;snprintf(qq_last_error,sizeof qq_last_error,"QQ SSO 拒绝：%ld",(long)reply->sso_return);return QQ_REJECTED;}
    qq_inflate_log("DECODE cmd=%s compression=%d body=%u",reply->command,(int)reply->compression,reply->body_size);
    qq_hex_log("DECODE body",c.body,reply->body_size);
    if(reply->compression==1){unsigned size=0;if(!inflate_any(c.body,reply->body_size,c.expanded,sizeof c.expanded,&size)){qq_inflate_log("DECODE inflate failed cmd=%s, fallback plain",reply->command);}else{memcpy(c.body,c.expanded,size);reply->body_size=size;}}
    else if(reply->compression!=0){diag_quiet=0;return error(QQ_RESPONSE,"QQ 压缩模式不支持");}
    memcpy(c.account.session_id,reply->session_id,4);diag_quiet=0;return QQ_OK;
}
static enum qq_result receive(const char *command,uint32_t sequence,qq_view *body)
{
    uint32_t begin=qq_time();while(qq_time()-begin<15000){int n=next_frame(1000);if(n<0)return (enum qq_result)-n;if(!n)continue;
        qq_sso_reply reply;enum qq_result e=decode_frame((unsigned)n,&reply);if(e)return e;
        if(reply.sequence==sequence&&!strcmp(reply.command,command)){if(!quiet_command(command))qq_app_diag("RECV match %s seq=%u body=%u",command,(unsigned)sequence,reply.body_size);*body=(qq_view){c.body,reply.body_size};return QQ_OK;}
        if(!quiet_command(command)&&!quiet_command(reply.command))qq_app_diag("RECV other cmd=%s seq=%u want=%s/%u body=%u",reply.command,(unsigned)reply.sequence,command,(unsigned)sequence,reply.body_size);
        e=push(&reply);if(e)return e;
    }return error(QQ_NETWORK,"QQ 响应超时，结果未确认");
}
static enum qq_result request(const char *command,qq_view payload,unsigned type,qq_view *response)
{qq_copy_text(c.active_command,sizeof c.active_command,qq_string(command));if(!quiet_command(command))qq_app_diag("REQUEST %s payload=%u",command,payload.size);uint32_t seq;enum qq_result e=packet_send(command,payload,type,&seq);if(!e)e=receive(command,seq,response);if(!quiet_command(command)){if(e)qq_app_diag("REQUEST %s FAILED e=%d body=%u",command,(int)e,response->size);else qq_app_diag("REQUEST %s OK body=%u",command,response->size);}if(e){c.last_failure=(unsigned)e;qq_copy_text(c.last_failure_command,sizeof c.last_failure_command,qq_string(command));}if(e==QQ_NETWORK||e==QQ_CANCELLED)net_reset(e==QQ_CANCELLED?RESET_CANCEL:RESET_NETWORK);if(e)qq_native_save_report();c.active_command[0]=0;return e;}
static int key_sink(void *context,const uint8_t *data,unsigned n)
{unsigned *used=context;if(n>sizeof c.plain-1-*used)return 1;memcpy(c.plain+*used,data,n);*used+=n;return 0;}
static int key_progress(void *unused,const h1net_info *info){(void)unused;(void)info;return qq_cancel;}
static enum qq_result prepare_qr(void)
{
    c.phase=2;
    unsigned used=0;h1net_info info;if(h1net_download(&c.rpc,"https://keyrotate.qq.com/rotate_key?cipher_suite_ver=305&uin=0",8192,10000,key_sink,key_progress,&used,&info))return error(QQ_NETWORK,"获取 QQ 公共密钥失败");
    if(c.rpc.features&H1NET_CAP_RELEASE)(void)h1net_http_release(&c.rpc,info.job);
    c.plain[used]=0;cJSON *root=cJSON_ParseWithLengthOpts((char *)c.plain,used+1,0,1);cJSON *meta=cJSON_GetObjectItemCaseSensitive(root,"PubKeyMeta"),*ver=cJSON_GetObjectItemCaseSensitive(meta,"KeyVer");const char *hex=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(meta,"PubKey"));uint8_t server[65],private_key[32];int valid=hex&&strlen(hex)==130&&cJSON_IsNumber(ver)&&ver->valuedouble>=1&&ver->valuedouble<=65535;
    if(valid)for(unsigned i=0;i<65;++i){unsigned b=0;for(unsigned j=0;j<2;++j){char ch=hex[2*i+j];unsigned x=ch>='0'&&ch<='9'?(unsigned)(ch-'0'):ch>='A'&&ch<='F'?(unsigned)(ch-'A'+10):ch>='a'&&ch<='f'?(unsigned)(ch-'a'+10):99;if(x>15)valid=0;b=b*16+x;}server[i]=(uint8_t)b;}
    if(valid)c.qr.key_version=(uint16_t)ver->valueint;cJSON_Delete(root);if(!valid)return error(QQ_RESPONSE,"QQ 公共密钥格式错误");
    qq_login_display(QQ_LOGIN_PREPARE,0,0,"正在准备本机握手…");valid=0;for(unsigned i=0;i<8&&!valid;++i){if(!random_bytes(private_key,32))break;valid=qq_ecdh_with_rng(private_key,server,c.qr.public_key,c.qr.share_key,random_bytes);}
    qq_clear(private_key,32);qq_clear(server,65);if(!valid)return error(QQ_AUTH,"原生握手失败");
    if(!random_bytes(c.qr.random_key,16))return QQ_AUTH;memcpy(c.qr.guid,c.identity.uuid,16);
    unsigned sum=0;for(unsigned i=0;i<14;++i){unsigned d=c.qr.guid[i]%10;c.qr.imei[i]=(char)('0'+d);unsigned x=i&1?d*2:d;sum+=x>9?x-9:x;}c.qr.imei[14]=(char)('0'+(10-sum%10)%10);c.qr.imei[15]=0;
    uint8_t seed[4];random_bytes(seed,4);c.qr.sequence=10000+((unsigned)seed[0]*256+seed[1])%20000;c.qr.code_sequence=0;return QQ_OK;
}
static enum qq_result qr_exchange(int query,qq_view *response)
{
    h1qq_sign_clock clock;uint32_t now,size;if(!utc(&now,&clock)||!random_bytes(c.qr.pad,18))return QQ_AUTH;c.qr.seconds=now;++c.qr.sequence;
    int ok=query?qq_qr_query(&c.qr,c.login,c.qr_sig_size,c.tx,sizeof c.tx,&size):qq_qr_fetch(&c.qr,c.tx,sizeof c.tx,&size);
    if(!ok)return QQ_RESPONSE;++c.qr.code_sequence;enum qq_result e=send_bytes(c.tx,size);return e?e:receive("wtlogin.trans_emp",c.qr.sequence,response);
}
static enum qq_result login(void)
{
restart:
    ;qq_clear(&c.account,sizeof c.account);
    enum qq_result e=prepare_qr();if(e)return e;qq_view response;uint32_t cmd,status,sig_size,png_size;const uint8_t *sig,*png;
    c.phase=3;e=qr_exchange(0,&response);if(e)return e;
    if(!qq_qr_decode(&c.qr,response.data,response.size,c.plain,sizeof c.plain,&cmd,&status,&sig,&sig_size,&png,&png_size)||cmd!=0x31||status||sig_size>sizeof c.login||png_size>sizeof c.png)return error(QQ_RESPONSE,"QQ 二维码解析失败");
    memcpy(c.login,sig,sig_size);c.qr_sig_size=sig_size;memcpy(c.png,png,png_size);c.png_size=png_size;c.phase=4;qq_native_save_report();
    if(!qq_login_display(QQ_LOGIN_WAIT,c.png,png_size,"请用手机 QQ 扫码并确认登录")){
        uint8_t header[16];qq_writer w={header,0,sizeof header,1};qq_put(&w,"H1QQIMG1",8);qq_num(&w,c.qr.seconds,4);qq_num(&w,png_size,4);
        h1_file *file=h1_fopen(QQ_QR_PATH,"wb");if(file){(void)h1_fwrite(header,1,w.size,file);(void)h1_fwrite(c.png,1,png_size,file);(void)h1_fclose(file);}
        return error(QQ_RESPONSE,"二维码图像无法显示，按 R 重新取码");
    }
    uint32_t start=qq_time();while(qq_time()-start<180000){
        uint32_t wait=qq_time();while(qq_time()-wait<1500){if(qq_cancel)return QQ_CANCELLED;if(qq_login_refresh_requested())goto restart;qq_idle(0);}
        e=qr_exchange(1,&response);if(e)return e;if(qq_login_refresh_requested())goto restart;qq_view clear;
        if(!qq_oicq_open(&c.qr,&c.account,response,c.plain,sizeof c.plain,&clear)||!qq_qr_decode(&c.qr,response.data,response.size,c.work.plain,sizeof c.work.plain,&cmd,&status,&sig,&sig_size,&png,&png_size)||cmd!=0x12)return error(QQ_RESPONSE,"QQ 扫码状态解析失败");
        if(status==0x30)continue;if(status==0x35){qq_login_display(QQ_LOGIN_CONFIRM,0,0,"已扫码，请在手机上确认");continue;}
        if(status==0x11)return error(QQ_AUTH,"二维码已过期，按 R 重新取码");if(status==0x36)return error(QQ_CANCELLED,"手机取消了登录");if(status)return error(QQ_REJECTED,"QQ 拒绝了扫码确认");
        if(!qq_qr_credentials(clear,&c.account)||!qq_qr_unwrap(c.qr.guid,&c.account,&c.qr_credential_mode))return error(QQ_RESPONSE,"扫码凭据不完整");break;
    }
    if(!c.account.uin)return error(QQ_AUTH,"等待扫码超时，按 R 重试");c.phase=5;qq_login_display(QQ_LOGIN_AUTH,0,0,"正在原生登录 QQ…");
    uint8_t entropy[32];if(!random_bytes(entropy,32))return QQ_AUTH;uint32_t n,previous=c.qr.sequence;
    /* TLV154 and the outer SSO must use the same upcoming sequence. */
    c.qr.sequence=(previous+1)&0x7fffffffu;
    h1qq_sign_clock clock;uint8_t energy[68];if(!utc(&c.qr.seconds,&clock)||!qq_energy_login(&clock,(uint32_t)c.account.uin,c.qr.guid,energy)){qq_clear(entropy,32);c.qr.sequence=previous;return error(QQ_AUTH,"原生登录材料生成失败");}
    int built=qq_login_body(&c.qr,&c.account,entropy,(qq_view){energy,68},(qq_view){0,0},c.plain,sizeof c.plain,&n);qq_clear(entropy,32);qq_clear(energy,sizeof energy);
    uint32_t oicq_size;if(!built||!qq_oicq_wrap(&c.qr,c.account.uin,0x810,(qq_view){c.plain,n},c.login,sizeof c.login,&oicq_size)){c.qr.sequence=previous;return QQ_RESPONSE;}c.qr.sequence=previous;
    e=request("wtlogin.login",(qq_view){c.login,oicq_size},1,&response);if(e)return e;qq_view clear;if(!qq_oicq_open(&c.qr,&c.account,response,c.plain,sizeof c.plain,&clear))return QQ_RESPONSE;
    unsigned code;if(!qq_login_result(&c.account,clear,c.work.plain,sizeof c.work.plain,&code,qq_last_error))return error(QQ_RESPONSE,"QQ 登录票据解析失败");
    if(code){/* Rejection only: local private diagnostic for unsupported TLVs.
         * Success tickets are never persisted here. */
        uint8_t header[24];qq_writer w={header,0,sizeof header,1};qq_put(&w,"H1QQERR1",8);qq_num(&w,c.qr.seconds,4);qq_num(&w,code,4);qq_num(&w,clear.size,4);qq_num(&w,c.qr_credential_mode,4);
        h1_file *file=h1_fopen(QQ_ERROR_PATH,"wb");if(file){(void)h1_fwrite(header,1,w.size,file);(void)h1_fwrite(clear.data,1,clear.size,file);(void)h1_fclose(file);}
        if(!qq_last_error[0])snprintf(qq_last_error,sizeof qq_last_error,"QQ 登录被拒绝，代码 %u",code);qq_native_save_report();return QQ_REJECTED;}return QQ_OK;
}
static enum qq_result online(void)
{
again:
    ;enum qq_result e=stream_open();if(e){qq_net_reset();return e;}
    if(!c.account.authenticated){qq_clear(&c.account,sizeof c.account);c.cookie_size=0;c.cache_count=0;c.history_account=0;qq_local_close();e=login();if(e){qq_clear(&c.account,sizeof c.account);qq_net_reset();return e;}}
    if(!c.account.registered){qq_login_display(QQ_LOGIN_REGISTER,0,0,"正在注册在线状态…");uint32_t n;if(!qq_register_body(&c.account,c.qr.guid,c.qr.sequence+1,c.login,sizeof c.login,&n))return QQ_RESPONSE;qq_view response;
        e=request("StatSvc.register",(qq_view){c.login,n},1,&response);
        if(!e){int result=qq_register_result(response,qq_last_error);if(result!=1)e=result?QQ_REJECTED:QQ_RESPONSE;}
        /* Some gateways ACK register before pushing an expired-session kick.
         * Check the initial push window before exposing a restored account. */
        if(!e&&c.session_restored){uint32_t begin=qq_time();while(qq_time()-begin<1000){int size=next_frame(100);if(size<0){e=(enum qq_result)-size;break;}if(size){qq_sso_reply reply;e=decode_frame((unsigned)size,&reply);if(!e)e=push(&reply);if(e)break;}qq_idle(0);}}
        if(e){
            if(e==QQ_AUTH||e==QQ_REJECTED){
                if((c.session_restored||c.session_saved)&&++c.auth_tries<3){c.retry_after=qq_time()+1000;net_reset(RESET_NETWORK);goto again;}
                c.auth_tries=0;c.account.registered=0;
                if(c.session_restored||c.session_saved){c.session_restored=0;++c.session_fallbacks;qq_clear(&c.account,sizeof c.account);net_reset(RESET_USER);qq_last_error[0]=0;goto again;}
                qq_clear(&c.account,sizeof c.account);return e;
            }
            if(e==QQ_NETWORK||e==QQ_CANCELLED)net_reset(e==QQ_CANCELLED?RESET_CANCEL:RESET_NETWORK);return e;
        }
        c.auth_tries=0;c.account.registered=1;++c.registrations;c.phase=6;c.last_heartbeat=qq_time();c.need_sync=1;
        c.session_saved=(unsigned)qq_saved_session_save(&c.identity,&c.account);qq_native_save_report();}
    history_bind();
    return QQ_OK;
}
enum qq_result qq_identity(const qq_config *cfg,qq_person *self)
{(void)cfg;enum qq_result e=online();if(e)return e;memset(self,0,sizeof *self);decimal(c.account.uin,self->id);qq_copy_text(self->name,sizeof self->name,qq_string(c.account.nickname));return QQ_OK;}
static uint64_t pb_iter(qq_view v,unsigned *at,unsigned *tag,unsigned *wire,qq_view *bytes)
{
    uint64_t val=0;unsigned shift=0,pos=*at;uint8_t ch;
    if(pos>=v.size)return 0;
    do{if(pos>=v.size)return 0;ch=v.data[pos++];val|=(uint64_t)(ch&0x7f)<<shift;shift+=7;if(shift>63)return 0;}while(ch&0x80);
    if(!val)return 0;*tag=(unsigned)(val>>3);*wire=(unsigned)(val&7);*bytes=(qq_view){0,0};
    if(*wire==0){uint64_t x=0;shift=0;do{if(pos>=v.size)return 0;ch=v.data[pos++];x|=(uint64_t)(ch&0x7f)<<shift;shift+=7;}while(ch&0x80);*at=pos;return x;}
    if(*wire==2){uint64_t n=0;shift=0;do{if(pos>=v.size)return 0;ch=v.data[pos++];n|=(uint64_t)(ch&0x7f)<<shift;shift+=7;}while(ch&0x80);if(n>v.size-pos)return 0;*bytes=(qq_view){v.data+pos,(uint32_t)n};*at=pos+(unsigned)n;return 0;}
    if(*wire==5){if(pos+4>v.size)return 0;*at=pos+4;return 0;}
    if(*wire==1){if(pos+8>v.size)return 0;*at=pos+8;return 0;}
    return 0;
}
enum qq_result qq_fav_fetch(const qq_config *cfg,qq_fav_list *out)
{
    (void)cfg;memset(out,0,sizeof *out);enum qq_result e=online();if(e)return e;
    uint8_t comm[128],body[512],names[QQ_FAV_MAX][80];unsigned count=0;char bid[128]="";
    qq_writer cw={comm,0,sizeof comm,1};
    qq_pb_uint(&cw,1,109);qq_pb_bytes(&cw,2,qq_string("7.1.2"));qq_pb_bytes(&cw,3,qq_string("9.0.5"));
    qq_writer bw={body,0,sizeof body,1};
    qq_pb_bytes(&bw,1,(qq_view){comm,cw.size});qq_pb_uint(&bw,2,c.account.uin);qq_pb_uint(&bw,3,1);qq_pb_bytes(&bw,4,(qq_view){0,0});
    if(!cw.ok||!bw.ok)return error(QQ_RESPONSE,"收藏表情请求构造失败");
    qq_view resp;e=request("Faceroam.OpReq",(qq_view){body,bw.size},0,&resp);if(e)return e;
    unsigned pos=0,tag,wire;qq_view b;int ret=0;char emsg[128]="";
    while(pos<resp.size){
        uint64_t val=pb_iter(resp,&pos,&tag,&wire,&b);
        if(!tag)break;
        if(tag==1&&wire==0)ret=(int)val;
        else if(tag==2&&wire==2){unsigned n=b.size<sizeof emsg-1?b.size:sizeof emsg-1;memcpy(emsg,b.data,n);emsg[n]=0;}
        else if(tag==4&&wire==2){
            unsigned ip=0,itag,iwire;qq_view ib;
            while(ip<b.size){
                uint64_t iv=pb_iter(b,&ip,&itag,&iwire,&ib);
                if(!itag)break;
                if(itag==1&&iwire==2&&count<QQ_FAV_MAX){unsigned n=ib.size<sizeof names[0]-1?ib.size:sizeof names[0]-1;memcpy(names[count],ib.data,n);names[count][n]=0;++count;}
                else if(itag==3&&iwire==2){unsigned n=ib.size<sizeof bid-1?ib.size:sizeof bid-1;memcpy(bid,ib.data,n);bid[n]=0;}
                else if(itag==4&&iwire==0)out->max_roam=(unsigned)iv;
            }
        }
    }
    if(ret){snprintf(qq_last_error,sizeof qq_last_error,"收藏表情获取失败(%d)%s%s",ret,emsg[0]?" ":"",emsg);return QQ_RESPONSE;}
    if(!bid[0])memcpy(bid,"qq_expression",14);
    out->count=count;
    for(unsigned i=0;i<count;++i){memcpy(out->items[i].name,names[i],sizeof out->items[i].name);out->items[i].name[sizeof out->items[i].name-1]=0;snprintf(out->items[i].url,sizeof out->items[i].url,"https://p.qpic.cn/%s/%llu/%s/0",bid,(unsigned long long)c.account.uin,names[i]);}
    qq_app_diag("FAV list count=%u bid=%s",count,bid);
    return QQ_OK;
}
static void copy_jce(char *dst,unsigned cap,qq_view v)
{unsigned n=v.size<cap-1?v.size:cap-1;if(n){memcpy(dst,v.data,n);}dst[n]=0;while(n&&(dst[n-1]&0xc0)==0x80){dst[--n]=0;}}
static int qq_jce_request2(qq_writer *out,uint32_t seq,const char *servant,const char *function,
    const char *k1,qq_view b1,const char *k2,qq_view b2,unsigned packet_type)
{
    uint8_t w1[6144],w2[1024],mp[7600];qq_writer a={w1,0,sizeof w1,1},b={w2,0,sizeof w2,1},m={mp,0,sizeof mp,1};
    qq_jce_head(&a,0,10);qq_put(&a,b1.data,b1.size);qq_jce_head(&a,0,11);
    qq_jce_head(&b,0,10);qq_put(&b,b2.data,b2.size);qq_jce_head(&b,0,11);
    qq_jce_head(&m,0,8);qq_jce_int(&m,0,2);
    qq_jce_string(&m,0,qq_string(k1));qq_jce_bytes(&m,1,(qq_view){w1,a.size});
    qq_jce_string(&m,0,qq_string(k2));qq_jce_bytes(&m,1,(qq_view){w2,b.size});
    qq_jce_int(out,1,3);qq_jce_int(out,2,packet_type);qq_jce_int(out,3,0);qq_jce_int(out,4,seq);
    qq_jce_string(out,5,qq_string(servant));qq_jce_string(out,6,qq_string(function));qq_jce_bytes(out,7,(qq_view){mp,m.size});qq_jce_int(out,8,0);
    for(unsigned i=9;i<=10;++i){qq_jce_head(out,i,8);qq_jce_int(out,0,0);}return a.ok&&b.ok&&m.ok&&out->ok;
}
static int prof_text(qq_view v){int n=0;for(uint32_t i=0;i<v.size;i++){uint8_t c=v.data[i];if(c=='\r'||c=='\n'||c=='\t')continue;if(c>=0x20&&c!=0x7f)n++;else return 0;}return v.size>0&&n>0;}
static void scan_profile(qq_view v,int depth,qq_profile *out,int *score)
{
    if(depth>7||!v.size)return;qq_reader r={v.data,v.size,0,1};qq_jce_field f;
    while(r.ok&&r.at<r.size){if(!qq_jce_next(&r,&f))break;
        if(f.tag==5&&(f.type==6||f.type==7)&&prof_text(f.bytes)&&f.bytes.size<80){char tmp[81];copy_jce(tmp,sizeof tmp,f.bytes);if(tmp[0]){snprintf(out->name,sizeof out->name,"%s",tmp);*score+=4;}}
        else if((f.type==6||f.type==7)&&prof_text(f.bytes)&&f.bytes.size>=2&&f.bytes.size<=40&&!out->name[0]){char tmp[81];copy_jce(tmp,sizeof tmp,f.bytes);if(tmp[0]&&strcmp(tmp,"GetSimpleObj")&&strcmp(tmp,"GetSimpleInfo")){int high=0;for(unsigned z=0;tmp[z];z++)if((unsigned char)tmp[z]>=0x80)high++;
            int pref=(f.tag<=12);snprintf(out->name,sizeof out->name,"%s",tmp);*score+=pref?2:1;}}
        else if(f.tag==3&&f.type<=3&&(f.value>=0&&f.value<=2))out->sex=(int)f.value;
        else if(f.tag==4&&f.type<=3&&f.value>=0&&f.value<120)out->age=(int)f.value;
        else if((f.tag==13||f.tag==14||f.tag==15)&&(f.type==6||f.type==7)&&prof_text(f.bytes)&&f.bytes.size<40){char a1[41]="",a2[41]="",a3[41]="";if(f.tag==13)copy_jce(a1,sizeof a1,f.bytes);if(f.tag==14)copy_jce(a2,sizeof a2,f.bytes);if(f.tag==15)copy_jce(a3,sizeof a3,f.bytes);
            if(f.tag==13)snprintf(out->city,sizeof out->city,"%s",a1);else if(f.tag==14){size_t l=strlen(out->city);snprintf(out->city+l,sizeof(out->city)-l,"%s",a2);}else{size_t l=strlen(out->city);snprintf(out->city+l,sizeof(out->city)-l,"%s",a3);}*score+=1;}
        if(f.type==10)scan_profile(f.bytes,depth+1,out,score);
        else if(f.type==9){qq_reader lr={f.bytes.data,f.bytes.size,0,1};qq_jce_field el;for(unsigned i=0;i<f.count&&i<8&&lr.ok&&lr.at<lr.size;i++){if(!qq_jce_next(&lr,&el))break;if(el.type==10||el.type==13)scan_profile(el.bytes,depth+1,out,score);}}
        else if(f.type==13&&f.bytes.size>2)scan_profile(f.bytes,depth+1,out,score);
        else if(f.type==8){qq_reader mr={f.bytes.data,f.bytes.size,0,1};qq_jce_field k,val;for(unsigned i=0;i<f.count&&i<8&&mr.ok&&mr.at<mr.size;i++){if(!qq_jce_next(&mr,&k))break;if(!qq_jce_next(&mr,&val))break;if(val.type==10||val.type==13)scan_profile(val.bytes,depth+1,out,score);}}
    }
}
enum qq_result qq_search_user(const qq_config *cfg,const char *uid,qq_profile *out)
{
    (void)cfg;memset(out,0,sizeof *out);uint64_t target=number(uid);if(!target)return error(QQ_RESPONSE,"QQ号不正确");
    enum qq_result e=online();if(e)return e;
    uint8_t body[1024],packet[4096];qq_writer w={body,0,sizeof body,1},pw={packet,0,sizeof packet,1};qq_view resp,payload;
    qq_jce_int(&w,1,0);qq_jce_string(&w,2,qq_string(""));qq_jce_head(&w,3,9);qq_jce_int(&w,0,1);qq_jce_int(&w,0,(int64_t)target);
    qq_jce_int(&w,4,1);qq_jce_int(&w,5,1);qq_jce_int(&w,6,0);qq_jce_int(&w,7,0);qq_jce_int(&w,8,0);qq_jce_int(&w,9,1);qq_jce_int(&w,10,0);qq_jce_int(&w,11,1);qq_jce_int(&w,101,1);
    if(!w.ok||!qq_jce_request(&pw,c.qr.sequence+1,"KQQ.ProfileService.ProfileServantObj","GetSimpleInfo","req",(qq_view){body,w.size},0))return error(QQ_RESPONSE,"资料请求构造失败");
    e=request("ProfileService.GetSimpleInfo",(qq_view){packet,pw.size},0,&resp);if(e)return e;
    if(!qq_jce_payload(resp,NULL,&payload))return error(QQ_RESPONSE,"资料响应解析失败");
    int score=0;scan_profile(payload,0,out,&score);
    if(!score||!out->name[0]){char hx[129];unsigned n=payload.size<48?payload.size:48;for(unsigned i=0;i<n;i++)snprintf(hx+i*2,3,"%02x",payload.data[i]);hx[n*2]=0;snprintf(qq_last_error,sizeof qq_last_error,"未查到该用户资料(%u:%s)",payload.size,hx);return QQ_RESPONSE;}
    snprintf(out->id,sizeof out->id,"%llu",(unsigned long long)target);
    qq_app_diag("SEARCHUSER target=%llu name=%s payload=%u",(unsigned long long)target,out->name,payload.size);
    return QQ_OK;
}
static int group_number(const char *s,uint64_t *v)
{
    if(!s||!s[0])return 0;uint64_t x=0;for(const char *p=s;*p;++p){if(*p<'0'||*p>'9')return 0;if(x>1844674407370955161ULL)return 0;x=x*10+(uint64_t)(*p-'0');if(x>9999999999ULL)return 0;}if(x<10000)return 0;*v=x;return 1;
}
static enum qq_result qq_group_info_number(const qq_config *cfg,uint64_t code,qq_group_search_list *out)
{
    (void)cfg;uint8_t ginfo[256],reqbody[512],pkg[1024],oidb[1200];qq_writer gi={ginfo,0,sizeof ginfo,1};
    /* D88DGroupInfo placeholders (request selected fields) */
    qq_pb_uint(&gi,1,0);qq_pb_uint(&gi,2,0);qq_pb_uint(&gi,3,0);qq_pb_uint(&gi,5,0);qq_pb_uint(&gi,6,0);qq_pb_uint(&gi,7,0);qq_pb_uint(&gi,10,0);qq_pb_uint(&gi,11,0);
    qq_pb_bytes(&gi,15,(qq_view){0,0});qq_pb_bytes(&gi,16,(qq_view){0,0});qq_pb_bytes(&gi,17,(qq_view){0,0});qq_pb_uint(&gi,21,0);qq_pb_uint(&gi,22,0);qq_pb_uint(&gi,23,0);qq_pb_bytes(&gi,24,(qq_view){0,0});qq_pb_bytes(&gi,25,(qq_view){0,0});
    qq_writer rq={reqbody,0,sizeof reqbody,1};qq_pb_uint(&rq,1,code);
    uint8_t rgi[300];qq_writer rw={rgi,0,sizeof rgi,1};qq_pb_uint(&rw,1,code);qq_pb_bytes(&rw,2,(qq_view){ginfo,gi.size});
    qq_pb_bytes(&rq,2,(qq_view){rgi,rw.size});
    qq_writer bw={pkg,0,sizeof pkg,1};qq_pb_uint(&bw,1,537243416u);qq_pb_bytes(&bw,2,(qq_view){reqbody,rq.size});qq_pb_uint(&bw,3,0);
    qq_writer ow={oidb,0,sizeof oidb,1};qq_pb_uint(&ow,1,2189);qq_pb_uint(&ow,2,0);qq_pb_bytes(&ow,4,(qq_view){pkg,bw.size});
    if(!gi.ok||!rw.ok||!rq.ok||!bw.ok||!ow.ok)return error(QQ_RESPONSE,"群资料请求构造失败");
    qq_view resp;enum qq_result e=request("OidbSvcTrpcTcp.0x88d_0",(qq_view){oidb,ow.size},0,&resp);if(e)return e;
    unsigned pos=0,tag,wire;qq_view b;int oidb_ret=0;qq_view body={0,0};char emsg[96]="";
    while(pos<resp.size){uint64_t v=pb_iter(resp,&pos,&tag,&wire,&b);if(!tag)break;
        if(tag==3&&wire==0)oidb_ret=(int)v;
        else if(tag==4&&wire==2)body=b;
        else if(tag==5&&wire==2){unsigned n=b.size<sizeof emsg-1?b.size:sizeof emsg-1;memcpy(emsg,b.data,n);emsg[n]=0;}}
    if(oidb_ret){snprintf(qq_last_error,sizeof qq_last_error,"群资料查询失败(%d) %s",oidb_ret,emsg);return QQ_RESPONSE;}
    unsigned p2=0,t2,w2;qq_view b2;int found=0;
    while(p2<body.size){uint64_t v=pb_iter(body,&p2,&t2,&w2,&b2);if(!t2)break;
        if(t2==1&&w2==2){unsigned p3=0,t3,w3;qq_view b3,ginfo_r={0,0};uint64_t gcode=0;int rres=0;
            while(p3<b2.size){uint64_t v3=pb_iter(b2,&p3,&t3,&w3,&b3);if(!t3)break;
                if(t3==1&&w3==0)gcode=v3;else if(t3==2&&w3==0)rres=(int)v3;else if(t3==3&&w3==2)ginfo_r=b3;}
            if(rres==0&&ginfo_r.size&&out->count<QQ_GROUP_SEARCH_MAX){qq_group_search_item *it=&out->items[out->count];char name[256]="",memo[512]="";int mem=0,max=0;
                unsigned p4=0,t4,w4;qq_view b4;while(p4<ginfo_r.size){uint64_t v4=pb_iter(ginfo_r,&p4,&t4,&w4,&b4);if(!t4)break;
                    if(t4==15&&w4==2){unsigned n=b4.size<sizeof name-1?b4.size:sizeof name-1;memcpy(name,b4.data,n);name[n]=0;}
                    else if(t4==16&&w4==2){unsigned n=b4.size<sizeof memo-1?b4.size:sizeof memo-1;memcpy(memo,b4.data,n);memo[n]=0;}
                    else if(t4==6&&w4==0)mem=(int)v4;else if(t4==5&&w4==0)max=(int)v4;}
                snprintf(it->id,sizeof it->id,"%llu",(unsigned long long)(gcode?gcode:code));snprintf(it->name,sizeof it->name,"%s",name);
                if(mem||max)snprintf(it->memo,sizeof it->memo,"%s（%d/%d人）",memo,mem,max);else snprintf(it->memo,sizeof it->memo,"%s",memo);
                out->count++;found=1;}
        } else if(t2==2&&w2==2&&!found){unsigned n=b2.size<sizeof emsg-1?b2.size:sizeof emsg-1;memcpy(emsg,b2.data,n);emsg[n]=0;}
    }
    if(!found){snprintf(qq_last_error,sizeof qq_last_error,"未找到该群%s%s",emsg[0]?" ":"",emsg);return QQ_RESPONSE;}
    qq_app_diag("SEARCHGROUP num=%llu name=%s",(unsigned long long)code,out->items[0].name);
    return QQ_OK;
}
enum qq_result qq_search_group(const qq_config *cfg,const char *keyword,qq_group_search_list *out)
{
    (void)cfg;memset(out,0,sizeof *out);if(!keyword||!keyword[0])return error(QQ_RESPONSE,"请输入要搜索的群号");
    enum qq_result e=online();if(e)return e;
    uint64_t gnum=0;if(group_number(keyword,&gnum))return qq_group_info_number(cfg,gnum,out);
    uint8_t comm[128],search[512],svc[640],body[800],packet[2048];qq_writer cw={comm,0,sizeof comm,1},sw={search,0,sizeof search,1};
    qq_pb_uint(&cw,1,1);qq_pb_uint(&cw,2,(uint64_t)(qq_time()&0x7fffffff));qq_pb_uint(&cw,5,80000001);qq_pb_uint(&cw,12,2);qq_pb_bytes(&cw,13,qq_string("8.5.0.5025"));qq_pb_uint(&cw,14,5025);
    qq_pb_uint(&sw,1,0);qq_pb_uint(&sw,3,4);qq_pb_bytes(&sw,4,qq_string(keyword));qq_pb_bytes(&sw,6,qq_string(keyword));qq_pb_uint(&sw,12,0);
    if(!cw.ok||!sw.ok)return error(QQ_RESPONSE,"群搜索请求构造失败");
    qq_writer vw={svc,0,sizeof svc,1};uint8_t b1=0x28,b2=0x29;qq_put(&vw,&b1,1);qq_num(&vw,cw.size,4);qq_num(&vw,sw.size,4);qq_put(&vw,comm,cw.size);qq_put(&vw,search,sw.size);qq_put(&vw,&b2,1);
    uint32_t seq=c.qr.sequence+1;uint8_t head[32];qq_writer hw={head,0,sizeof head,1},w={body,0,sizeof body,1},pw={packet,0,sizeof packet,1};qq_view resp,payload;qq_jce_field f;
    qq_jce_int(&hw,2,0);
    qq_jce_string(&w,0,qq_string(keyword));qq_jce_string(&w,1,qq_string("+86"));qq_jce_int(&w,2,3);
    qq_jce_head(&w,3,9);qq_jce_int(&w,0,1);qq_jce_bytes(&w,0,(qq_view){svc,vw.size});
    if(!w.ok||!vw.ok||!hw.ok||!qq_jce_request2(&pw,seq,"SummaryCardServantObj","ReqSearch","ReqHead",(qq_view){head,hw.size},"ReqSearch",(qq_view){body,w.size},0))return error(QQ_RESPONSE,"群搜索请求构造失败");
    e=request("SummaryCard.ReqSearch",(qq_view){packet,pw.size},0,&resp);if(e)return e;
    if(!qq_jce_payload(resp,"SummaryCard.RespSearch",&payload))return error(QQ_RESPONSE,"群搜索结果解析失败");
    if(!qq_jce_find(payload,2,&f))return error(QQ_RESPONSE,"群搜索结果为空");
    qq_reader rr={f.bytes.data,f.bytes.size,0,1};qq_jce_field item;
    while(qq_jce_next(&rr,&item)&&out->count<QQ_GROUP_SEARCH_MAX){
        if(item.type!=13||item.bytes.size<10)continue;
        const uint8_t *b=item.bytes.data;uint32_t l1=((uint32_t)b[1]<<24)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<8)|b[4];
        uint32_t l2=((uint32_t)b[5]<<24)|((uint32_t)b[6]<<16)|((uint32_t)b[7]<<8)|b[8];
        if((uint32_t)item.bytes.size<9+l1+l2)continue;
        qq_view pb={b+9+l1,l2};qq_reader pr={pb.data,pb.size,0,1};qq_field pf;qq_group_search_item *gi=&out->items[out->count];
        while(qq_pb_next(&pr,&pf)){
            if(pf.tag==5&&pf.type==2){
                qq_reader ir={pf.bytes.data,pf.bytes.size,0,1};qq_field rf;unsigned long long code=0;char nm[81]="",memo[161]="";
                while(qq_pb_next(&ir,&rf)){
                    if(rf.tag==2&&rf.type==0)code=rf.value;
                    else if(rf.tag==4&&rf.type==2&&rf.bytes.size<sizeof nm){memcpy(nm,rf.bytes.data,rf.bytes.size);nm[rf.bytes.size]=0;}
                    else if(rf.tag==8&&rf.type==2&&rf.bytes.size<sizeof memo){memcpy(memo,rf.bytes.data,rf.bytes.size);memo[rf.bytes.size]=0;}
                    else if(rf.tag==34&&rf.type==2&&rf.bytes.size<=sizeof gi->auth){memcpy(gi->auth,rf.bytes.data,rf.bytes.size);gi->auth_size=rf.bytes.size;}
                }
                if(code){snprintf(gi->id,sizeof gi->id,"%llu",code);qq_copy_text(gi->name,sizeof gi->name,qq_string(nm));qq_copy_text(gi->memo,sizeof gi->memo,qq_string(memo));++out->count;}
            }
        }
    }
    qq_app_diag("SEARCHGROUP keyword=%s count=%u payload=%u",keyword,out->count,payload.size);
    return QQ_OK;
}
enum qq_result qq_join_group(const qq_config *cfg,const char *id,const char *msg)
{
    (void)cfg;uint64_t g=number(id);if(!g)return error(QQ_RESPONSE,"群号不正确");
    qq_group_search_list list;memset(&list,0,sizeof list);
    enum qq_result e=qq_search_group(cfg,id,&list);
    if(e)return e;
    unsigned i=0;while(i<list.count&&strtoull(list.items[i].id,0,10)!=g)++i;
    if(i>=list.count)return error(QQ_RESPONSE,"未找到该群");
    uint8_t body[1024],pkg[1200],packet[4096];qq_writer bw={body,0,sizeof body,1};
    qq_pb_uint(&bw,1,g);qq_pb_uint(&bw,2,c.account.uin);qq_pb_bytes(&bw,3,(qq_view){list.items[i].auth,list.items[i].auth_size});qq_pb_uint(&bw,4,1);
    if(msg&&msg[0])qq_pb_bytes(&bw,6,qq_string(msg));
    qq_writer ow={pkg,0,sizeof pkg,1};qq_pb_uint(&ow,1,0x90ce);qq_pb_bytes(&ow,4,(qq_view){body,bw.size});
    if(!bw.ok||!ow.ok)return error(QQ_RESPONSE,"加群请求构造失败");
    qq_view resp;
    e=request("OidbSvcTrpcTcp.0x90ce",(qq_view){pkg,ow.size},0,&resp);
    if(e)return e;
    qq_field f;int result=-1;char em[161]="";
    if(qq_pb_find(resp,3,&f)&&f.type==0)result=(int)f.value;
    if(qq_pb_find(resp,5,&f)&&f.type==2)qq_copy_text(em,sizeof em,f.bytes);
    if(result==0){qq_app_diag("JOINGROUP ok group=%llu",(unsigned long long)g);return QQ_OK;}
    snprintf(qq_last_error,sizeof qq_last_error,"加群申请失败(%d)%s%s",result,em[0]?" ":"",em);
    return QQ_REJECTED;
}
int qq_web_skey(char *out,unsigned cap)
{
    if(!out||!cap)return 0;out[0]=0;unsigned n=c.account.skey_size;if(n>cap-1)n=cap-1;for(unsigned i=0;i<n;++i)out[i]=(char)c.account.skey[i];out[n]=0;return (int)n;
}
int qq_web_pskey(const char *domain,char *pskey,unsigned pcap,char *pt4,unsigned tcap)
{
    const uint8_t *p=0;unsigned n=0,t=0;
    if(domain&&!strcmp(domain,"vip")){p=c.account.vip_pskey;n=c.account.vip_pskey_size;t=0;}
    else if(domain&&!strcmp(domain,"qzone")){p=c.account.qzone_pskey;n=c.account.qzone_pskey_size;t=c.account.qzone_pt4_size;}
    else return 0;
    if(pskey&&pcap){pskey[0]=0;if(n>pcap-1)n=pcap-1;for(unsigned i=0;i<n;++i)pskey[i]=(char)p[i];pskey[n]=0;}
    if(pt4&&tcap){pt4[0]=0;unsigned k=t;if(k>tcap-1)k=tcap-1;for(unsigned i=0;i<k;++i)pt4[i]=(char)c.account.qzone_pt4[i];pt4[k]=0;}
    return (int)n;
}
enum qq_result qq_add_friend(const qq_config *cfg,const char *uid,const char *comment,int *setting)
{
    (void)cfg;if(setting)*setting=1;uint64_t target=number(uid);if(!target)return error(QQ_RESPONSE,"QQ号不正确");
    enum qq_result e=online();if(e)return e;
    uint8_t body[1024],packet[4096],sb[128],sp[512];qq_writer w={body,0,sizeof body,1},pw={packet,0,sizeof packet,1},sw={sb,0,sizeof sb,1},spw={sp,0,sizeof sp,1};qq_view resp,payload,sresp,spayload;qq_jce_field f;
    qq_jce_int(&sw,0,(int64_t)c.account.uin);qq_jce_int(&sw,1,(int64_t)target);qq_jce_int(&sw,2,3004);qq_jce_int(&sw,3,0);qq_jce_int(&sw,5,1);
    int st=1;if(sw.ok&&qq_jce_request(&spw,c.qr.sequence+1,"mqq.IMService.FriendListServiceServantObj","GetUserAddFriendSettingReq","FS",(qq_view){sb,sw.size},0)){
        if(request("friendlist.getUserAddFriendSetting",(qq_view){sp,spw.size},0,&sresp)==QQ_OK&&qq_jce_payload(sresp,NULL,&spayload)&&qq_jce_find(spayload,2,&f))st=(int)f.value;
    }else return error(QQ_RESPONSE,"加好友设置请求构造失败");
    if(st==2||st==3){snprintf(qq_last_error,sizeof qq_last_error,"对方拒绝添加好友(%d)",st);return QQ_REJECTED;}
    if(setting)*setting=st;qq_app_diag("ADDFRIEND setting=%d target=%llu",st,(unsigned long long)target);
    const char *msg=comment?comment:"";if(st==1&&!msg[0])msg="你好";unsigned mlen=(unsigned)strlen(msg);if(mlen>120)mlen=120;
    qq_jce_int(&w,0,(int64_t)c.account.uin);qq_jce_int(&w,1,(int64_t)target);qq_jce_int(&w,2,(st==0||st==4)?0:1);qq_jce_int(&w,3,1);qq_jce_int(&w,4,0);
    qq_jce_int(&w,5,(int64_t)mlen);if(mlen)qq_jce_string(&w,6,(qq_view){(const uint8_t *)msg,mlen});qq_jce_int(&w,7,0);qq_jce_int(&w,8,1);
    qq_jce_int(&w,10,3004);qq_jce_int(&w,11,11);qq_jce_int(&w,15,0);qq_jce_int(&w,18,0);
    if(!w.ok||!qq_jce_request(&pw,c.qr.sequence+1,"mqq.IMService.FriendListServiceServantObj","AddFriendReq","AF",(qq_view){body,w.size},0))return error(QQ_RESPONSE,"加好友请求构造失败");
    e=request("friendlist.addFriend",(qq_view){packet,pw.size},0,&resp);if(e)return e;
    if(!qq_jce_payload(resp,NULL,&payload))return error(QQ_RESPONSE,"加好友响应解析失败");
    int code=-1;if(qq_jce_find(payload,6,&f))code=(int)f.value;char emsg[160]="";if(qq_jce_find(payload,8,&f)&&(f.type==6||f.type==7))copy_jce(emsg,sizeof emsg,f.bytes);qq_app_diag("ADDFRIEND result code=%d msg_len=%u",code,(unsigned)strlen(emsg));
    if(code!=0){if(code==1)snprintf(qq_last_error,sizeof qq_last_error,"ADD_FREQUENT");else snprintf(qq_last_error,sizeof qq_last_error,"ADD_FAIL_%d",code);return QQ_REJECTED;}
    qq_app_diag("ADDFRIEND ok target=%llu",(unsigned long long)target);
    return QQ_OK;
}
enum qq_result qq_contacts(const qq_config *cfg,int group,qq_people *people)
{
    (void)cfg;qq_app_diag("CONTACTS begin group=%d",group);enum qq_result e=online();if(e){qq_app_diag("CONTACTS online failed e=%d",(int)e);return e;}memset(&c.contacts,0,sizeof c.contacts);unsigned page=0;
    do{unsigned before=c.contacts.count;uint32_t n;if(!qq_contacts_body(c.account.uin,group,before,(qq_view){c.contacts.cookie,c.contacts.cookie_size},c.qr.sequence+1,c.login,sizeof c.login,&n)){qq_app_diag("CONTACTS body build failed group=%d",group);return error(QQ_RESPONSE,group?"群列表请求构造失败":"好友列表请求构造失败");}qq_view response;
        e=request(group?"friendlist.GetTroopListReqV2":"friendlist.getFriendGroupList",(qq_view){c.login,n},0,&response);if(e)return e;
        qq_app_diag("CONTACTS response group=%d body=%u",group,response.size);qq_hex_log("CONTACTS response",response.data,response.size);
        if(!qq_contacts_result(response,group,&c.contacts)){qq_app_diag("CONTACTS parse failed group=%d body=%u count=%u",group,response.size,c.contacts.count);return error(QQ_RESPONSE,group?"群列表解析失败":"好友列表解析失败");}
        if(c.contacts.count==before)break;if(!group&&c.contacts.count>=c.contacts.total)break;if(group&&!c.contacts.cookie_size)break;
    }while(c.contacts.count<QQ_PEOPLE_MAX&&++page<32);
    memset(people,0,sizeof *people);people->count=c.contacts.count;people->truncated=c.contacts.truncated||(!group&&c.contacts.total>c.contacts.count)||(group&&c.contacts.cookie_size);
    if(group){people->category_count=3;people->categories[0].id=0;people->categories[1].id=1;people->categories[2].id=2;qq_copy_text(people->categories[0].name,81,qq_string("我创建的群"));qq_copy_text(people->categories[1].name,81,qq_string("我管理的群"));qq_copy_text(people->categories[2].name,81,qq_string("其他QQ群"));}
    else{people->category_count=c.contacts.category_count;memcpy(people->categories,c.contacts.categories,people->category_count*sizeof(qq_category));}
    for(unsigned i=0;i<people->count;++i){qq_contact *src=&c.contacts.items[i];qq_person *dst=&people->items[i];decimal(src->id,dst->id);qq_copy_text(dst->name,sizeof dst->name,qq_string(src->name));qq_copy_text(dst->nick,sizeof dst->nick,qq_string(src->nick));dst->category=group?(src->owner==c.account.uin?0:(src->admin?1:2)):src->category;if(group)++people->categories[dst->category].count;if(!dst->name[0])memcpy(dst->name,dst->id,21);}if(group)c.group_count=people->count;else c.friend_count=people->count;c.phase=7;qq_native_save_report();return QQ_OK;
}
int qq_tick_due(void){return c.account.authenticated&&(int32_t)(qq_time()-c.poll_retry_after)>=0&&(!c.account.registered?(int32_t)(qq_time()-c.retry_after)>=0:c.need_sync||qq_time()-c.last_sync>=5000||qq_time()-c.last_heartbeat>=30000||qq_time()-c.last_push_poll>=250);}
static enum qq_result service_tick(void)
{
    if(!c.account.authenticated)return QQ_OK;enum qq_result e=online();if(e)return e;qq_view response;
    if(qq_time()-c.last_push_poll>=250){
        for(unsigned i=0;i<8;++i){int n=next_frame(0);if(n<0){e=(enum qq_result)-n;if(e==QQ_NETWORK||e==QQ_CANCELLED)net_reset(e==QQ_CANCELLED?RESET_CANCEL:RESET_NETWORK);return e;}if(!n)break;qq_sso_reply reply;e=decode_frame((unsigned)n,&reply);if(!e)e=push(&reply);if(e)return e;}
        c.last_push_poll=qq_time();
    }
    if(qq_time()-c.last_heartbeat>=30000){e=request("Heartbeat.Alive",(qq_view){0,0},2,&response);if(e)return e;c.last_heartbeat=qq_time();}
    if(c.need_sync||qq_time()-c.last_sync>=5000){
        unsigned flag=0;for(unsigned batch=0;batch<16;++batch){uint32_t n,now;h1qq_sign_clock clock;if(!utc(&now,&clock)||!qq_get_messages_body((qq_view){c.cookie,c.cookie_size},flag,now,c.login,sizeof c.login,&n))return QQ_RESPONSE;
            e=request("MessageSvc.PbGetMsg",(qq_view){c.login,n},0,&response);if(e)return e;flag=2;if(!qq_get_messages_result(response,c.account.uin,c.cookie,&c.cookie_size,&flag,store_message,0))return QQ_RESPONSE;
            if(!qq_delete_messages_body(response,c.login,sizeof c.login,&n))return QQ_TOO_LARGE;if(n){e=request("MessageSvc.PbDeleteMsg",(qq_view){c.login,n},0,&response);if(e)return e;}if(flag==2)break;}
        c.last_sync=qq_time();c.need_sync=flag!=2;
    }return QQ_OK;
}
enum qq_result qq_tick(void)
{enum qq_result e=service_tick();if(e&&e!=QQ_CANCELLED){if(e==QQ_AUTH||e==QQ_REJECTED){c.account.registered=0;c.retry_after=qq_time()+15000;}c.poll_retry_after=qq_time()+10000;++c.background_failures;qq_native_save_report();}else if(!e)c.poll_retry_after=0;return e;}
enum qq_result qq_history(const qq_config *cfg,int group,const char *id,const char *self,qq_messages *out)
{
    (void)cfg;(void)self;enum qq_result e=online();if(e)return e;e=qq_tick();if(e)return e;return qq_history_cached(group,id,out);
}
uint32_t qq_history_revision(void){return c.cache_revision;}
static void recent_mem_add(const qq_person *person,unsigned group)
{
    unsigned i;
    if(!person||!person->id[0]||group>1)return;
    for(i=0;i<c.recent_mem_count;i++){
        if(c.recent_mem[i].group==group&&!strcmp(c.recent_mem[i].person.id,person->id)){
            if(i){struct qq_recent_entry x=c.recent_mem[i];memmove(&c.recent_mem[1],&c.recent_mem[0],i*sizeof c.recent_mem[0]);c.recent_mem[0]=x;}
            c.recent_mem[0].person=*person;c.recent_mem[0].group=group;return;
        }
    }
    if(c.recent_mem_count<64)c.recent_mem_count++;
    memmove(&c.recent_mem[1],&c.recent_mem[0],(c.recent_mem_count-1)*sizeof c.recent_mem[0]);
    c.recent_mem[0].person=*person;c.recent_mem[0].group=group;
}
void qq_recent_restore(qq_people *out,uint8_t kinds[QQ_PEOPLE_MAX])
{
    static qq_person disk_items[QQ_PEOPLE_MAX];static uint8_t disk_kinds[QQ_PEOPLE_MAX];
    unsigned i,j,disk_count;
    history_bind();qq_local_recent(out,kinds);
    disk_count=out->count;if(disk_count>QQ_PEOPLE_MAX)disk_count=QQ_PEOPLE_MAX;
    if(disk_count){memcpy(disk_items,out->items,disk_count*sizeof disk_items[0]);memcpy(disk_kinds,kinds,disk_count);}
    out->count=0;memset(kinds,0,QQ_PEOPLE_MAX);
    for(i=0;i<c.recent_mem_count&&out->count<100;i++){
        qq_person *p=&c.recent_mem[i].person;unsigned g=c.recent_mem[i].group;
        for(j=0;j<out->count;j++)if(kinds[j]==g&&!strcmp(out->items[j].id,p->id))break;
        if(j<out->count)continue;
        out->items[out->count]=*p;kinds[out->count++]=(uint8_t)g;
    }
    for(i=0;i<disk_count&&out->count<100;i++){
        qq_person *p=&disk_items[i];unsigned g=disk_kinds[i];
        for(j=0;j<out->count;j++)if(kinds[j]==g&&!strcmp(out->items[j].id,p->id))break;
        if(j<out->count)continue;
        out->items[out->count]=*p;kinds[out->count++]=(uint8_t)g;
    }
    out->category_count=1;memcpy(out->categories[0].name,"最近聊天",13);
}
int qq_recent_save(const qq_person *person,unsigned group){history_bind();recent_mem_add(person,group);return qq_local_touch(person,group);}
int qq_clear_local_history(void){history_bind();if(!qq_local_clear())return 0;c.recent_mem_count=0;qq_clear(c.cache,sizeof c.cache);c.cache_count=0;++c.cache_revision;return 1;}
int qq_local_history_failed(void){return qq_local_failed();}
int qq_avatar_tick_due(void){return c.account.authenticated&&c.account.registered&&c.rpc.ready&&!c.rpc.broken&&qq_avatars_due(qq_time());}
void qq_avatar_tick(void){if(qq_avatar_tick_due())qq_avatars_service(&c.rpc,qq_time());}
enum qq_result qq_history_cached(int group,const char *id,qq_messages *out)
{
    history_bind();qq_local_select((unsigned)group,number(id),c.cache,c.cache_count,out);return QQ_OK;
}
enum qq_result qq_send_at(const qq_config *cfg,int group,const char *id,const char *message,uint64_t at_uin,const char *at_name)
{
    (void)cfg;enum qq_result e=online();if(e)return e;uint32_t now,n;h1qq_sign_clock clock;if(!utc(&now,&clock))return QQ_AUTH;uint8_t random[4];if(!random_bytes(random,4))return QQ_AUTH;uint32_t r=(uint32_t)random[0]<<24|(uint32_t)random[1]<<16|(uint32_t)random[2]<<8|random[3];uint64_t peer=number(id);unsigned seq=++c.message_seq;
    qq_view an={at_name,(unsigned)(at_name?strlen(at_name):0)};
    if(!qq_text_send_body(peer,group,qq_string(message),at_uin,an,seq,r,now,c.login,sizeof c.login,&n))return QQ_TOO_LARGE;qq_view response;e=request("MessageSvc.PbSendMsg",(qq_view){c.login,n},0,&response);if(e)return e;unsigned result;if(!qq_text_send_result(response,&result,qq_last_error))return QQ_RESPONSE;if(result)return QQ_REJECTED;
    qq_text_message own={0};own.sender=c.account.uin;own.recipient=own.peer=peer;own.sequence=seq;own.time=now;own.group=(unsigned)group;own.random=r;own.flags=QQ_MESSAGE_LOCAL|QQ_MESSAGE_RANDOM;
    char full[600]="";if(at_uin&&at_name&&at_name[0]){snprintf(full,sizeof full,"@%s%s",at_name,message);qq_copy_text(own.text,sizeof own.text,qq_string(full));}else qq_copy_text(own.text,sizeof own.text,qq_string(message));
    qq_copy_text(own.sender_name,sizeof own.sender_name,qq_string(c.account.nickname));store_message(0,&own);++c.sent_acks;c.phase=8;qq_native_save_report();return QQ_OK;
}
enum qq_result qq_send(const qq_config *cfg,int group,const char *id,const char *message){return qq_send_at(cfg,group,id,message,0,NULL);}
/* ---------- image send (OffPicUp / GroupPicUp + highway upload) ---------- */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
static enum qq_result uni_request(const char *cmd,qq_view body,qq_view *response)
{
    static uint8_t plain[4096],enc[4096],pkt[5120];
    unsigned cl=(unsigned)strlen(cmd);
    qq_writer w={plain,0,sizeof plain,1};
    qq_num(&w,cl+20,4);qq_num(&w,cl+4,4);qq_put(&w,cmd,cl);qq_num(&w,8,4);qq_put(&w,c.account.session_id,4);qq_num(&w,4,4);qq_num(&w,body.size+4,4);qq_put(&w,body.data,body.size);
    if(!w.ok)return QQ_TOO_LARGE;
    uint8_t pad[9];if(!random_bytes(pad,sizeof pad))return QQ_AUTH;uint32_t encn=0;
    if(!qq_tea_encrypt(c.account.d2_key,plain,w.size,pad,enc,sizeof enc,&encn))return QQ_TOO_LARGE;
    c.qr.sequence=(c.qr.sequence+1)&0x7fffffffu;uint32_t seq=c.qr.sequence;char us[21];int ul=snprintf(us,sizeof us,"%llu",(unsigned long long)c.account.uin);
    unsigned total=4+4+1+4+1+4+(unsigned)ul+encn;
    qq_writer p={pkt,0,sizeof pkt,1};qq_num(&p,total,4);qq_num(&p,11,4);qq_num(&p,1,1);qq_num(&p,seq,4);qq_num(&p,0,1);qq_num(&p,(uint32_t)ul+4,4);qq_put(&p,us,(unsigned)ul);qq_put(&p,enc,encn);
    if(!p.ok)return QQ_TOO_LARGE;
    qq_app_diag("UNI SEND %s seq=%u bytes=%u",cmd,seq,p.size);
    enum qq_result e=send_bytes(pkt,p.size);if(e)return e;
    e=receive(cmd,seq,response);if(e){qq_app_diag("UNI %s FAILED e=%d",cmd,(int)e);return e;}
    qq_app_diag("UNI %s OK body=%u",cmd,response->size);return QQ_OK;
}
static int rd_exact(int fd,uint8_t *b,int n){int got=0;while(got<n){int r=(int)recv(fd,b+got,(size_t)(n-got),0);if(r<=0)return 0;got+=r;}return 1;}
static int highway_send(uint32_t ip,uint32_t port,const uint8_t *ticket,unsigned tklen,int group,const uint8_t md5[16],const uint8_t *data,unsigned len)
{
    if(!port||!len)return 0;char host[32];snprintf(host,sizeof host,"%u.%u.%u.%u",ip&255,(ip>>8)&255,(ip>>16)&255,(ip>>24)&255);
    int fd=(int)socket(AF_INET,SOCK_STREAM,0);if(fd<0)return 0;struct timeval tv;tv.tv_sec=12;tv.tv_usec=0;setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
    struct sockaddr_in sa;memset(&sa,0,sizeof sa);sa.sin_family=AF_INET;sa.sin_port=htons((uint16_t)port);sa.sin_addr.s_addr=inet_addr(host);
    if(connect(fd,(struct sockaddr *)&sa,sizeof sa)<0){close(fd);return 0;}
    unsigned off=0;int chunks=0,ok=1;uint16_t seq=1000;
    while(off<len&&ok){
        unsigned n=len-off;if(n>1048576)n=1048576;uint8_t sub1[256],sub2[512],head[1024],pre[9];
        qq_writer a={sub1,0,sizeof sub1,1},b={sub2,0,sizeof sub2,1},h={head,0,sizeof head,1};
        char us[21];snprintf(us,sizeof us,"%llu",(unsigned long long)c.account.uin);
        qq_pb_uint(&a,1,1);qq_pb_bytes(&a,2,qq_string(us));qq_pb_bytes(&a,3,qq_string("PicUp.DataUp"));qq_pb_uint(&a,4,seq++);qq_pb_uint(&a,6,537214131u);qq_pb_uint(&a,7,4096);qq_pb_uint(&a,8,group?2:1);qq_pb_uint(&a,10,2052);
        uint8_t cm[16];qq_md5(data+off,n,cm);
        qq_pb_uint(&b,2,len);qq_pb_uint(&b,3,off);qq_pb_uint(&b,4,n);qq_pb_bytes(&b,6,(qq_view){ticket,tklen});qq_pb_bytes(&b,8,(qq_view){cm,16});qq_pb_bytes(&b,9,(qq_view){md5,16});
        qq_pb_bytes(&h,1,(qq_view){sub1,a.size});qq_pb_bytes(&h,2,(qq_view){sub2,b.size});
        if(!a.ok||!b.ok||!h.ok){ok=0;break;}
        pre[0]=40;pre[1]=(uint8_t)(h.size>>24);pre[2]=(uint8_t)(h.size>>16);pre[3]=(uint8_t)(h.size>>8);pre[4]=(uint8_t)h.size;pre[5]=(uint8_t)(n>>24);pre[6]=(uint8_t)(n>>16);pre[7]=(uint8_t)(n>>8);pre[8]=(uint8_t)n;
        unsigned sent=0,frame=h.size+9+n+1;uint8_t *buf=(uint8_t*)malloc(frame);if(!buf){ok=0;break;}memcpy(buf,pre,9);memcpy(buf+9,head,h.size);memcpy(buf+9+h.size,data+off,n);buf[9+h.size+n]=41;
        while(sent<frame){int r=(int)send(fd,buf+sent,frame-sent,0);if(r<=0){ok=0;break;}sent+=(unsigned)r;}
        free(buf);off+=n;chunks++;
    }
    for(int i=0;i<chunks&&ok;i++){
        uint8_t p9[9];if(!rd_exact(fd,p9,9)){ok=0;break;}unsigned hl=((unsigned)p9[1]<<24)|((unsigned)p9[2]<<16)|((unsigned)p9[3]<<8)|p9[4];if(hl==0||hl>2048){ok=0;break;}
        uint8_t *hb=(uint8_t*)malloc(hl+1);if(!hb){ok=0;break;}if(!rd_exact(fd,hb,(int)hl+1)){free(hb);ok=0;break;}
        qq_field f;uint32_t err=0;if(qq_pb_find((qq_view){hb,hl},3,&f)&&(f.type==0||f.type==5))err=(uint32_t)f.value;free(hb);if(err){qq_app_diag("HIGHWAY error=%u",err);ok=0;break;}
    }
    close(fd);return ok&&chunks>0;
}
enum qq_result qq_image_send(const qq_config *cfg,int group,const char *id,const uint8_t *data,unsigned len,unsigned w,unsigned h,unsigned type)
{
    (void)cfg;if(!data||!len||len>8*1024*1024)return QQ_TOO_LARGE;
    enum qq_result e=online();if(e)return e;
    uint64_t peer=number(id);if(!peer)return QQ_REJECTED;uint8_t md5[16];qq_md5(data,len,md5);
    uint8_t up[1024],resp[4096];uint32_t upn=0;
    if(!qq_image_up_body(group,c.account.uin,peer,md5,len,w,h,type,up,sizeof up,&upn))return QQ_TOO_LARGE;
    qq_view rv={0,0};e=uni_request(group?"ImgStore.GroupPicUp":"LongConn.OffPicUp",(qq_view){up,upn},&rv);if(e)return e;
    unsigned base=group?0:1;unsigned ofield=group?3:2;unsigned sfield=2+base,efield=4+base,ipfield=6+base,ptfield=7+base,tkfield=8+base,fdfield=9+base;
    qq_field f;if(!qq_pb_find(rv,ofield,&f)||f.type!=2){qq_app_diag("PICUP no outer field=%u len=%u",ofield,rv.size);return error(QQ_RESPONSE,"图片上传响应缺少结果");}qq_view info=f.bytes;
    uint64_t status=0,exists=0;if(qq_pb_find(info,sfield,&f)&&(f.type==0||f.type==5))status=f.value;
    if(status){snprintf(qq_last_error,sizeof qq_last_error,"图片上传被拒绝(%llu)",(unsigned long long)status);return QQ_REJECTED;}
    if(qq_pb_find(info,efield,&f)&&(f.type==0||f.type==5))exists=f.value;
    uint8_t fid[512],ticket[1024];unsigned fidlen=0,tklen=0;uint32_t ip=0,port=0;uint64_t fidnum=0;
    if(qq_pb_find(info,fdfield,&f)){if(f.type==2){fidlen=f.bytes.size;if(fidlen>sizeof fid)fidlen=sizeof fid;memcpy(fid,f.bytes.data,fidlen);}else if(f.type==0||f.type==5)fidnum=f.value;}
    if(!fidlen&&!fidnum&&fdfield!=10&&qq_pb_find(info,10,&f)){if(f.type==2&&f.bytes.size<sizeof fid){fidlen=f.bytes.size;memcpy(fid,f.bytes.data,fidlen);}else if(f.type==0||f.type==5)fidnum=f.value;}
    if(qq_pb_find(info,tkfield,&f)&&f.type==2){tklen=f.bytes.size;if(tklen>sizeof ticket)tklen=sizeof ticket;memcpy(ticket,f.bytes.data,tklen);}
    if(qq_pb_find(info,ipfield,&f)){if(f.type==0||f.type==5)ip=(uint32_t)f.value;else if(f.type==2&&f.bytes.size>=4){qq_field z;if(qq_pb_find(f.bytes,1,&z)&&(z.type==0||z.type==5))ip=(uint32_t)z.value;else ip=(uint32_t)f.bytes.data[0]|(uint32_t)f.bytes.data[1]<<8|(uint32_t)f.bytes.data[2]<<16|(uint32_t)f.bytes.data[3]<<24;}}
    if(qq_pb_find(info,ptfield,&f)){if(f.type==0||f.type==5)port=(uint32_t)f.value;else if(f.type==2&&f.bytes.size>=4){qq_field z;if(qq_pb_find(f.bytes,1,&z)&&(z.type==0||z.type==5))port=(uint32_t)z.value;else port=(uint32_t)f.bytes.data[0]|(uint32_t)f.bytes.data[1]<<8|(uint32_t)f.bytes.data[2]<<16|(uint32_t)f.bytes.data[3]<<24;}}
    if(!fidlen&&!fidnum){
        unsigned i;
        for(i=0;i+2<info.size;++i){if(info.data[i]!=0x4a)continue;unsigned j=i+1,l=0,sh=0;while(j<info.size&&sh<28){uint8_t c=info.data[j++];l|=(unsigned)(c&127)<<sh;if(!(c&128))break;sh+=7;}if(l>0&&l<=256&&j+l==info.size){fidlen=l;memcpy(fid,info.data+j,l);break;}}
        if(!fidlen)for(int k=(int)info.size-2;k>=0;--k){if(info.data[k]!=0x4a)continue;unsigned j=(unsigned)k+1,l=0,sh=0;while(j<info.size&&sh<28){uint8_t c=info.data[j++];l|=(unsigned)(c&127)<<sh;if(!(c&128))break;sh+=7;}if(l>0&&l<=256&&j+l<=info.size){fidlen=l;memcpy(fid,info.data+j,l);break;}}
    }
    {char hx[820];unsigned hn=0;static const char H[]="0123456789abcdef";for(unsigned i=0;i<info.size&&hn+2<sizeof hx;++i){hx[hn++]=H[info.data[i]>>4];hx[hn++]=H[info.data[i]&15];}hx[hn]=0;qq_app_diag("PICUP group=%d info=%u fidb=%u fidn=%llu tk=%u ip=%u port=%u",group,info.size,fidlen,(unsigned long long)fidnum,tklen,ip,port);}
    if(!fidlen&&!fidnum)return error(QQ_RESPONSE,"图片上传未返回 fileid");
    if(!exists){if(!tklen||!ip||!port)return error(QQ_RESPONSE,"图片上传通道无效");if(!highway_send(ip,port,ticket,tklen,group,md5,data,len))return error(QQ_NETWORK,"图片数据上传失败");}
    uint32_t now;h1qq_sign_clock clock;if(!utc(&now,&clock))return QQ_AUTH;uint8_t rd[4];if(!random_bytes(rd,4))return QQ_AUTH;uint32_t rnd=(uint32_t)rd[0]<<24|(uint32_t)rd[1]<<16|(uint32_t)rd[2]<<8|rd[3];uint32_t seq=++c.message_seq,n=0;
    if(!qq_image_send_body(peer,group,md5,fid,fidlen,fidnum,len,w,h,type,seq,rnd,now,c.login,sizeof c.login,&n))return QQ_TOO_LARGE;
    e=request("MessageSvc.PbSendMsg",(qq_view){c.login,n},0,&rv);if(e)return e;unsigned result=0;if(!qq_text_send_result(rv,&result,qq_last_error))return QQ_RESPONSE;if(result){snprintf(qq_last_error,sizeof qq_last_error,"图片消息发送被拒绝(%u)",result);return QQ_REJECTED;}
    char hx[33];static const char hh[]="0123456789ABCDEF";for(unsigned i=0;i<16;++i){hx[i*2]=hh[md5[i]>>4];hx[i*2+1]=hh[md5[i]&15];}hx[32]=0;
    char url[320],mark[360];if(group)snprintf(url,sizeof url,"https://gchat.qpic.cn/gchatpic_new/0/0-0-%s/0",hx);else snprintf(url,sizeof url,"https://c2cpicdw.qpic.cn/offpic_new/0/0-0-%s/0",hx);snprintf(mark,sizeof mark,"[[IMG:%s]]",url);
    qq_text_message own={0};own.sender=c.account.uin;own.recipient=own.peer=peer;own.sequence=seq;own.time=now;own.group=(unsigned)group;own.random=rnd;own.flags=QQ_MESSAGE_LOCAL|QQ_MESSAGE_RANDOM;qq_copy_text(own.text,sizeof own.text,qq_string(mark));qq_copy_text(own.sender_name,sizeof own.sender_name,qq_string(c.account.nickname));store_message(0,&own);++c.sent_acks;c.phase=8;qq_native_save_report();return QQ_OK;
}

/* ---------- voice PTT request bridge ---------- */

static int voice_pb_bytes(qq_view m,unsigned tag,qq_view *out)
{
    qq_field f;
    if(!qq_pb_find(m,tag,&f)) return 0;
    if(f.type==2){ *out=f.bytes; return 1; }
    *out=(qq_view){0,0}; return 1;
}
static int voice_pb_num(qq_view m,unsigned tag,uint64_t *out)
{
    qq_field f;
    if(!qq_pb_find(m,tag,&f)) return 0;
    if(f.type==0||f.type==5){ *out=f.value; return 1; }
    return 0;
}
/* 取回语音下载地址：群聊走 PttStore.GroupPttDown，私聊走 PttCenterSvr 下载申请。 */

uint32_t qq_last_sequence(void){return c.message_seq;}
