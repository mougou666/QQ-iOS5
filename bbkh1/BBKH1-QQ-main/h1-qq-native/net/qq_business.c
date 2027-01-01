#include "qq_business.h"
void qq_app_diag(const char *, ...);
#include <string.h>
static void copy(void *d,const void *s,unsigned n){uint8_t *a=d;const uint8_t *b=s;for(unsigned i=0;i<n;++i)a[i]=b[i];}
static uint64_t pbnum(qq_view v,unsigned tag){qq_field f;return qq_pb_find(v,tag,&f)&&f.type==0?f.value:0;}
static qq_view pbbytes(qq_view v,unsigned tag){qq_field f;return qq_pb_find(v,tag,&f)&&f.type==2?f.bytes:(qq_view){0,0};}
static void pb_hex(char *out,unsigned cap,qq_view v){
    static const char hx[]="0123456789ABCDEF";unsigned n=v.size<48?v.size:48,o=0;
    for(unsigned i=0;i<n&&o+2<cap;++i){out[o++]=hx[v.data[i]>>4];out[o++]=hx[v.data[i]&15];}
    out[o]=0;
}
int qq_register_body(const qq_account *a,const uint8_t guid[16],uint32_t seq,uint8_t *out,uint32_t cap,uint32_t *size)
{
    uint8_t body[2048];qq_writer w={body,0,sizeof body,1};qq_jce_int(&w,0,(int64_t)a->uin);qq_jce_int(&w,1,7);qq_jce_int(&w,2,0);qq_jce_string(&w,3,qq_string(""));qq_jce_int(&w,4,11);
    for(unsigned i=5;i<=10;++i)qq_jce_int(&w,i,0);qq_jce_int(&w,11,25);qq_jce_int(&w,12,1);qq_jce_string(&w,13,qq_string(""));qq_jce_int(&w,14,0);qq_jce_bytes(&w,15,(qq_view){0,0});qq_jce_bytes(&w,16,(qq_view){guid,16});qq_jce_int(&w,17,2052);qq_jce_int(&w,18,0);
    qq_jce_string(&w,19,qq_string("H1"));qq_jce_string(&w,20,qq_string("H1"));qq_jce_string(&w,21,qq_string("7.1.2"));qq_jce_int(&w,22,1);qq_jce_int(&w,23,1551);qq_jce_int(&w,24,0);qq_jce_int(&w,26,0);qq_jce_int(&w,27,31806887127679168LL);qq_jce_string(&w,28,qq_string(""));qq_jce_int(&w,29,0);qq_jce_string(&w,30,qq_string("BBK"));qq_jce_string(&w,31,qq_string("android"));qq_jce_string(&w,32,qq_string(""));
    static const uint8_t b769[]={10,4,8,46,16,0,10,5,8,0x9b,2,16,0};qq_jce_bytes(&w,33,(qq_view){b769,sizeof b769});qq_jce_int(&w,34,0);qq_jce_bytes(&w,35,(qq_view){0,0});qq_jce_int(&w,36,0);qq_jce_int(&w,38,0);qq_jce_int(&w,39,0);
    qq_writer packet={out,0,cap,1};if(!w.ok||!qq_jce_request(&packet,seq,"PushService","SvcReqRegister","SvcReqRegister",(qq_view){body,w.size},0))return 0;*size=packet.size;return 1;
}
int qq_register_result(qq_view data,char error[256])
{
    error[0]=0;qq_view payload;qq_jce_field code,message;
    if(!qq_jce_payload(data,"SvcRespRegister",&payload)||!qq_jce_find(payload,2,&code)||(code.type>3&&code.type!=12))return 0;
    if(qq_jce_find(payload,3,&message)){if(message.type!=6&&message.type!=7)return 0;qq_copy_text(error,256,message.bytes);if(message.bytes.size)return -1;}return code.value?-1:1;
}
int qq_contacts_body(uint64_t uin,int group,unsigned start,qq_view cookie,uint32_t seq,uint8_t *out,uint32_t cap,uint32_t *size)
{
    uint8_t body[2048];qq_writer w={body,0,sizeof body,1};const char *function,*key;
    if(group){
        qq_jce_int(&w,0,(int64_t)uin);qq_jce_int(&w,1,1);qq_jce_bytes(&w,2,cookie);qq_jce_head(&w,3,9);qq_jce_int(&w,0,0);qq_jce_int(&w,4,1);qq_jce_int(&w,5,7);qq_jce_int(&w,6,0);qq_jce_int(&w,7,1);qq_jce_int(&w,8,1);function=key="GetTroopListReqV2Simplify";
    }else{
        if(start>32767)return 0;qq_jce_int(&w,0,3);qq_jce_int(&w,1,start?1:0);qq_jce_int(&w,2,(int64_t)uin);qq_jce_int(&w,3,start);qq_jce_int(&w,4,100);
        qq_jce_int(&w,5,0);qq_jce_int(&w,6,1);qq_jce_int(&w,7,0);qq_jce_int(&w,8,127);qq_jce_int(&w,9,0);qq_jce_int(&w,10,1);qq_jce_int(&w,11,27);qq_jce_head(&w,12,9);qq_jce_int(&w,0,0);for(unsigned i=13;i<=15;++i)qq_jce_int(&w,i,0);
        uint8_t d50[64];qq_writer pb={d50,0,sizeof d50,1};qq_pb_uint(&pb,1,1002);qq_pb_uint(&pb,91001,1);qq_pb_uint(&pb,101001,1);qq_pb_uint(&pb,151001,1);qq_pb_uint(&pb,181001,1);qq_jce_bytes(&w,16,(qq_view){d50,pb.size});qq_jce_bytes(&w,17,(qq_view){0,0});qq_jce_head(&w,18,9);qq_jce_int(&w,0,3);for(unsigned i=13580;i<=13582;++i)qq_jce_int(&w,0,i);function="GetFriendListReq";key="FL";
    }
    qq_writer packet={out,0,cap,1};if(!w.ok||!qq_jce_request(&packet,seq,"mqq.IMService.FriendListServiceServantObj",function,key,(qq_view){body,w.size},group?0:3))return 0;*size=packet.size;return 1;
}
int qq_contacts_result(qq_view data,int group,qq_contact_list *list)
{
    qq_view payload;qq_jce_field fields,field;int got;
    got=qq_jce_payload(data,group?"GetTroopListRespV2":"FLRESP",&payload);
    if(!got&&group){qq_app_diag("PARSE group key fallback first size=%u",data.size);got=qq_jce_payload(data,0,&payload);}
    if(!got){qq_app_diag("PARSE payload missing key=%s size=%u",group?"GetTroopListRespV2":"FLRESP",data.size);return 0;}
    if(!qq_jce_find(payload,group?5:7,&fields)){qq_app_diag("PARSE list field missing field=%d size=%u",group?5:7,payload.size);return 0;}
    if(fields.type!=9){qq_app_diag("PARSE list type=%d field=%d",fields.type,group?5:7);return 0;}
    if(!group&&qq_jce_find(payload,5,&field)&&field.value>=0)list->total=(unsigned)field.value;
    list->cookie_size=0;if(group&&qq_jce_find(payload,4,&field)){if(field.type!=13||field.bytes.size>sizeof list->cookie)return 0;list->cookie_size=field.bytes.size;copy(list->cookie,field.bytes.data,field.bytes.size);}
    if(!group&&qq_jce_find(payload,14,&field)){
        if(field.type!=9)return 0;qq_reader groups={field.bytes.data,field.bytes.size,0,1};
        for(unsigned i=0;i<field.count;++i){qq_jce_field item,id,name,n;unsigned category;
            if(!qq_jce_next(&groups,&item)||item.type!=10||!qq_jce_find(item.bytes,0,&id)||(id.type>3&&id.type!=12)||id.value < -128||id.value>255||!qq_jce_find(item.bytes,1,&name)||(name.type!=6&&name.type!=7))return 0;
            category=(uint8_t)id.value;unsigned k=0;while(k<list->category_count&&list->categories[k].id!=category)++k;
            if(k==list->category_count){if(k>=QQ_CATEGORIES_MAX)return 0;++list->category_count;}
            qq_category *out=&list->categories[k];out->id=category;qq_copy_text(out->name,sizeof out->name,name.bytes);
            if(qq_jce_find(item.bytes,2,&n)&&n.value>=0)out->count=(unsigned)n.value;
            if(qq_jce_find(item.bytes,3,&n)&&n.value>=0)out->online=(unsigned)n.value;
        }if(!groups.ok)return 0;
    }
    qq_reader r={fields.bytes.data,fields.bytes.size,0,1};for(unsigned i=0;i<fields.count;++i){
        qq_jce_field item,id,name;if(!qq_jce_next(&r,&item)||item.type!=10||!qq_jce_find(item.bytes,group?1:0,&id)||(id.type>3&&id.type!=12)||id.value<=0)return 0;
        qq_view text={0,0};if(qq_jce_find(item.bytes,group?4:3,&name)&&(name.type==6||name.type==7))text=name.bytes;
        if(!group&&!text.size&&qq_jce_find(item.bytes,14,&name)&&(name.type==6||name.type==7))text=name.bytes;
        unsigned category=0,admin=0;uint64_t owner=0;qq_view nick={0,0};
        if(!group&&qq_jce_find(item.bytes,1,&name)){if((name.type>3&&name.type!=12)||name.value < -128||name.value>255)return 0;category=(uint8_t)name.value;}
        if(!group&&qq_jce_find(item.bytes,14,&name)&&(name.type==6||name.type==7))nick=name.bytes;
        if(group&&qq_jce_find(item.bytes,23,&name)){if((name.type>3&&name.type!=12)||name.value<0)return 0;owner=(uint64_t)name.value;}
        if(group&&qq_jce_find(item.bytes,11,&name)){if(name.type<=3||name.type==12)admin=name.value?1:0;}
        if(list->count>=QQ_PEOPLE_MAX){list->truncated=1;continue;}qq_contact *out=&list->items[list->count++];out->id=(uint64_t)id.value;out->owner=owner;out->category=category;out->admin=admin;qq_copy_text(out->name,sizeof out->name,text);qq_copy_text(out->nick,sizeof out->nick,nick);
    }
    if(group)list->total=list->count;return r.ok;
}
static unsigned cookie_make(uint32_t now,uint8_t out[64])
{qq_writer w={out,0,64,1};qq_pb_uint(&w,2,now);qq_pb_uint(&w,3,758330138);qq_pb_uint(&w,4,2480149246u);qq_pb_uint(&w,5,1167238020);qq_pb_uint(&w,11,3913056418u);qq_pb_uint(&w,12,0x1d);return w.size;}
int qq_text_send_body(uint64_t peer,int group,qq_view text,uint64_t at_uin,qq_view at_name,uint32_t seq,uint32_t random,uint32_t now,uint8_t *out,uint32_t cap,uint32_t *size)
{
    if(!peer||!text.size||text.size>384)return 0;uint8_t a[1400],b[1600],c[1800],route[32],content[32],cookie[64];
    if(at_uin){
        if(!group||!at_name.size||at_name.size>60)return 0;
        uint8_t disp[128],attr[16],eb[160];unsigned dn=0;
        disp[dn++]='@';for(unsigned i=0;i<at_name.size&&dn<120;i++){uint8_t ch=at_name.data[i];if((ch&0xc0)!=0x80)++dn;}
        /* dn 现在是字符数（含@），下面重新拼 UTF-8 字节 */
        dn=0;disp[dn++]='@';for(unsigned i=0;i<at_name.size&&dn<118;i++)disp[dn++]=at_name.data[i];
        unsigned chars=0;for(unsigned i=0;i<dn;i++)if((disp[i]&0xc0)!=0x80)++chars;
        memset(attr,0,sizeof attr);attr[0]=0;attr[1]=1;attr[5]=(uint8_t)chars;attr[6]=0;attr[7]=(uint8_t)(at_uin>>24);attr[8]=(uint8_t)(at_uin>>16);attr[9]=(uint8_t)(at_uin>>8);attr[10]=(uint8_t)at_uin;
        qq_writer at1={eb,0,sizeof eb,1};qq_pb_bytes(&at1,1,(qq_view){disp,dn});qq_pb_bytes(&at1,3,(qq_view){attr,13});
        qq_writer t={a,0,sizeof a,1};qq_pb_bytes(&t,1,text);qq_writer elem={b,0,sizeof b,1};qq_pb_bytes(&elem,1,(qq_view){a,t.size});
        qq_writer rich={a,0,sizeof a,1};qq_pb_bytes(&rich,2,(qq_view){eb,at1.size});qq_pb_bytes(&rich,2,(qq_view){b,elem.size});
        qq_writer head={content,0,sizeof content,1};qq_pb_uint(&head,1,1);qq_pb_uint(&head,2,0);qq_pb_uint(&head,3,0);
        qq_writer body={c,0,sizeof c,1};qq_pb_bytes(&body,1,(qq_view){a,rich.size});
        qq_writer w={out,0,cap,1};
        uint8_t tb[32];qq_writer tar={tb,0,sizeof tb,1};qq_pb_uint(&tar,1,peer);
        qq_writer routing={route,0,sizeof route,1};qq_pb_bytes(&routing,2,(qq_view){tb,tar.size});
        qq_pb_bytes(&w,1,(qq_view){route,routing.size});qq_pb_bytes(&w,2,(qq_view){content,head.size});qq_pb_bytes(&w,3,(qq_view){c,body.size});qq_pb_uint(&w,4,seq);qq_pb_uint(&w,5,random);qq_pb_uint(&w,8,1);
        if(!w.ok||!head.ok||!routing.ok||!body.ok||!rich.ok||!elem.ok||!t.ok||!at1.ok||!tar.ok)return 0;*size=w.size;return 1;
    }
    qq_writer target={a,0,sizeof a,1};qq_pb_uint(&target,1,peer);qq_writer routing={route,0,sizeof route,1};qq_pb_bytes(&routing,group?2:1,(qq_view){a,target.size});
    qq_writer head={content,0,sizeof content,1};qq_pb_uint(&head,1,1);qq_pb_uint(&head,2,0);qq_pb_uint(&head,3,0);
    qq_writer t={a,0,sizeof a,1};qq_pb_bytes(&t,1,text);qq_writer elem={b,0,sizeof b,1};qq_pb_bytes(&elem,1,(qq_view){a,t.size});qq_writer rich={a,0,sizeof a,1};qq_pb_bytes(&rich,2,(qq_view){b,elem.size});qq_writer body={c,0,sizeof c,1};qq_pb_bytes(&body,1,(qq_view){a,rich.size});
    qq_writer w={out,0,cap,1};qq_pb_bytes(&w,1,(qq_view){route,routing.size});qq_pb_bytes(&w,2,(qq_view){content,head.size});qq_pb_bytes(&w,3,(qq_view){c,body.size});qq_pb_uint(&w,4,seq);qq_pb_uint(&w,5,random);unsigned n=group?0:cookie_make(now,cookie);qq_pb_bytes(&w,6,(qq_view){cookie,n});if(group)qq_pb_uint(&w,8,1);
    if(!w.ok||!head.ok||!routing.ok||!body.ok||!rich.ok||!elem.ok||!t.ok)return 0;*size=w.size;return 1;
}
int qq_text_send_result(qq_view data,unsigned *result,char error[256])
{
    qq_reader r={data.data,data.size,0,1};qq_field f;*result=0;error[0]=0;while(qq_pb_next(&r,&f)){if(f.tag==1){if(f.type!=0||f.value>UINT32_MAX)return 0;*result=(unsigned)f.value;}else if(f.tag==2){if(f.type!=2)return 0;qq_copy_text(error,256,f.bytes);}}return r.ok;
}
int qq_get_messages_body(qq_view cookie,unsigned flag,uint32_t now,uint8_t *out,uint32_t cap,uint32_t *size)
{
    uint8_t generated[64];if(!cookie.size){cookie=(qq_view){generated,cookie_make(now,generated)};}
    qq_writer w={out,0,cap,1};qq_pb_uint(&w,1,flag);qq_pb_bytes(&w,2,cookie);qq_pb_uint(&w,3,0);qq_pb_uint(&w,4,20);qq_pb_uint(&w,5,3);qq_pb_uint(&w,6,1);qq_pb_uint(&w,7,1);qq_pb_uint(&w,9,1);if(!w.ok)return 0;*size=w.size;return 1;
}
int qq_message_reconcile(qq_text_message *old,const qq_text_message *message,uint64_t self)
{
        if(old->peer!=message->peer||old->group!=message->group||old->sender!=message->sender)return 0;
        int both_random=(old->flags&message->flags&QQ_MESSAGE_RANDOM)!=0;
        int oldimg=!strncmp(old->text,"[[IMG:",6),newimg=!strncmp(message->text,"[[IMG:",6);
        int localimg=oldimg&&newimg&&(old->flags&QQ_MESSAGE_LOCAL)&&!(message->flags&QQ_MESSAGE_LOCAL);
        if(!localimg&&((old->uid&&old->uid==message->uid)||(!old->uid&&!message->uid&&old->sequence==message->sequence&&old->time==message->time&&(!both_random||old->random==message->random))))return 1;
        if(old->sender!=self||!((old->flags^message->flags)&QQ_MESSAGE_LOCAL))return 0;
        uint32_t distance=old->time>message->time?old->time-message->time:message->time-old->time;
        int echo_bad=!message->text[0]||!strcmp(message->text,"[非文字消息]");
        int same_echo=both_random?old->random==message->random:(old->sequence&&old->sequence==message->sequence);
        if(echo_bad&&same_echo&&distance<=120){
            char keep[sizeof old->text];memcpy(keep,old->text,sizeof keep);
            char keep_name[sizeof old->sender_name];memcpy(keep_name,old->sender_name,sizeof keep_name);
            uint32_t saved_random=old->random,saved_flags=old->flags;*old=*message;
            memcpy(old->text,keep,sizeof keep);memcpy(old->sender_name,keep_name,sizeof keep_name);
            if(!(old->flags&QQ_MESSAGE_RANDOM)&&(saved_flags&QQ_MESSAGE_RANDOM)){old->random=saved_random;old->flags|=QQ_MESSAGE_RANDOM;}
            return 2;
        }
        if((strcmp(old->text,message->text)&&!(oldimg&&newimg))||!(both_random?old->random==message->random:!old->group&&old->sequence==message->sequence&&distance<=120))return 0;
        /* A server echo may arrive either before or after the successful ACK. */
        if(old->flags&QQ_MESSAGE_LOCAL){uint32_t saved_random=old->random,saved_flags=old->flags;*old=*message;
            if(!(old->flags&QQ_MESSAGE_RANDOM)&&(saved_flags&QQ_MESSAGE_RANDOM)){old->random=saved_random;old->flags|=QQ_MESSAGE_RANDOM;}return 2;}
    return 1;
}
int qq_text_message_parse(qq_view message,uint64_t self,unsigned group,qq_text_message *out)
{
    *out=(qq_text_message){0};qq_view head=pbbytes(message,1),body=pbbytes(message,3),rich=pbbytes(body,1);if(!head.size||!rich.size)return 0;
    out->sender=pbnum(head,1);out->recipient=pbnum(head,2);out->sequence=(uint32_t)pbnum(head,5);out->time=(uint32_t)pbnum(head,6);out->uid=pbnum(head,7);out->group=group;
    qq_field random;if(qq_pb_find(pbbytes(rich,1),3,&random)&&random.type==0){out->random=(uint32_t)random.value;out->flags|=QQ_MESSAGE_RANDOM;}
    if(group){qq_view info=pbbytes(head,9);out->peer=pbnum(info,1);qq_copy_text(out->sender_name,sizeof out->sender_name,pbbytes(info,4));}else out->peer=out->sender==self?out->recipient:out->sender;
    if(!out->sender_name[0])qq_copy_text(out->sender_name,sizeof out->sender_name,pbbytes(head,14));
    qq_view pttv=pbbytes(rich,4);if(pttv.size&&!out->text[0])qq_copy_text(out->text,sizeof out->text,qq_string("[语音]"));
    qq_reader r={rich.data,rich.size,0,1};qq_field f;unsigned used=out->text[0]?(unsigned)strlen(out->text):0,nontext=0;
    while(qq_pb_next(&r,&f))if(f.tag==2&&f.type==2){
        if(pbbytes(f.bytes,45).size)continue;
        qq_view text=pbbytes(f.bytes,1),str=pbbytes(text,1);
        if(str.size){
            unsigned room=sizeof out->text-1-used,n=str.size;if(n>room)n=room;while(n<str.size&&n&&(str.data[n]&0xc0)==0x80)--n;
            copy(out->text+used,str.data,n);used+=n;out->text[used]=0;
            continue;
        }
        qq_view img=pbbytes(f.bytes,4);int gimg=0;
        if(!img.size){img=pbbytes(f.bytes,8);gimg=1;}
        if(!img.size){img=pbbytes(f.bytes,14);gimg=1;}
        if(img.size){
            char url[360]={0};char md5[33]={0};unsigned mi=0;qq_view m5=pbbytes(img,gimg?13:7);
            if(m5.size==16){static const char hx[]="0123456789ABCDEF";for(unsigned i=0;i<16;++i){md5[mi++]=hx[m5.data[i]>>4];md5[mi++]=hx[m5.data[i]&15];}md5[mi]=0;}
            if(gimg||group){
                qq_view path=pbbytes(img,16);
                if(path.size&&path.size<300){unsigned n=path.size;copy(url,"https://gchat.qpic.cn",21);copy(url+21,path.data,n);url[21+n]=0;}
                else if(md5[0])qq_copy_text(url,sizeof url,qq_string("https://gchat.qpic.cn/gchatpic_new/0/0-0-"));
                if(!path.size&&md5[0]){unsigned n=strlen(url);snprintf(url+n,sizeof url-n,"%s/0",md5);}
            }else{
                qq_view path=pbbytes(img,15);
                if(path.size&&path.size<300){unsigned n=path.size;copy(url,"https://c2cpicdw.qpic.cn",24);copy(url+24,path.data,n);url[24+n]=0;}
                else{
                    qq_field fid;if(qq_pb_find(img,10,&fid)&&(fid.type==2||fid.type==0)){
                        if(fid.type==2&&fid.bytes.size<200)snprintf(url,sizeof url,"https://c2cpicdw.qpic.cn/offpic_new/0/%.*s/0",(int)fid.bytes.size,fid.bytes.data);
                        else if(fid.type==0)snprintf(url,sizeof url,"https://c2cpicdw.qpic.cn/offpic_new/0/%llu/0",(unsigned long long)fid.value);
                    }
                }
            }
            if(url[0]){char mark[400];int m=snprintf(mark,sizeof mark,"[[IMG:%s]]",url);if(m>0&&used+(unsigned)m<sizeof out->text){copy(out->text+used,mark,(unsigned)m);used+=(unsigned)m;out->text[used]=0;}}
            else nontext=1;
            continue;
        }
        {
            const char *tok=0;
            if(pbbytes(f.bytes,6).size)tok="[动画表情]";
            else if(pbbytes(f.bytes,2).size)tok="[表情]";
            else if(pbbytes(f.bytes,5).size)tok="[语音]";
            if(tok){unsigned n=(unsigned)strlen(tok);if(used+n<sizeof out->text){copy(out->text+used,tok,n);used+=n;out->text[used]=0;}continue;}
        }
        nontext=1;
    }
    if(!used&&nontext)qq_copy_text(out->text,sizeof out->text,qq_string("[非文字消息]"));
    return r.ok&&out->sender&&out->peer&&out->text[0];
}
int qq_get_messages_result(qq_view data,uint64_t self,uint8_t cookie[1024],unsigned *cookie_size,unsigned *flag,qq_message_sink sink,void *context)
{
    qq_reader r={data.data,data.size,0,1};qq_field f;unsigned result=0;while(qq_pb_next(&r,&f)){
        if(f.tag==1){if(f.type!=0)return 0;result=(unsigned)f.value;}
        else if(f.tag==3){if(f.type!=2||f.bytes.size>1024)return 0;copy(cookie,f.bytes.data,f.bytes.size);*cookie_size=f.bytes.size;}
        else if(f.tag==4){if(f.type!=0||f.value>2)return 0;*flag=(unsigned)f.value;}
        else if(f.tag==5&&f.type==2){qq_reader pair={f.bytes.data,f.bytes.size,0,1};qq_field msg;
            while(qq_pb_next(&pair,&msg))if(msg.tag==4&&msg.type==2){qq_text_message parsed;qq_view mh=pbbytes(msg.bytes,1);unsigned mg=pbbytes(mh,9).size?1:0;if(qq_text_message_parse(msg.bytes,self,mg,&parsed)&&sink(context,&parsed))return 0;}if(!pair.ok)return 0;}
    }return r.ok&&!result;
}
int qq_delete_messages_body(qq_view data,uint8_t *out,uint32_t cap,uint32_t *size)
{
    qq_writer w={out,0,cap,1};qq_reader r={data.data,data.size,0,1};qq_field f;
    while(qq_pb_next(&r,&f))if(f.tag==5&&f.type==2){qq_reader pair={f.bytes.data,f.bytes.size,0,1};qq_field message;
        while(qq_pb_next(&pair,&message))if(message.tag==4&&message.type==2){qq_view head=pbbytes(message.bytes,1);uint64_t from=pbnum(head,1),to=pbnum(head,2);if(!from||!to)continue;
            uint8_t item[96];qq_writer i={item,0,sizeof item,1};qq_pb_uint(&i,1,from);qq_pb_uint(&i,2,to);qq_pb_uint(&i,3,pbnum(head,3));qq_pb_uint(&i,4,pbnum(head,5));qq_pb_uint(&i,5,pbnum(head,7));if(!i.ok)return 0;qq_pb_bytes(&w,1,(qq_view){item,i.size});}if(!pair.ok)return 0;
    }
    if(!w.ok||!r.ok)return 0;*size=w.size;return 1;
}

