/* RC95 WINLOAD boot resource rendering. No firmware mode changes or timers. */
#include "rc95ldrwinload.h"
#include "rc95ldrbgfx.h"
#include <stddef.h>
#include <string.h>

/* Bounded PE resource lookup in an already mapped resource-only image. */
static uint32_t Br32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) |
           ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static uint32_t Br16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8);
}
static int BrRange(size_t n, uint32_t off, size_t len)
{
    return off <= n && len <= n-off;
}
static int BrFind(const uint8_t *r, size_t n, uint32_t dir,
                  uint32_t id, const char *name, uint32_t *value)
{
    uint32_t count,i,k,v,j,len;
    if (!BrRange(n,dir,16)) return 0;
    count=Br16(r+dir+12)+Br16(r+dir+14);
    if (!BrRange(n,dir+16,(size_t)count*8)) return 0;
    for(i=0;i<count;i++) {
        k=Br32(r+dir+16+i*8); v=Br32(r+dir+20+i*8);
        if (!name) { if(k!=id) continue; }
        else {
            if (!(k&0x80000000u)) continue;
            k&=0x7fffffffu;
            if (!BrRange(n,k,2)) return 0;
            len=Br16(r+k);
            if(len!=strlen(name)||!BrRange(n,k+2,len*2u)) continue;
            for(j=0;j<len;j++) if(Br16(r+k+2+j*2)!=(uint8_t)name[j]) break;
            if(j!=len) continue;
        }
        *value=v; return 1;
    }
    return 0;
}
static const uint8_t *BrResource(const uint8_t *image,size_t size,
                                 uint32_t id,const char *name,uint32_t *length)
{
    uint32_t pe,opt,dd,rva,n,a,b,c,magic;
    const uint8_t *r;
    if(size<64||Br16(image)!=0x5a4d) return NULL;
    pe=Br32(image+60);
    if(!BrRange(size,pe,24)||Br32(image+pe)!=0x4550) return NULL;
    opt=pe+24;
    if(!BrRange(size,opt,2)) return NULL;
    magic=Br16(image+opt);
    if(magic!=0x10b&&magic!=0x20b) return NULL;
    dd=magic==0x10b?96:112;
    if(Br16(image+pe+20)<dd+24||!BrRange(size,opt,dd+24)||
       Br32(image+opt+dd-4)<3) return NULL;
    rva=Br32(image+opt+dd+16); n=Br32(image+opt+dd+20);
    if(!rva||!BrRange(size,rva,n)) return NULL;
    r=image+rva;
    if(!BrFind(r,n,0,10,NULL,&a)||!(a&0x80000000u)||
       !BrFind(r,n,a&0x7fffffffu,id,name,&b)||!(b&0x80000000u)||
       !BrFind(r,n,b&0x7fffffffu,0,NULL,&c)||(c&0x80000000u)||
       !BrRange(n,c,16)) return NULL;
    a=Br32(r+c); b=Br32(r+c+4);
    if(!BrRange(size,a,b)) return NULL;
    *length=b; return image+a;
}
typedef RC95LDR_BOOT_BITMAP BR_BITMAP;

