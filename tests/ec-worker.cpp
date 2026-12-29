// SPDX-License-Identifier: MIT
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "DellEc.h"
static bool roots;
static unsigned accesses, threads;
static const char *option;
static std::string line,history;
static uint64_t now=88;
static unsigned busyRounds,stateReads,writes,initCount,irq,rx;
namespace Thena {
bool shortCheck=false;
unsigned stopping;
unsigned load(const unsigned &v){return v;}
void set(unsigned &v,unsigned n){v=n;}
struct Mmio {
    struct Page { Page *map; void release() {} } pages[16];
    unsigned used;
    bool add(unsigned,bool=false){++accesses;return true;}
    bool read(unsigned base,unsigned reg,unsigned &out){
        ++accesses;out=0;
        if(base==pin(20) || base==pin(21)) out=4;
        if(base==votes) out=0x8102afd0;
        if(base==ecEngine) switch(reg) {
            case 0x40:out=stateReads++<busyRounds?1:0;break;
            case 0x68:out=0x303;break;
            case 0xe24:case 0xe28:out=32<<16;break;
            case 0x48:out=0x71;break;
            case 0x278:out=0xa02c1a;break;
            case 0x260:case 0x284:out=0x7f8fe;break;
            case 0x264:case 0x288:out=0xffefe;break;
            case 0x610:out=irq;break;
            case 0x804:out=rx;break;
            case 0x780:rx=0;out=0x030201;break;
        }
        return true;
    }
    volatile uint32_t *at(unsigned base,unsigned reg){
        assert(base==ecEngine);static uint32_t offset;offset=reg;return &offset;
    }
    void delay(unsigned){}
};
}
bool yoga_safe_mmio_wr32(volatile uint32_t *p,unsigned value,uint64_t*){
    ++writes;
    if(*p==0x600){
        if((value>>27)==2){irq=0x08000081;rx=0xb0000001;}
        else irq=1;
    } else if(*p==0x618)irq&=~value;
    return true;
}
bool PE_parse_boot_arg_str(const char *s,char *out,unsigned n){
    assert(!strcmp(s,"thena-rfan"));
    if (!option) return false;
    snprintf(out,n,"%s",option);return true;
}
using thread_t=void *;
using wait_result_t=int;
constexpr int KERN_SUCCESS=0;
int kernel_thread_start_priority(void(*)(void*,int),void*,int p,thread_t*){assert(p==20);++threads;return 0;}
void thread_deallocate(thread_t){}
void thread_terminate(thread_t){}
thread_t current_thread(){return nullptr;}
uint64_t xhci_now_us(){return now;}
void IOSleep(unsigned ms){
    assert(ms==1000);now+=ms*1000;
    if(writes)Thena::stopping=1;
    assert(now<=3000088);
}
bool yogaRootsReady(){return roots;}
void dell_bootlog_row(const char *s,unsigned n) {
    assert(n<=512 && s[0]=='\n' && s[n-1]=='\n');line.assign(s,n);history+=line;
    if(line.find("Thena ec init=")!=std::string::npos) ++initCount;
}
#include "worker.inc"
int main(){
    roots=true;
    for (const char *p : {"","0","01","1x","1"}) {
        option=p;Thena::shortCheck=!strcmp(p,"1");
        ecConfigure();dellEcRootsReady();ecStatus();
        assert(!threads && !accesses && line.find("init=off")!=std::string::npos);
    }
    Thena::shortCheck=false; roots=false;
    ecConfigure();dellEcRootsReady();assert(!threads && !accesses);
    roots=true;dellEcRootsReady();assert(threads==1);
    Thena::EcReport r={};r.record(Thena::EcResult::Sample,0,77);
    snapshot.publish(r);ecStatus();assert(line.find("raw=000000")!=std::string::npos && line.find("rx_valid=1")!=std::string::npos);
    for(unsigned i : {1u,2u,3u}){
        history.clear();initCount=stateReads=Thena::stopping=writes=0;
        now=88;busyRounds=i;ecWorker(nullptr,0);
        Thena::EcReport saved={};assert(snapshot.copy(saved) && initCount==1);
        if(i<3){
            assert(history.find("init=ok reason=ready")!=std::string::npos && history.find("blocked")==std::string::npos);
            assert(saved.ok==1 && !saved.broken && saved.received && writes && saved.raw==0x010203);
        }else{
            assert(history.find("init=blocked reason=busy")!=std::string::npos && !writes && saved.broken);
            assert(history.find("busy=3")!=std::string::npos && !saved.received);
        }
    }
    EcIO io={};
    assert(!io.write(Thena::ecEngine,0x604,1) && !io.write(Thena::ecEngine,0x604,6));
    assert(!io.write(Thena::ecEngine,0x614,0) && !io.write(Thena::ecEngine,0x618,~0u));
    assert(!io.write(Thena::ecEngine,0x700,0x20fb) && !io.write(Thena::engine,0x604,4));
    puts("PASS real EC launch, deferred init, 3-busy latch and write permissions");
}
