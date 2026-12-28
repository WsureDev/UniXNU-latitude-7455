// SPDX-License-Identifier: MIT
// Run the exact early logic against synthetic MMIO, clock and PSCI.
// Only the host harness includes this source; no fixture is linked into XNU.
#define THENA_DRIVER_FIXTURE
#include "dell-thena.cpp"
#include <string>
using std::string;
static string trace;
static unsigned scenario, syncs, acks, frames;
static uint64_t clockUs;
static bool mappedInput, armed;
static void yoga_bootlog_putc(char c) { trace.push_back(c); }
static uint64_t xhci_now_us() { return clockUs; }
static void IOSleep(unsigned ms) { clockUs+=1000u*ms; if (scenario==29) clockUs+=4000; }
static void yoga_bootlog_critical() { ++syncs; }
using thread_t=void *;
using wait_result_t=int;
constexpr int KERN_SUCCESS=0;
static int kernel_thread_start(void (*)(void *,int),void *,thread_t *) {
    armed=scenario!=9;
    return armed ? 0 : 1;
}
static void thread_deallocate(thread_t) {}
struct PowerOff {};
static int32_t fakePsci(unsigned op,unsigned arg) {
    if (op==0x8400000a) { assert(arg==0x84000008); return scenario==1 ? -1 : 0; }
    assert(op==0x84000008 && !arg);
    throw PowerOff{};
}

struct FakeHardware {
    Model q={};
    bool isSensor=false;
    unsigned loops=0, padWaits=0, reads[Ports]={};
    bool sensors() { isSensor=true; return scenario!=2; }
    bool input() {
        mappedInput=true;
        q.board401=scenario>=33;
        if (scenario==40) q.failLayout=3;
        q.problem=scenario==6 ? 2 : (scenario==7 ? 8 : 0);
        return true;
    }
    void delay(unsigned us) { clockUs+=us; q.delay(us); }
    bool read(unsigned base,unsigned off,uint32_t &v) {
        if (isSensor) {
            if (base==srotBase(0) && off==0) ++loops;
            unsigned state=0;
            if (scenario==3) state=7;        // exactly 65 C
            if (scenario==4) state=4;        // TRDY=0, all 50 synthetic status words valid
            if (scenario==5) state=2;        // raw code mode
            if (scenario==10 && clockUs>400000) state=1;
            if (scenario==11 && clockUs>600000) state=7;
            if (scenario==14) state=9; // TRDY=0, no VALID
            if (scenario==15) state=clockUs<2000 ? 9:4;
            if (scenario==16) state=10; // hot GPU, missing CPU
            if (scenario==17) state=11;
            if (scenario==18) state=loops%2 ? 14:5; // rotating hole per full sweep
            if (scenario==19 && syncs>=2) state=9; // loss before bus activation
            if (scenario==20) state=13; // status MMIO fault
            if (scenario==21) state=3;  // missing enable bit
            if (scenario==22) state=5;  // TRDY=1, missing GPU
            if (scenario==23 || scenario==29) state=18; // persists
            if (scenario==24) state=loops==1 ? 18:19;
            if (scenario==25) state=loops<3 ? 18:19;
            if (scenario==26) state=loops==1 ? 18:20; // returns hot
            if (scenario==27) state=loops==1 ? 18:21; // status fault
            if (scenario==28) state=loops==1 ? 18:22; // drift in another bank
            if (scenario==30 && base==tmBase(3) && off==0xd8) clockUs+=5000;
            if (scenario==31) state=loops==1 ? 19:18; // previous window cannot fill a hole
            if (scenario==32) {
                state=loops==1 ? 18:19;
                if (loops==2 && base==tmBase(1) && off==0xa8) clockUs+=4000;
            }
            if (scenario>=33) state=23;
            if (scenario==47 && clockUs>=60000) state=7;
            Sensors fake{state};return fake.read(base,off,v);
        }
        assert(base!=0xb94000);
        if ((base==pin(67)||base==pin(3)) && off==4) {
            const unsigned mask=base==pin(67) ? 1u:2u;
            if (scenario>=33) {
                if (!(acks&mask)) { v=mask==2 && !padWaits++ ? 1u:0u;return true; }
                unsigned p=mask==1 ? 0:1;
                unsigned events=1;
                if (scenario==33 || (scenario==34 && p==1) || (scenario==35 && p==0)) events=0;
                if (scenario==43 && p==1) events=2;
                if (scenario==44 || scenario==45) events=50;
                v=reads[p]>=events ? 1u:0u;
                return true;
            }
            v=(scenario==8 || (scenario==12 && mask==2) || (frames&mask)) ? 1:0;
            return true;
        }
        return q.read(base,off,v);
    }
    bool write(unsigned base,unsigned off,uint32_t v) {
        assert(!isSensor);
        if (!q.write(base,off,v)) return false;
        if (base==engine && off==0x700 && scenario>=33) {
            Port p=q.selected==5 ? Keys : Pad;
            if (v==0x08000024 && q.ons[p]>1) {
                assert(p==Keys && (acks&1) && q.ons[p]==2+q.layouts[p]);
                if ((scenario==41 && q.ons[p]==2) || (scenario==42 && q.ons[p]==3)) return false;
            }
            if (v==0x01000024) assert(q.ons[p]==1 && !q.layouts[p]);
            if (v==0x21) assert((acks&(1u<<p)) && q.resets[p]==1 && q.ons[p]==(p==Keys?2u:1u));
        }
        if (base==engine && off==0x600 && q.op==2 && q.n>inputMax) {
            if (scenario==39 || (scenario==48 && q.selected==0x2c)) q.data[11]=7;
        }
        if (base==engine && off==0x600 && q.op==2 && q.n!=30 && q.n<=inputMax) {
            const unsigned mask=q.selected==5 ? 1u:2u;
            memset(q.data,0,sizeof q.data);
            if (!(acks&mask)) acks|=mask;
            else {
                frames|=mask;
                put16(q.data,11);q.data[2]=1;
                unsigned p=mask==1 ? 0:1;
                ++reads[p];
                assert(q.layouts[p]==1 && q.ons[p]==(p==0 ? 3u:1u));
                if (scenario==36) return true; // releases and no motion
                if (scenario==37) {
                    if (p==0) { put16(q.data,5);q.data[2]=2; }
                    else { put16(q.data,14);q.data[2]=0x5c; }
                } else if (scenario==38) put16(q.data,0);
                else if (scenario==44) put16(q.data,0xffff);
                else if (scenario==45) put16(q.data,1);
                else if (scenario==46) q.problem=9;
                else if (p==0 && scenario>=33) q.data[3]=2; // Shift
                else if (p==1 && scenario==43) {
                    put16(q.data,31);q.data[2]=0x54;q.data[3]=16;q.data[6]=3;
                    put16(q.data+7,100+reads[p]);put16(q.data+9,200);
                } else if (mask==1) q.data[5]=7;
                else q.data[4]=3;
            }
        }
        return true;
    }
};
#include "ThenaFixture.inc"