static RC95LDR_STATUS BrOwner(const void *base,size_t size)
{
    static const uint8_t owner[16]={0x95,0x43,0x41,0x54,0x56,0x2d,0x52,0x43,0x39,0x35,0x2d,0x4f,0x53,0,0,1};
    const uint8_t *m;
    uint32_t n,crc=0xffffffffu,i,j;
    if(!base||size>UINT32_MAX) return Rc95LdrInvalidParameter;
    m=BrResource(base,size,0x95,NULL,&n);
    if(!m||n!=36||Br32(m)!=0x35394352||Br32(m+4)!=1||
       Br32(m+8)!=36||Br32(m+12)!=36||memcmp(m+16,owner,16))
        return Rc95LdrCorruptData;
    for(i=0;i<32;i++){crc^=m[i];for(j=0;j<8;j++)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}
    if((crc^0xffffffffu)!=Br32(m+32)) return Rc95LdrCorruptData;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS BrDecode(const uint8_t *bmp,uint32_t n,
    const RC95LDR_BGFX_FRAMEBUFFER *f,BR_BITMAP *b)
{
    uint32_t w,h,bpp,off;
    uint64_t row;
    int top;
    if(!bmp||n<54||Br16(bmp)!=0x4d42||Br32(bmp+14)<40||
       !BrRange(n,14,Br32(bmp+14))||Br16(bmp+26)!=1||Br32(bmp+30)!=0)
        return Rc95LdrCorruptData;
    w=Br32(bmp+18); h=Br32(bmp+22); top=(h&0x80000000u)!=0;
    if(top) h=0u-h;
    bpp=Br16(bmp+28); off=Br32(bmp+10);
    if(!w||!h||w>f->Width||h>f->Height||(bpp!=24&&bpp!=32)||
       off<14u+Br32(bmp+14)) return Rc95LdrUnsupported;
    row=((uint64_t)w*(bpp/8)+3u)&~(uint64_t)3;
    if(row>UINT32_MAX||off>n||row>(n-off)/h) return Rc95LdrCorruptData;
    b->Pixels=bmp+off; b->Width=w; b->Height=h;
    b->Stride=(uint32_t)row; b->BytesPerPixel=bpp/8; b->TopDown=top;
    return Rc95LdrSuccess;
}

static RC95LDR_STATUS BrDraw(const RC95LDR_BGFX_FRAMEBUFFER *f,const BR_BITMAP *b,
                   uint32_t dx,uint32_t dy)
{
    uint32_t x,y,pixel;
    const uint8_t *src;
    if (!b || !b->Pixels || !b->Width || !b->Height ||
        (b->BytesPerPixel != 3 && b->BytesPerPixel != 4) ||
        (uint64_t)b->Width * b->BytesPerPixel > b->Stride ||
        (uint64_t)b->Stride * b->Height > SIZE_MAX ||
        Rc95LdrBgfxValidateFramebuffer(f) != Rc95LdrSuccess ||
        ((uintptr_t)f->Base & 3u) ||
        (f->PixelFormat != RC95LDR_BGFX_PIXEL_RGBX8888 &&
         f->PixelFormat != RC95LDR_BGFX_PIXEL_BGRX8888) ||
        dx > f->Width || b->Width > f->Width - dx ||
        dy > f->Height || b->Height > f->Height - dy)
        return Rc95LdrInvalidParameter;
    for(y=0;y<b->Height;y++){
        volatile uint32_t *dst=(volatile uint32_t *)f->Base+
            (size_t)(dy+y)*f->PixelsPerScanLine+dx;
        src=b->Pixels+(size_t)(b->TopDown?y:b->Height-1-y)*b->Stride;
        for(x=0;x<b->Width;x++,src+=b->BytesPerPixel){
            pixel=f->PixelFormat==RC95LDR_BGFX_PIXEL_BGRX8888?
                ((uint32_t)src[2]<<16)|((uint32_t)src[1]<<8)|src[0]:
                ((uint32_t)src[0]<<16)|((uint32_t)src[1]<<8)|src[2];
            dst[x]=pixel;
        }
    }
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrWinloadRenderBootResource(
    const RC95LDR_BGFX_FRAMEBUFFER *f,const void *base,size_t size)
{
    BR_BITMAP logo;
    const uint8_t *bmp;
    uint32_t n=0;
    RC95LDR_STATUS s;
    if(Rc95LdrBgfxValidateFramebuffer(f)!=Rc95LdrSuccess ||
       ((uintptr_t)f->Base&3u) ||
       (f->PixelFormat!=RC95LDR_BGFX_PIXEL_RGBX8888 &&
        f->PixelFormat!=RC95LDR_BGFX_PIXEL_BGRX8888))
        return Rc95LdrInvalidParameter;
    s=BrOwner(base,size); if(s!=Rc95LdrSuccess)return s;
    bmp=BrResource(base,size,0,"RC95OSLOGO.BMP",&n);
    s=BrDecode(bmp,n,f,&logo); if(s!=Rc95LdrSuccess)return s;
    /* Clear visible pixels only; do not touch aperture padding or change mode. */
    {
        uint32_t y,x;
        for(y=0;y<f->Height;y++){
            volatile uint32_t *row=(volatile uint32_t *)f->Base+
                (size_t)y*f->PixelsPerScanLine;
            for(x=0;x<f->Width;x++)row[x]=0;
        }
    }
    return BrDraw(f,&logo,(f->Width-logo.Width)/2,(f->Height-logo.Height)/2);
}

/* Cooperative sequencing: elapsed milliseconds are supplied by the caller.
 * No firmware timer, delay, allocation or callback survives kernel transfer.
 * Validate all eight frames before writing any animation pixels. */
RC95LDR_STATUS Rc95LdrWinloadPrepareAnimation(
    const RC95LDR_BGFX_FRAMEBUFFER *f,const void *base,size_t size,
    RC95LDR_BOOT_ANIMATION_CACHE *cache)
{
    BR_BITMAP frames[8],logo;
    char name[]="RC95OSANIM00.BMP";
    uint32_t i,n=0,top,margin;
    const uint8_t *bmp;
    RC95LDR_STATUS s;
    if(!cache)return Rc95LdrInvalidParameter;
    memset(cache,0,sizeof(*cache));
    if(Rc95LdrBgfxValidateFramebuffer(f)!=Rc95LdrSuccess ||
       ((uintptr_t)f->Base&3u) ||
       (f->PixelFormat!=RC95LDR_BGFX_PIXEL_RGBX8888 &&
        f->PixelFormat!=RC95LDR_BGFX_PIXEL_BGRX8888))
        return Rc95LdrInvalidParameter;
    s=BrOwner(base,size); if(s!=Rc95LdrSuccess)return s;
    bmp=BrResource(base,size,0,"RC95OSLOGO.BMP",&n);
    s=BrDecode(bmp,n,f,&logo); if(s!=Rc95LdrSuccess)return s;
    for(i=0;i<8;i++){
        name[11]=(char)('0'+i);
        n=0; bmp=BrResource(base,size,0,name,&n);
        s=BrDecode(bmp,n,f,&frames[i]); if(s!=Rc95LdrSuccess)return s;
        if(i&&(frames[i].Width!=frames[0].Width||
               frames[i].Height!=frames[0].Height))return Rc95LdrUnsupported;
    }
    margin=f->Height/16;
    top=f->Height-frames[0].Height;
    if(top>=margin)top-=margin;
    if(top<(f->Height-logo.Height)/2+logo.Height)return Rc95LdrUnsupported;
    memcpy(cache->Frames,frames,sizeof(frames));
    cache->X=(f->Width-frames[0].Width)/2;
    cache->Y=top;
    cache->Framebuffer=f;
    cache->Ready=1;
    return Rc95LdrSuccess;
}

RC95LDR_STATUS Rc95LdrWinloadDrawCachedAnimation(
    const RC95LDR_BOOT_ANIMATION_CACHE *cache,uint64_t elapsedMilliseconds)
{
    uint32_t index;
    if(!cache||!cache->Ready||!cache->Framebuffer)return Rc95LdrInvalidParameter;
    index=(uint32_t)((elapsedMilliseconds/100u)%8u);
    return BrDraw(cache->Framebuffer,&cache->Frames[index],cache->X,cache->Y);
}

/* Compatibility entry for one-shot callers. */
RC95LDR_STATUS Rc95LdrWinloadRenderAnimation(
    const RC95LDR_BGFX_FRAMEBUFFER *f,const void *base,size_t size,
    uint64_t elapsedMilliseconds)
{
    RC95LDR_BOOT_ANIMATION_CACHE cache;
    RC95LDR_STATUS status=Rc95LdrWinloadPrepareAnimation(f,base,size,&cache);
    if(status!=Rc95LdrSuccess)return status;
    return Rc95LdrWinloadDrawCachedAnimation(&cache,elapsedMilliseconds);
}