/* ---------- image send ---------- */
void qq_md5(const uint8_t *data, unsigned long len, uint8_t out[16])
{
    static const uint32_t K[64]={
        0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
        0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
        0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
        0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
        0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
        0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
        0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
        0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u};
    static const uint8_t R[64]={7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
    uint32_t a0=0x67452301u,b0=0xefcdab89u,c0=0x98badcfeu,d0=0x10325476u;
    unsigned long padded=(len+9+63)&~63UL;
    uint8_t *buf=(uint8_t*)malloc(padded);
    if(!buf)return;
    if(len)memcpy(buf,data,len);
    buf[len]=0x80;
    memset(buf+len+1,0,padded-len-1-8);
    uint64_t bits=(uint64_t)len*8;
    for(unsigned i=0;i<8;++i)buf[padded-8+i]=(uint8_t)(bits>>(8*i));
    for(unsigned long off=0;off<padded;off+=64){
        uint32_t M[16];unsigned i;
        for(i=0;i<16;++i){uint8_t *q=buf+off+i*4;M[i]=(uint32_t)q[0]|((uint32_t)q[1]<<8)|((uint32_t)q[2]<<16)|((uint32_t)q[3]<<24);}
        uint32_t A=a0,B=b0,C=c0,D=d0;
        for(i=0;i<64;++i){
            uint32_t F,g;
            if(i<16){F=(B&C)|((~B)&D);g=i;}
            else if(i<32){F=(D&B)|((~D)&C);g=(5*i+1)&15;}
            else if(i<48){F=B^C^D;g=(3*i+5)&15;}
            else{F=C^(B|(~D));g=(7*i)&15;}
            uint32_t x=A+F+K[i]+M[g];uint32_t tmp=D;D=C;C=B;
            B=B+((x<<R[i])|(x>>(32-R[i])));A=tmp;
        }
        a0+=A;b0+=B;c0+=C;d0+=D;
    }
    free(buf);
    uint32_t v[4]={a0,b0,c0,d0};
    for(unsigned i=0;i<4;++i){out[i*4]=(uint8_t)v[i];out[i*4+1]=(uint8_t)(v[i]>>8);out[i*4+2]=(uint8_t)(v[i]>>16);out[i*4+3]=(uint8_t)(v[i]>>24);}
}

int qq_image_up_body(int group,uint64_t self,uint64_t peer,const uint8_t md5[16],uint32_t size,uint32_t w,uint32_t h,uint32_t type,uint8_t *out,uint32_t cap,uint32_t *sz)
{
    uint8_t info[512],body[1024];qq_writer f={info,0,sizeof info,1};
    char hx[33];static const char hh[]="0123456789abcdef";for(unsigned i=0;i<16;++i){hx[i*2]=hh[md5[i]>>4];hx[i*2+1]=hh[md5[i]&15];}hx[32]=0;
    if(group){
        qq_pb_uint(&f,1,peer);qq_pb_uint(&f,2,self);qq_pb_uint(&f,3,0);qq_pb_bytes(&f,4,(qq_view){md5,16});qq_pb_uint(&f,5,size);qq_pb_bytes(&f,6,qq_string(hx));
        qq_pb_uint(&f,7,5);qq_pb_uint(&f,8,9);qq_pb_uint(&f,9,1);qq_pb_uint(&f,10,w);qq_pb_uint(&f,11,h);qq_pb_uint(&f,12,type);qq_pb_bytes(&f,13,qq_string("8.9.68"));qq_pb_uint(&f,14,0);qq_pb_uint(&f,15,1052);qq_pb_uint(&f,16,0);qq_pb_uint(&f,18,0);qq_pb_uint(&f,19,0);
        qq_writer ww={body,0,sizeof body,1};qq_pb_uint(&ww,1,3);qq_pb_uint(&ww,2,1);qq_pb_bytes(&ww,3,(qq_view){info,f.size});
        if(!f.ok||!ww.ok)return 0;uint32_t n=ww.size;if(n>cap)return 0;memcpy(out,body,n);*sz=n;return 1;
    }else{
        qq_pb_uint(&f,1,self);qq_pb_uint(&f,2,peer);qq_pb_uint(&f,3,0);qq_pb_bytes(&f,4,(qq_view){md5,16});qq_pb_uint(&f,5,size);qq_pb_bytes(&f,6,qq_string(hx));
        qq_pb_uint(&f,7,5);qq_pb_uint(&f,8,9);qq_pb_uint(&f,9,0);qq_pb_uint(&f,10,0);qq_pb_uint(&f,11,0);qq_pb_uint(&f,12,1);qq_pb_uint(&f,13,0);qq_pb_uint(&f,14,w);qq_pb_uint(&f,15,h);qq_pb_uint(&f,16,type);qq_pb_bytes(&f,17,qq_string("8.9.68"));qq_pb_uint(&f,22,0);
        qq_writer ww={body,0,sizeof body,1};qq_pb_uint(&ww,1,1);qq_pb_bytes(&ww,2,(qq_view){info,f.size});
        if(!f.ok||!ww.ok)return 0;uint32_t n=ww.size;if(n>cap)return 0;memcpy(out,body,n);*sz=n;return 1;
    }
}

int qq_image_send_body(uint64_t peer,int group,const uint8_t md5[16],const uint8_t *fid,unsigned fidlen,uint64_t fidnum,uint32_t size,uint32_t w,uint32_t h,uint32_t type,uint32_t seq,uint32_t random,uint32_t now,uint8_t *out,uint32_t cap,uint32_t *sz)
{
    uint8_t img[700],wrap[720],rich[760],body[820],a[64],b[64],c[128],route[32],content[32],cookie[64];char hx[33];static const char hh[]="0123456789abcdef";
    for(unsigned i=0;i<16;++i){hx[i*2]=hh[md5[i]>>4];hx[i*2+1]=hh[md5[i]&15];}hx[32]=0;
    qq_writer im={img,0,sizeof img,1};
    if(group){
        char fn[40];snprintf(fn,sizeof fn,"%s.gif",hx);
        qq_pb_bytes(&im,2,qq_string(fn));if(fidnum)qq_pb_uint(&im,7,fidnum);else qq_pb_bytes(&im,7,(qq_view){fid,fidlen});qq_pb_uint(&im,8,0);qq_pb_uint(&im,9,0);qq_pb_uint(&im,10,66);qq_pb_uint(&im,12,1);qq_pb_bytes(&im,13,(qq_view){md5,16});qq_pb_uint(&im,20,type);qq_pb_uint(&im,22,w);qq_pb_uint(&im,23,h);qq_pb_uint(&im,24,200);qq_pb_uint(&im,25,size);qq_pb_uint(&im,26,0);qq_pb_uint(&im,29,0);qq_pb_uint(&im,30,0);
        uint8_t af[8];qq_writer aw={af,0,sizeof af,1};qq_pb_uint(&aw,1,0);qq_pb_bytes(&im,34,(qq_view){af,aw.size});
    }else{
        qq_pb_bytes(&im,1,qq_string(hx));qq_pb_uint(&im,2,size);if(fidnum)qq_pb_uint(&im,3,fidnum);else qq_pb_bytes(&im,3,(qq_view){fid,fidlen});qq_pb_uint(&im,5,type);qq_pb_bytes(&im,7,(qq_view){md5,16});qq_pb_uint(&im,8,h);qq_pb_uint(&im,9,w);if(fidnum)qq_pb_uint(&im,10,fidnum);else qq_pb_bytes(&im,10,(qq_view){fid,fidlen});qq_pb_uint(&im,13,0);qq_pb_uint(&im,16,0);qq_pb_uint(&im,24,0);qq_pb_uint(&im,25,0);
        uint8_t af[8];qq_writer aw={af,0,sizeof af,1};qq_pb_uint(&aw,1,0);qq_pb_bytes(&im,29,(qq_view){af,aw.size});
    }
    qq_writer wr={wrap,0,sizeof wrap,1};qq_pb_bytes(&wr,group?8:4,(qq_view){img,im.size});
    qq_writer ri={rich,0,sizeof rich,1};qq_pb_bytes(&ri,2,(qq_view){wrap,wr.size});
    qq_writer bd={body,0,sizeof body,1};qq_pb_bytes(&bd,1,(qq_view){rich,ri.size});
    qq_writer target={a,0,sizeof a,1};qq_pb_uint(&target,1,peer);qq_writer routing={route,0,sizeof route,1};qq_pb_bytes(&routing,group?2:1,(qq_view){a,target.size});
    qq_writer head={content,0,sizeof content,1};qq_pb_uint(&head,1,1);qq_pb_uint(&head,2,0);qq_pb_uint(&head,3,0);
    qq_writer ww={out,0,cap,1};qq_pb_bytes(&ww,1,(qq_view){route,routing.size});qq_pb_bytes(&ww,2,(qq_view){content,head.size});qq_pb_bytes(&ww,3,(qq_view){body,bd.size});qq_pb_uint(&ww,4,seq);qq_pb_uint(&ww,5,random);unsigned n=group?0:cookie_make(now,cookie);qq_pb_bytes(&ww,6,(qq_view){cookie,n});if(group)qq_pb_uint(&ww,8,1);
    if(!im.ok||!wr.ok||!ri.ok||!bd.ok||!routing.ok||!head.ok||!ww.ok)return 0;*sz=ww.size;return 1;
}
