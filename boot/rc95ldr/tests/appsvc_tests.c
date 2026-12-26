#include "rc95ldr_appsvc.h"
#include <assert.h>
#include <string.h>
typedef struct {unsigned reads,writes,flushes;int ro;} CTX;
static RC95LDR_STATUS RC95LDR_MODULE_ABI con(void*c,const char*s){(void)c;(void)s;return Rc95LdrSuccess;}
static RC95LDR_STATUS RC95LDR_MODULE_ABI key(void*c,uint32_t*k){(void)c;*k=0;return Rc95LdrSuccess;}
static RC95LDR_STATUS RC95LDR_MODULE_ABI count(void*c,uint32_t*n){(void)c;*n=1;return Rc95LdrSuccess;}
static RC95LDR_STATUS RC95LDR_MODULE_ABI info(void*c,uint32_t n,RC95LDR_APP_BLOCK_DEVICE_INFO*i){CTX*x=c;if(n)return Rc95LdrNotFound;i->BlockCount=100;i->BlockSize=512;i->Flags=x->ro?0:RC95LDR_APP_DEVICE_WRITABLE;return Rc95LdrSuccess;}
static RC95LDR_STATUS RC95LDR_MODULE_ABI rd(void*c,uint32_t n,uint64_t l,uint32_t z,void*b,size_t s){CTX*x=c;(void)n;(void)l;(void)z;(void)b;(void)s;++x->reads;return Rc95LdrSuccess;}
static RC95LDR_STATUS RC95LDR_MODULE_ABI wr(void*c,uint32_t n,uint64_t l,uint32_t z,const void*b,size_t s){CTX*x=c;(void)n;(void)l;(void)z;(void)b;(void)s;++x->writes;return Rc95LdrSuccess;}
static RC95LDR_STATUS RC95LDR_MODULE_ABI fl(void*c,uint32_t n){CTX*x=c;(void)n;++x->flushes;return Rc95LdrSuccess;}
int main(void){RC95LDR_APP_SERVICES s;CTX c;char b[512];memset(&s,0,sizeof(s));memset(&c,0,sizeof(c));
s.Signature=RC95LDR_APP_SERVICES_SIGNATURE;s.StructureSize=sizeof(s);s.Version=RC95LDR_APP_SERVICES_VERSION;s.Firmware=Rc95LdrModuleBios;s.Architecture=Rc95LdrModuleI386;s.Capabilities=RC95LDR_APP_CAP_BLOCK_WRITE|RC95LDR_APP_CAP_BLOCK_FLUSH;s.Context=&c;s.WriteConsole=con;s.ReadKey=key;s.GetBlockDeviceCount=count;s.GetBlockDeviceInfo=info;s.ReadBlocks=rd;s.WriteBlocks=wr;s.FlushBlocks=fl;
assert(Rc95LdrValidateAppServices(&s,sizeof(s),s.Firmware,s.Architecture)==Rc95LdrSuccess);
assert(Rc95LdrAppReadBlocks(&s,0,1,1,b,sizeof(b))==Rc95LdrSuccess);assert(Rc95LdrAppWriteBlocks(&s,0,1,1,b,sizeof(b))==Rc95LdrSuccess);assert(Rc95LdrAppFlushBlocks(&s,0)==Rc95LdrSuccess);
assert(c.reads==1&&c.writes==1&&c.flushes==1);assert(Rc95LdrAppWriteBlocks(&s,0,100,1,b,sizeof(b))==Rc95LdrOutOfBounds);assert(Rc95LdrAppReadBlocks(&s,0,0,1,b,511)==Rc95LdrOutOfBounds);
c.ro=1;assert(Rc95LdrAppWriteBlocks(&s,0,0,1,b,sizeof(b))==Rc95LdrUnsupported);s.Capabilities=0;s.WriteBlocks=0;s.FlushBlocks=0;assert(Rc95LdrValidateAppServices(&s,sizeof(s),s.Firmware,s.Architecture)==Rc95LdrSuccess);s.Capabilities=RC95LDR_APP_CAP_BLOCK_WRITE;assert(Rc95LdrValidateAppServices(&s,sizeof(s),s.Firmware,s.Architecture)==Rc95LdrInvalidParameter);return 0;}
