/* Windows host image decode: stb_image (PNG/JPEG), scaled to the QQ avatar box. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_THREAD_LOCALS
#include "stb_image.h"

int h1_image_decode_rgb565(const unsigned char *data,unsigned size,uint16_t **out,
                           unsigned *w,unsigned *h,unsigned mw,unsigned mh)
{
    if(!out||!w||!h) return -1;
    *out=0;*w=*h=0;
    if(!data||size<8||size>262144||!mw||!mh||mw>480||mh>272) return -1;
    int sw=0,sh=0,n=0;
    unsigned char *rgba=stbi_load_from_memory(data,(int)size,&sw,&sh,&n,4);
    if(!rgba||sw<=0||sh<=0) return -1;
    unsigned ow=(unsigned)sw,oh=(unsigned)sh;
    if(ow>mw){ oh=oh*mw/ow; ow=mw; if(!oh)oh=1; }
    if(oh>mh){ ow=ow*mh/oh; oh=mh; if(!ow)ow=1; }
    uint16_t *pixels=malloc((size_t)ow*oh*2);
    if(!pixels){ stbi_image_free(rgba); return -1; }
    for(unsigned y=0;y<oh;++y)for(unsigned x=0;x<ow;++x){
        unsigned sx=(unsigned)((uint64_t)x*sw/ow), sy=(unsigned)((uint64_t)y*sh/oh);
        unsigned char *p=rgba+((size_t)sy*sw+sx)*4;
        unsigned a=p[3];
        unsigned r=(p[0]*a+255u*(255u-a)+127u)/255u;
        unsigned g=(p[1]*a+255u*(255u-a)+127u)/255u;
        unsigned b=(p[2]*a+255u*(255u-a)+127u)/255u;
        pixels[y*ow+x]=(uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
    }
    stbi_image_free(rgba);
    *out=pixels;*w=ow;*h=oh;
    return 0;
}
void h1_image_free(uint16_t *p){ free(p); }