static bool accept(unsigned port,const uint8_t *b,unsigned n) {
    assert((port==0 && n==8 && b[2]==7) || (port==1 && n==3 && b[1]==3));
    return true;
}
int main(int argc,char **argv) {
    assert(argc==2);scenario=unsigned(std::stoi(argv[1]));
    try {
        if (scenario==13) dell_bench_verify();
        dell_bench_start();
        assert(!shortCheck && armed);
        dell_bench_verify();
        assert(dell_input_mask()==(scenario==12 ? 1u:3u));
        poll(accept);
        assert(load(delivered[0])==1 && load(delivered[1])==unsigned(scenario!=12));
        monitor(nullptr,0);
        assert(false);
    } catch (const PowerOff &) {
        const char *phase="";
        switch (scenario) {
            case 0:case 4:case 12:case 15:case 18:case 24:case 25:phase=shortCheck?"complete":"deadline";break;
            case 1:phase="off-unconfirmed";break;
            case 2:phase="unmapped";break;
            case 3:case 11:case 16:case 26:phase="hot";break;
            case 5:case 14:case 17:case 20:case 21:case 22:case 23:
            case 27:case 28:case 29:case 30:case 32:phase="invalid";break;
            case 6:case 7:case 8:phase="no-input";break;
            case 9:phase=shortCheck?"complete":"no-monitor";break;
            case 10:case 19:case 31:phase="sensor-loss";break;
            case 13:phase="log-unavailable";break;
            case 33:case 34:case 35:case 36:case 37:case 43:case 48:phase="complete";break;
            case 38:case 44:case 45:case 46:phase="stopped";break;
            case 39:case 40:case 41:case 42:phase="no-input";break;
            case 47:phase="hot";break;
            default:assert(false);
        }
        assert(trace.find(string("Thena ")+phase+" ")!=string::npos);
        assert(clockUs<=uint64_t(runSeconds)*1000000+200000);
        if (scenario==14 || scenario==23 || scenario==22) assert(clockUs==2000 && load(samples)==3);
        if (scenario==19 || scenario==31) assert(clockUs==2000 && load(samples)==4);
        if (scenario==16 || scenario==17 || scenario==20 || scenario==21)
            assert(!clockUs && load(samples)==1);
        if (scenario==23) assert(trace.find("round=3/3 missing=0/4/0/0 reads=52 window_us=2000 expired=0")!=string::npos);
        if (scenario==24) assert(trace.find("round=2/2 missing=0/0/0/0 reads=51 window_us=1000 expired=0")!=string::npos);
        if (scenario==25) assert(trace.find("round=3/3 missing=0/0/0/0 reads=52 window_us=2000 expired=0")!=string::npos);
        if (scenario==26 || scenario==27 || scenario==28) assert(clockUs==1000 && load(samples)==2);
        if (scenario==29 || scenario==30 || scenario==32) {
            assert(clockUs==5000 && load(samples)==(scenario==32 ? 2u : 1u));
            assert(trace.find("window_us=5000 expired=1")!=string::npos);
        }
        if ((scenario>=1 && scenario<=5 && scenario!=4) || scenario==13 || scenario==14 ||
            (scenario>=16 && scenario<=32 && scenario!=18 && scenario!=24 && scenario!=25))
            assert(!mappedInput && !busIO.q.sends && !busIO.q.writes);
        if (shortCheck) assert(!armed && !dell_input_mask() && !load(delivered[0]));
        if (scenario==0 || scenario==4 || scenario==12 || scenario==15 ||
            scenario==18 || scenario==24 || scenario==25) {
            assert(syncs>=3 && clockUs>=uint64_t(runSeconds)*1000000);
            assert(load(reported[0])==1 && load(reported[1])==unsigned(scenario!=12));
        }
        if (scenario>=33) {
            auto &q=busIO.q;
            auto &k=inputStats[0], &p=inputStats[1];
            assert(shortCheck && !q.clock && bus.added==0 && bus.rxDepth==32);
            if (scenario<=38 || scenario==43 || (scenario>=44 && scenario<=46)) {
                assert(acks==3 && busIO.padWaits==2);
                assert(q.ons[0]==3 && q.ons[1]==1 && q.layouts[0]==1 && q.layouts[1]==1);
                assert(trace.find("Thena Input port=0 polls=")!=string::npos);
                assert(trace.find("Thena Input port=1 polls=")!=string::npos);
            }
            if (scenario==33) {
                assert(bus.done==12 && !bus.errors && k.polls>500 && k.polls==p.polls);
                assert(!k.low && !p.low && !k.reads && !p.reads && !k.active && !p.active);
                assert(!reported[0] && !reported[1] && !drops);
            }
            if (scenario==34 || scenario==35 || scenario==43) {
                assert(k.active==unsigned(scenario!=35) && p.active==unsigned(scenario!=34));
                assert(k.reads==k.active && p.reads==(scenario==43?2u:p.active));
                assert(k.low==k.reads && p.low==p.reads && !drops);
            }
            if (scenario==36) assert(reported[0]==1 && reported[1]==1 && !k.active && !p.active);
            if (scenario==37) assert(k.other==1 && p.other==1 && !reported[0] && !reported[1]);
            if (scenario==38) assert(k.reset==1 && p.reset==1 && drops==2 && !load(usable));
            if (scenario==39) assert(!load(usable) && q.ons[0]==2 && q.layouts[1]==1 && !k.polls);
            if (scenario==40) assert(bus.broken && bus.stage==Short && !q.ons[1] && !k.polls);
            if (scenario==41 || scenario==42) {
                assert(bus.broken && bus.stage==Fault && q.layouts[0]==unsigned(scenario==42));
                assert(!q.ons[1] && !k.polls);
            }
            if (scenario==44) assert(k.idle==32 && p.idle==32 && !load(usable) && !drops);
            if (scenario==45) assert(k.bad==3 && p.bad==3 && !load(usable) && drops==6);
            if (scenario==46) assert(k.low==1 && !k.reads && !p.polls && bus.broken && bus.stage==BusError);
            if (scenario==47) assert(q.ons[0]==1 && !q.resets[0] && !q.ons[1] && !k.polls);
            if (scenario==48) assert(load(usable)==1 && k.active==1 && !p.polls && !p.active);
        }
        printf("PASS %s case %u stop=%s elapsed_ms=%llu\n",shortCheck?"short":"hid",scenario,phase,
               static_cast<unsigned long long>(clockUs/1000));
    }
}
