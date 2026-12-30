// SPDX-License-Identifier: MIT
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "DellEc.h"
static bool roots;
static unsigned accesses, threads;
static const char *rfanOpt, *ecOpt;
static std::string line,history;
static uint64_t now=88;
static unsigned busyRounds,stateReads,writes,stmpWrites,rfanReads,initCount,irq,rx,nackChannel;
static std::vector<unsigned> fifoWords;
namespace Thena {
bool shortCheck=false;
unsigned stopping, latest=684;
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
            case 0x780:rx=0;out=0x0e1002;break;
        }
        return true;
    }
    volatile uint32_t *at(unsigned base,unsigned reg){
        assert(base==ecEngine || base==votes);
        static uint32_t offset;offset=(base==votes ? 0x10000u : 0u)|reg;
        return &offset;
    }
    void delay(unsigned){}
};
}
bool yoga_safe_mmio_wr32(volatile uint32_t *p,unsigned value,uint64_t*){
    ++writes;
    const unsigned reg=*p & 0xffffu;
    if(reg==0x600){
        if((value>>27)==2){++rfanReads;irq=0x88000081u;rx=0x80000001u;}
        else {if(!(value&4u))++stmpWrites;irq=(irq&0x08000080u)|1u;}
    } else if(reg==0x700){
        fifoWords.push_back(value);
        if(nackChannel && (value&0xff00ffffu)==0x020020fbu && ((value>>16)&0xffu)==nackChannel)
            irq=(irq&0x08000080u)|0x409u;
    } else if(reg==0x618)irq=(irq&~value)|(irq&0x08000080u);
    return true;
}
bool PE_parse_boot_arg_str(const char *s,char *out,unsigned n){
    if (!strcmp(s,"thena-ec")) {
        if (!ecOpt) return false;
        snprintf(out,n,"%s",ecOpt);return true;
    }
    assert(!strcmp(s,"thena-rfan"));
    if (!rfanOpt) return false;
    snprintf(out,n,"%s",rfanOpt);return true;
}
using thread_t=void *;
using wait_result_t=int;
constexpr int KERN_SUCCESS=0;
int kernel_thread_start_priority(void(*)(void*,int),void*,int p,thread_t*){assert(p==20);++threads;return 0;}
void thread_deallocate(thread_t){}
void thread_terminate(thread_t){}
thread_t current_thread(){return nullptr;}
uint64_t xhci_now_us(){return now;}
static unsigned targetCycles=1;
void IOSleep(unsigned ms){
    assert(ms==1000);now+=ms*1000;
    if(writes && rfanReads>=targetCycles)Thena::stopping=1;
    assert(now<=5000088);
}
bool yogaRootsReady(){return roots;}
void dell_bootlog_row(const char *s,unsigned n) {
    assert(n<=512 && s[0]=='\n' && s[n-1]=='\n');line.assign(s,n);history+=line;
    if(line.find("Thena ec init=")!=std::string::npos) ++initCount;
}
#include "worker.inc"
int main(){
    // Explicit off via shortCheck or thena-ec=0.
    roots=true;
    Thena::stopping=0; dell_request_stop(); assert(Thena::stopping==1); Thena::stopping=0;
    Thena::shortCheck=true; rfanOpt=nullptr; ecOpt=nullptr;
    ecConfigure();ecLaunch();dellEcRootsReady();ecStatus();
    assert(!threads && !accesses && line.find("init=off reason=disabled mode=off")!=std::string::npos);

    Thena::shortCheck=false; ecOpt="0";
    ecConfigure();ecLaunch();dellEcRootsReady();ecStatus();
    assert(!threads && !accesses && line.find("init=off reason=disabled mode=off")!=std::string::npos);

    // Default desktop mode (no boot args): Active mode starts immediately at ecLaunch() before roots!
    ecOpt=nullptr; rfanOpt=nullptr; roots=false;
    ecConfigure(); assert(ecMode==unsigned(Thena::EcMode::Active));
    ecLaunch(); assert(threads==1);
    roots=true; dellEcRootsReady(); assert(threads==1); // idempotent once launched

    // Observe mode (thena-rfan=1): read-only RFAN(0), zero STMP writes.
    threads=0; rfanOpt="1";
    ecConfigure(); assert(ecMode==unsigned(Thena::EcMode::ObserveOnly));
    ecLaunch(); assert(threads==1);
    history.clear();initCount=stateReads=Thena::stopping=writes=stmpWrites=rfanReads=0;
    now=88;busyRounds=0;ecWorker(nullptr,0);
    Thena::EcReport obsSaved={};
    assert(snapshot.copy(obsSaved) && initCount==1 && !stmpWrites && rfanReads==1);
    assert(history.find("init=ok reason=ready mode=observe")!=std::string::npos);
    assert(obsSaved.ok==1 && obsSaved.stmpOk==0 && obsSaved.rpm==3600 && obsSaved.peak==3600);
    ecStatus();
    assert(line.find("Thena ec mode=1 sel=0 valid=1 rpm=3600 peak=3600 raw=02100e ok=1 err=0 stmp_ok=0 stmp_err=0 soc_dC=0")!=std::string::npos);

    // Multi-cycle Active mode with sticky rxBenign (0x08000080) + bit 31 (0x80000000) + tail=0.
    rfanOpt=nullptr; ecConfigure();
    targetCycles=2;
    history.clear();fifoWords.clear();initCount=stateReads=Thena::stopping=writes=stmpWrites=rfanReads=0;irq=0;
    now=88;busyRounds=0;ecWorker(nullptr,0);
    {
        Thena::EcReport multi={};
        assert(snapshot.copy(multi) && initCount==1 && stmpWrites==14 && rfanReads==2);
        assert(multi.stmpOk==2 && multi.ok==2 && !multi.broken && multi.rpm==3600);
    }
    // Per-aux-channel 3-NACK isolation keeps STMP(0x01), remaining aux channels, and RFAN(0) alive.
    targetCycles=4; nackChannel=4;
    history.clear();fifoWords.clear();initCount=stateReads=Thena::stopping=writes=stmpWrites=rfanReads=0;irq=0;
    now=88;busyRounds=0;ecWorker(nullptr,0);
    {
        Thena::EcReport auxIso={};
        // Cycles 1..3 try all 7 channels (21 writes, 3 NACKs on ch 0x04); cycle 4 skips ch 0x04 (6 writes) -> 27 total.
        assert(snapshot.copy(auxIso) && stmpWrites==27 && rfanReads==4);
        assert(auxIso.stmpOk==4 && !auxIso.stmpErr && auxIso.ok==4 && !auxIso.broken);
    }
    nackChannel=0; targetCycles=1; irq=0;

    // Active mode worker cycle: STMP(0x01, 684) + STMP(0x02..0x07, 662) + RFAN(0), deferred init on 1..2 busy, 3-busy latch.
    for(unsigned i : {1u,2u,3u}){
        history.clear();fifoWords.clear();initCount=stateReads=Thena::stopping=writes=stmpWrites=rfanReads=0;
        now=88;busyRounds=i;ecWorker(nullptr,0);
        Thena::EcReport saved={};assert(snapshot.copy(saved) && initCount==1);
        if(i<3){
            assert(history.find("init=ok reason=ready mode=active")!=std::string::npos && history.find("blocked")==std::string::npos);
            assert(saved.stmpOk==1 && saved.socDC==684 && stmpWrites==7 && rfanReads==1);
            assert((fifoWords==std::vector<unsigned>{
                0x020120fbu,684u,0x020220fbu,662u,0x020320fbu,662u,0x020420fbu,662u,
                0x020520fbu,662u,0x020620fbu,662u,0x020720fbu,662u,0x22fbu}));
            assert(saved.ok==1 && !saved.broken && saved.received && saved.valid==1 && saved.rpm==3600 && saved.peak==3600);
            ecStatus();
            assert(line.find("Thena ec mode=2 sel=0 valid=1 rpm=3600 peak=3600 raw=02100e ok=1 err=0 stmp_ok=1 stmp_err=0 soc_dC=684")!=std::string::npos);
        }else{
            assert(history.find("init=blocked reason=busy mode=active")!=std::string::npos && !writes && saved.broken);
            assert(history.find("busy=3")!=std::string::npos && !saved.received);
        }
    }
    EcIO io={};
    assert(!io.write(Thena::ecEngine,0x604,1) && !io.write(Thena::ecEngine,0x604,6));
    assert(!io.write(Thena::ecEngine,0x614,0) && !io.write(Thena::ecEngine,0x618,~0u) && io.write(Thena::ecEngine,0x618,0x88000081u));
    assert(!io.write(Thena::ecEngine,0x700,0x20fb) && !io.write(Thena::ecEngine,0x700,0x020020fb) && !io.write(Thena::ecEngine,0x700,0x020820fb));
    for(unsigned ch=1;ch<=7;++ch) assert(io.write(Thena::ecEngine,0x700,0x020020fbu|(ch<<16)));
    assert(!io.write(Thena::ecEngine,0x700,1051) && !io.write(Thena::engine,0x604,4));
    assert(!io.write(Thena::votes,0x20,0x7c0) && io.write(Thena::votes,0x20,0x8102afd0));
    puts("PASS default active 7-channel EC worker, aux NACK isolation, observe read-only mode, 3-busy latch and strict write whitelist");
}
