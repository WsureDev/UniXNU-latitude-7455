// SPDX-License-Identifier: MIT
// Run the exact early logic against synthetic MMIO, clock and PSCI.
// Only the host harness includes this source; no fixture is linked into XNU.
#define THENA_DRIVER_FIXTURE
#include "dell-thena.cpp"
#include <string>
using std::string;
static string trace;
static unsigned scenario, syncs, acks, frames, seenWords;
static uint64_t clockUs;
static bool mappedInput, armed;
static void yoga_bootlog_putc(char c) { trace.push_back(c); }
static uint64_t xhci_now_us() { return clockUs; }
struct PausePump {};
static unsigned starts, cycles, submitted[Ports];
static void dell_bootlog_row(const char *line,unsigned n) {
    assert(n>2 && n<=512 && line[0]=='\n' && line[n-1]=='\n');
    trace.append(line,n);
}
static unsigned historyWrites,historyStop;
static void dell_boot_trail(unsigned ms,unsigned peak,unsigned key,unsigned pad,unsigned copy,unsigned stop);
static void dell_mt_status() {}
static bool takeMT, padInterrupt;
static uint8_t clickPacket[inputBytes(Pad)];
static bool dell_mt_report(Frame f,const uint8_t *,unsigned,uint64_t) { return takeMT && f==Precision; }
static void dell_hid_launch() { assert(armed && ++starts==1); }
static void IOSleep(unsigned ms) {
    clockUs+=1000u*ms;
    if (scenario==29) clockUs+=4000;
    if ((ms==8 || ms==4) && scenario>=49 && ++cycles>=(scenario==59 ? 571u : 5u)) throw PausePump{};
}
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
            if ((scenario==47 && clockUs>=60000) || (scenario==55 && clockUs>=30000000)) state=7;
            if ((scenario==87 && clockUs>=360000000) || (scenario==90 && clockUs>=3600000000ULL)) state=24; // emergency 85.0 C immediate stop
            if ((scenario==88 && clockUs>=360000000) || (scenario==89 && clockUs>=3600000000ULL)) state=7;  // sustained 80.0 C 3-strike stop
            if (scenario==91 && clockUs>=3600000000ULL) state=18; // persistent missing sensor at 1 hour
            if (scenario==86 && clockUs>=20000000) {
                // Sustained 68.0 C (> old 65.0 C cutoff and Dell 65.85 C _AC0) with one
                // transient 3-round missing-VALID check and one transient 80.0 C spike.
                if (loops>=20 && loops<=22) state=18;
                else if (loops==30) state=7;
                else state=25;
            }
            if (scenario>=75 && scenario<=77 && clockUs>=360000000 && base==tmBase(1) && off==0xa8) {
                if(scenario==75)state=20;
                if(scenario==76)state=18;
                if(scenario==77)clockUs+=5000;
            }
            if (scenario>=60 && scenario<=70 && clockUs>=34617000 && base==tmBase(1) && off==0xa8) {
                ++seenWords;
                const unsigned n=seenWords;
                if (scenario==60 && n==1) state=18;             // first fast read recovers
                if (scenario==61 && n<=2) state=18;             // second fast read recovers
                if (scenario==62 && n<=3) state=18;             // one deferred pass
                if (scenario==63 && n<=8) state=18;             // final allowed word
                if (scenario==64) state=18;                     // never VALID across 3 checks
                if (scenario==65) state=n==1 ? 18:20;           // hot across 3 checks
                if (scenario==66) state=n==1 ? 18:21;           // fault on immediate read (instant)
                if (scenario==67) { v=n==1 ? 390u:((1u<<21)|2000u);return true; }
                if (scenario==68 && n==2) clockUs+=5000;        // single 5 ms window hiccup recovers
                if (scenario==68 && n==1) state=18;
                if (scenario==69 && n<=2) state=18;
                if (scenario==69 && n>=3) state=20;
                if (scenario==70 && n<=6) state=18;
                if (scenario==70 && n>=7) state=20;
            }
            Sensors fake{state};return fake.read(base,off,v);
        }
        assert(base!=0xb94000);
        if ((base==pin(67)||base==pin(3)) && off==4) {
            const unsigned mask=base==pin(67) ? 1u:2u;
            if (scenario>=33) {
                if (!(acks&mask)) { v=mask==2 && !padWaits++ ? 1u:0u;return true; }
                unsigned p=mask==1 ? 0:1;
                if (scenario==92) { v=!(p && padInterrupt);return true; }
                unsigned events=1;
                if (scenario==33 || (scenario==34 && p==1) || (scenario==35 && p==0)) events=0;
                if (scenario==43 && p==1) events=2;
                if (scenario==44 || scenario==45 || scenario==58) events=50;
                if (scenario==59) events=p==0 ? 52:39;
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
                if (scenario==92 && p) {
                    assert(padInterrupt);
                    memcpy(q.data,clickPacket,sizeof clickPacket);
                    padInterrupt=false;
                    return true;
                }
                if (scenario==36 || scenario==56 || (scenario==59 && !p && reads[p]>35)) return true; // releases and no motion
                if (scenario==37) {
                    if (p==0) { put16(q.data,5);q.data[2]=2; }
                    else { put16(q.data,14);q.data[2]=0x5c; }
                } else if (scenario==38) put16(q.data,0);
                else if (scenario==44) put16(q.data,0xffff);
                else if (scenario==45 || scenario==58) put16(q.data,1);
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
static void ecConfigure() {}
static void ecStatus() {}
static void ecLaunch() {}
static unsigned wifiReads;
extern "C" void dell_wifi_observe(void) { assert(armed && ++wifiReads==1); }
#include "ThenaFixture.inc"

static bool accept(unsigned port,const uint8_t *b,unsigned n) {
    assert((port==0 && n==8 && b[2]==7) || (port==1 && n==pointerBytes && get16(b+1)==3));
    return true;
}
static bool submitUI(unsigned port,const uint8_t *b,unsigned n) {
    assert(port<2 && n==outputBytes(port) && b);
    ++submitted[port];
    if (scenario==54 && !port && submitted[port]==1) return false;
    return true;
}
static void exerciseDesktop() {
    assert(!shortCheck && armed && starts==0);
    if (scenario!=50) {
        dell_hid_start(); dell_hid_start();
        assert(!starts && load(joined)==2);
    }
    dell_bench_verify();
    if (scenario==50) {
        assert(load(joined)==1 && !starts);
        dell_hid_start();
    }
    dell_bench_verify();dell_hid_start();
    assert(load(joined)==3 && starts==1);
    dell_hid_checkpoint(scenario==53 ? Resource : Attaching);
    if (scenario!=51) {
        clockUs=27000000;
        dell_gop_copy();
        clockUs=30000000;
        dell_gop_copy(); // an extra signal cannot move the timestamp
    }
    if(scenario==49 || scenario==50 || scenario==59) {
        // Two fresh healthy samples as if the independent monitor ran.
        set(recent1,580);set(recent2,609);lastCompleteUs=clockUs;
    }
    const unsigned mask=scenario==52 ? 1u : (scenario==53 ? 0u : 3u);
    try { dell_input_pump(mask,submitUI); }
    catch (const PausePump &) {}
    if (scenario==51) dell_gop_copy(); // previous events cannot be post-copy
    dell_bench_status();
    assert(load(published)==mask && starts==1);
    assert(trace.find("Thena UI elapsed_ms=")!=string::npos);
    assert(trace.find(" join=3 step=")!=string::npos);
    assert(trace.find(" gop=1 copy_ms=27000 ")!=string::npos || scenario==51);
    if (scenario==53) assert(trace.find("step=4 gop=1 copy_ms=27000 hid_ms=0")!=string::npos);
    if (scenario==59) {
        assert(inputStats[0].polls==571 && inputStats[1].polls==571);
        assert(load(reported[0])==52 && load(reported[1])==39 && !drops);
        assert(load(delivered[0])==52 && load(delivered[1])==39);
        assert(trace.find("polls=571/571 low=52/39 reads=52/39 active=35/39 accepted=35/39 after=35/39 refused=0/0")!=string::npos);
    } else if (scenario==58) {
        assert(load(usable)==3 && load(bridgeStage)==Running && drops==2*cycles);
    } else {
        for (unsigned p=0;p<Ports;++p) {
            const unsigned active=scenario==56 ? 0u:1u;
            const unsigned refusedHere=unsigned(scenario==54 && !p);
            const unsigned accepted=(mask>>p)&1;
            assert(inputStats[p].active==active && refused[p]==refusedHere);
            assert(load(delivered[p])==accepted-refusedHere);
            assert(load(acceptedActive[p])==active*accepted-refusedHere);
            assert(load(afterCopy[p])==(scenario==51 ? 0u : load(acceptedActive[p])));
            assert(submitted[p]==accepted+refusedHere); // release on submission error
        }
    }
    if (scenario==55) assert(clockUs>=30000000);
    if(scenario==49 || scenario==50) {
        assert(load(fastPauses)==3 && cycles==5 && padSince);
        // Only the first accepted report in the outstanding group counts.
        const uint64_t first=padSince;
        startPadWindow();assert(padSince==first);
        clockUs=first+33000;dell_pad_paint();dell_pad_paint();
        assert(padPairs==1 && pad33==1 && !pad66 && padPeakUs==33000 && !padSince);
        startPadWindow();clockUs+=66000;dell_pad_paint();
        assert(padPairs==2 && pad33==2 && pad66==1 && padPeakUs==66000 && padSumUs==99000);
        startPadWindow();clockUs+=32000;dell_pad_paint();
        padStatus();
        assert(trace.find("Thena padtime fast=3 pairs=3 late33=2 late66=1 total_us=131000 peak_us=66000")!=string::npos);
        // A backward clock and a stale marker cannot enter the aggregate.
        startPadWindow();--clockUs;dell_pad_paint();assert(!padSince && padPairs==3);++clockUs;
        unsigned budget=0;
        lastCompleteUs=clockUs;set(latest,580);
        const auto fresh=[&]() {return inputSleep(load(afterCopy[Pad])-1,budget);};
        assert(fresh()==4 && budget==2);
        set(recent1,610);assert(fresh()==8 && !budget);
        set(recent1,579);set(recent2,610);assert(fresh()==8 && !budget);
        set(recent2,600);set(latest,610);assert(fresh()==8 && !budget);
        set(latest,600);lastCompleteUs=clockUs-400001;assert(fresh()==8 && !budget);
        lastCompleteUs=clockUs+1;assert(fresh()==8 && !budget);
        lastCompleteUs=clockUs;set(monitoring,0);assert(fresh()==8 && !budget);set(monitoring,1);
        set(usable,1);assert(fresh()==8 && !budget);set(usable,3);
        set(stopping,1);assert(fresh()==8 && !budget);set(stopping,0);
        assert(inputSleep(load(afterCopy[Pad]),budget)==8 && !budget);
    } else if(scenario==59) {
        assert(load(fastPauses)==41 && padSince && !padPairs);
        dell_pad_paint();assert(!padSince && padPairs==1 && pad66==1);
    } else {
        assert(!load(fastPauses));
        if(scenario==51 || scenario==52 || scenario==53 || scenario==56 || scenario==58)assert(!padSince);
    }
    monitor(nullptr,0);
    assert(false);
}

static void exerciseSetup() {
    assert(!shortCheck && armed && runSeconds==180 && setupSeconds==900);
    assert(cutoff()==180000000 && !firstCopyUs);
    const uint64_t before=clockUs;
    uint64_t first=52980000;
    if(scenario==71)first=0;
    if(scenario==73)first=180000000;
    if(scenario==74)first=179999999;
    if(scenario==79)first=160010000;
    if(first) {
        clockUs=first;dell_gop_copy();
        const bool ok=first<until;
        assert(firstCopyUs==(ok?first:0));
        assert(cutoff()==(ok?first+900000000:until));
        assert(before<first);
    }
    if(scenario==71 || scenario==73) {
        assert(!firstCopyUs && cutoff()==180000000);
        if(scenario==71)clockUs=179999999;
        else guard();
    } else {
        clockUs=first+1000000;dell_gop_copy();
        assert(firstCopyUs==first && cutoff()==first+900000000);
        guard();
        assert(relativeMillis(clockUs)==first/1000+1000);
        dell_bench_status();
        assert(trace.find("Thena setup boot_s=180 gui_s=900 end_ms="+std::to_string(first/1000+900000)+" ")!=string::npos);
        if(scenario==85) {
            assert(!warm60 && !warm62);
            Thermal t={};bankPeaks=0;risePeak=0;
            recent1=554;
            t.high=600;t.maxDC[0]=553;t.maxDC[1]=554;t.maxDC[2]=600;t.maxDC[3]=370;
            recordHeat(t);
            recent1=600;
            t.high=649;t.maxDC[2]=550;t.maxDC[3]=649;
            recordHeat(t);
            recent1=649;
            t.high=590;t.maxDC[3]=580;t.maxDC[1]=590;
            recordHeat(t);
            assert(risePeak==49 && warm60==2 && warm62==1);
            dell_bench_status();
            assert(trace.find("Thena heat peaks=553/590/600/649 warm60=2 warm62=1 rise=49")!=string::npos);
        }
        if(scenario>=80 && scenario<=84) {
            const unsigned i=scenario-80;
            const unsigned dc[]={510,550,580,600,620};
            const unsigned active[]={33334,50000,66667,100000,200000};
            const unsigned idle[]={66667,83334,125000,200000,200000};
            updatePace(dc[i]);
            assert(load(paceBand)==i && !lastActionUs);
            assert(dell_submit_us()==idle[i]);
            lastActionUs=clockUs;
            assert(dell_submit_us()==active[i]);
            clockUs+=399999;
            assert(dell_submit_us()==active[i]);
            ++clockUs;assert(dell_submit_us()==idle[i]);
            lastActionUs=++clockUs;assert(dell_submit_us()==200000);
            lastCompleteUs=clockUs+1;assert(dell_submit_us()==200000);
            lastCompleteUs=clockUs;lastActionUs=clockUs+1;assert(dell_submit_us()==idle[i]);
            lastActionUs=clockUs;assert(dell_submit_us()==active[i]);
            assert(!paceTicks && !paceLimited && cutoff()==first+900000000);
        }
        if(scenario==78) {
            assert(dell_setup_divisor()==2);
            updatePace(550);assert(dell_setup_divisor()==3);
            updatePace(580);assert(dell_setup_divisor()==4);
            updatePace(600);assert(dell_setup_divisor()==6);
            updatePace(620);assert(dell_setup_divisor()==12);
            for(unsigned i=0;i<12;++i)updatePace(601);
            assert(dell_setup_divisor()==12);
            for(unsigned i=0;i<4;++i)updatePace(598);
            assert(dell_setup_divisor()==12);
            updatePace(600);assert(dell_setup_divisor()==6);
            updatePace(642);assert(dell_setup_divisor()==12);
            for(unsigned i=0;i<20;++i)updatePace(500);
            assert(dell_setup_divisor()==2 && peakBand==4 && paceRises==5);
            clockUs+=400001;
            assert(dell_setup_divisor()==12);
            lastCompleteUs=clockUs+1;assert(dell_setup_divisor()==12);
            lastCompleteUs=clockUs;assert(dell_setup_divisor()==2);
            assert(paceLimited+3==paceTicks && paceSkipped>paceTicks);
            dell_bench_status();
        }
        if((scenario>=75 && scenario<=77) || scenario==87 || scenario==88)clockUs=360000000;
        else if(scenario==86)clockUs=cutoff()-20000000;
        else if(scenario==79) {
            clockUs=cutoff()-8001000;assert(!dell_snapshot_burst());
            clockUs+=1000;assert(dell_snapshot_burst());
            clockUs=cutoff()-1;assert(dell_snapshot_burst());
        }
    }
    monitor(nullptr,0);
    assert(false);
}

static void dell_boot_trail(unsigned ms,unsigned peak,unsigned key,unsigned pad,unsigned copy,unsigned stop) {
    const unsigned maxMs = (!shortCheck && !timedDesktop) ? 864000000u : 1080200u;
    assert(ms<=maxMs && peak>=50 && peak<=1500 && copy<=ms && stop<=1);
    if(scenario!=86)assert(peak<limitDC);
    if(scenario>=49)assert(key<=submitted[0] && pad<=submitted[1]);
    ++historyWrites;historyStop=stop;
}

static void exerciseUnlimited() {
    assert(!shortCheck && !timedDesktop && armed && runSeconds==0 && setupSeconds==0);
    assert(cutoff()==UINT64_MAX && !firstCopyUs);
    // Simulate a 240 s (> old 180 s limit) Data replay before first GOP frame:
    // guard() must NOT trigger deadline, and dell_gop_copy() must still latch firstCopyUs.
    clockUs=240000000ULL;
    guard();
    dell_gop_copy();
    assert(firstCopyUs==240000000ULL && cutoff()==UINT64_MAX);
    startPadWindow();
    clockUs+=66000;dell_pad_paint();
    assert(padPairs==1 && pad66==1 && padPeakUs==66000 && padSumUs==66000);
    const uint64_t now=clockUs;
    startPadWindow();
    clockUs+=uint64_t(UINT32_MAX)+1;
    dell_pad_paint();padStatus();
    assert(padPairs==2 && padPeakUs==uint64_t(UINT32_MAX)+1);
    assert(trace.find("peak_us=4294967296")!=string::npos);
    clockUs=now;
    // Advance past 3,599 s (~1 hour, >> old 1,080 s deadline): still running, no deadline burst.
    clockUs=3599000000ULL;
    guard();
    assert(!dell_snapshot_burst());
    dell_bench_status();
    assert(trace.find("Thena setup boot_s=0 gui_s=0 end_ms=0 ")!=string::npos);
    assert(trace.find("Thena deadline")==string::npos);
    monitor(nullptr,0);
    assert(false);
}

// Drive the real worker from fake ELAN interrupts. The MT fixture tests the
// actual native encoder separately. This one observes both pointer paths.
static string buttonTrace;
static unsigned rejectEdges;
static bool receiveClick(unsigned port,const uint8_t *bytes,unsigned n) {
    assert(port==Pad && n==pointerBytes);
    if (takeMT) for (unsigned j=1;j<n;++j) assert(bytes[j]==0);
    if (rejectEdges) { --rejectEdges;return false; }
    buttonTrace+=char('0'+bytes[0]);
    return true;
}
static void exerciseClicks() {
    assert(!shortCheck && !timedDesktop);
    set(published,load(usable));
    takeMT=true;
    auto inject=[]() {
        padInterrupt=true;
        poll(receiveClick);
        assert(!padInterrupt);
    };
    auto ptp=[&](bool down,std::initializer_list<unsigned> flags) {
        memset(clickPacket,0,sizeof clickPacket);
        put16(clickPacket,sizeof clickPacket);
        clickPacket[2]=0x54;
        clickPacket[3]=uint8_t((flags.size()<<4)|unsigned(down));
        unsigned index=0;
        for (unsigned f:flags) {
            uint8_t *p=clickPacket+6+index*5;
            p[0]=uint8_t(index*16+f);
            put16(p+1,unsigned(busIO.reads[Pad]));
            put16(p+3,index++);
        }
        inject();
    };
    // Empty contacts, press, movement, drag, release with tip still down.
    ptp(false,{}); ptp(true,{}); ptp(true,{3}); ptp(true,{3,3});
    poll(receiveClick); ptp(false,{3}); ptp(false,{});
    assert(buttonTrace=="10" && clicks.left==1 && clicks.released==1);
    ptp(true,{3,3}); ptp(true,{3,1}); ptp(true,{}); ptp(false,{});
    assert(buttonTrace=="1020" && clicks.right==1 && clicks.released==2);
    padStatus();
    assert(trace.find("Thena Click raw_down=2 raw_up=2 left=1 right=1 released=2 neutral=0 failed=0\n")!=string::npos);
    // A palm and a lift must not contribute to right click. A native tap
    // itself is not a mechanical press and generates no duplicate down.
    buttonTrace.clear();
    ptp(true,{3,2,1}); ptp(false,{3,1}); ptp(false,{3,3}); ptp(false,{});
    assert(buttonTrace=="10");
    // MT failure mid-drag reuses the held right mask on ordinary reports.
    buttonTrace.clear();
    ptp(true,{3,3,3}); takeMT=false; ptp(true,{3}); ptp(true,{3}); ptp(false,{});
    assert(buttonTrace=="2220" && clicks.right==2);
    // A malformed packet releases once. No second click while still held.
    buttonTrace.clear(); takeMT=true;
    ptp(true,{3}); put16(clickPacket,1); inject(); ptp(true,{3});ptp(false,{});
    assert(buttonTrace=="10" && clicks.neutral==1);
    // Both the up and its emergency zero are refused. An idle poll must
    // finish the outstanding release without a new interrupt.
    buttonTrace.clear();ptp(true,{3,3});rejectEdges=2;ptp(false,{});
    assert(buttonTrace=="2" && clickpad.releasePending && clicks.failed==2);
    poll(receiveClick);poll(receiveClick);
    assert(buttonTrace=="20" && !clickpad.releasePending && clicks.neutral==2);
    buttonTrace.clear(); rejectEdges=1;ptp(true,{3});ptp(true,{3});ptp(false,{});
    assert(buttonTrace=="0" && clicks.failed==3);
    // Relative reports keep real button masks. A protocol change while
    // held must clear the previous owner before the next down.
    buttonTrace.clear(); takeMT=false;
    ptp(true,{3}); put16(clickPacket,11); clickPacket[2]=1; clickPacket[3]=3; inject();
    takeMT=true; ptp(true,{3,3});ptp(false,{});
    assert(buttonTrace=="103020");
    buttonTrace.clear();ptp(true,{3});put16(clickPacket,0);inject();
    assert(buttonTrace=="10" && !(load(usable)&(1u<<Pad)));
    puts("PASS physical clicks, secondary latch, fallback, idle release, rejection, reset and mode switch");
}

int main(int argc,char **argv) {
    assert(argc==2);scenario=unsigned(std::stoi(argv[1]));
    try {
        if (scenario==13) dell_bench_verify();
        if (scenario==57) { dell_hid_start(); dell_bench_verify(); }
        assert(dell_root_interval_us()==0);
        dell_bench_start();
        assert(wifiReads==1);
        assert(!shortCheck && armed);
        if (scenario==92) {exerciseClicks();return 0;}
        if (scenario>=89) exerciseUnlimited();
        if (scenario>=71) exerciseSetup();
        if (scenario>=60) {
            assert(!dell_snapshot_burst());
            const unsigned oldLatest=load(latest), prior=load(recent2);
            for (unsigned dc : {470u,579u,580u,609u,610u,629u,630u,649u}) {
                const unsigned expected=dc<580 ? 125u : dc<610 ? 250u : dc<630 ? 500u : 1000u;
                set(latest,dc);set(recent2,0);
                assert(dell_root_interval_us()==expected);
                set(latest,470);set(recent2,dc);
                assert(dell_root_interval_us()==expected);
            }
            set(latest,oldLatest);set(recent2,prior);
            for(unsigned ms : {27999u,28000u,34617u,45999u,46000u,53999u,54000u,73999u,74000u,
                               107999u,108000u,113177u,119999u,120000u,125000u,139999u,140000u}) {
                clockUs=uint64_t(ms)*1000;
                assert(dell_snapshot_burst()==((ms>=28000 && ms<46000)||(ms>=54000 && ms<74000)||
                                               (ms>=108000 && ms<140000)));
            }
            clockUs=34417000;
            guard();
            clockUs=34617000;
            guard();
            assert(scenario<=65 || scenario>=68);
            if (scenario<=63) {
                const unsigned delay[]={0,0,1000,2000}, fast[]={1,2,2,6};
                assert(clockUs==34617000+delay[scenario-60] && load(immediateReads)==fast[scenario-60]);
                assert(load(immediateFixed)==unsigned(scenario!=62) && load(missedAfterQuick)==unsigned(scenario>=62));
                assert(load(longestGapUs)==200000+delay[scenario-60]);
                dell_bench_status();
                assert(trace.find("Thena pulse reads=")!=string::npos);
                assert(trace.find("latest=471 prior=471")!=string::npos);
            } else {
                assert(guardStrikes==1);
            }
            monitor(nullptr,0);
            assert(false);
        }
        if (scenario>=49) exerciseDesktop();
        dell_bench_verify();
        assert(dell_input_mask()==(scenario==12 ? 1u:3u));
        assert(!starts);
        dell_hid_start();assert(starts==1);
        set(published,load(usable));
        poll(accept);
        assert(load(delivered[0])==1 && load(delivered[1])==unsigned(scenario!=12));
        monitor(nullptr,0);
        assert(false);
    } catch (const PowerOff &) {
        assert(dell_root_interval_us()==0);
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
            case 13:case 57:phase="log-unavailable";break;
            case 49:case 50:case 51:case 52:case 53:case 54:case 56:
            case 58:case 59:phase="deadline";break;
            case 75:case 55:case 65:case 69:case 70:case 87:case 88:case 89:case 90:phase="hot";break;
            case 80:case 81:case 82:case 83:case 84:case 85:case 86:
            case 71:case 72:case 73:case 74:case 78:case 79:
            case 60:case 61:case 62:case 63:case 68:phase="deadline";break;
            case 76:case 77:case 64:case 66:case 67:case 91:phase="sensor-loss";break;
            case 33:case 34:case 35:case 36:case 37:case 43:case 48:phase="complete";break;
            case 44:case 45:phase="complete";break;
            case 38:case 46:phase="stopped";break;
            case 39:case 40:case 41:case 42:phase="no-input";break;
            case 47:phase="hot";break;
            default:assert(false);
        }
        assert(trace.find(string("Thena ")+phase+" ")!=string::npos);
        if(!shortCheck && !strcmp(phase,"deadline")) {
            assert(historyWrites && historyStop==1 && trace.find("Thena guard checks=")!=string::npos);
            assert(checks && thirdPass<=retries && retries<=checks && nearLimit<=checks && longestUs<5000);
            assert(worstPoint/16<4 && (Thermal::need(worstPoint/16)&(1u<<(worstPoint%16))));
        }else {
            assert(!historyStop);
        }
        if(cutoff()!=UINT64_MAX) assert(clockUs<=cutoff()+200000);
        if(scenario>=89) {
            assert(clockUs>=3600000000ULL && clockUs<=3600450000ULL && !historyStop);
            assert(trace.find("Thena TSENS-check")!=string::npos);
            printf("PASS unlimited case %u stop=%s elapsed_ms=%llu\n",scenario,phase,(unsigned long long)(clockUs/1000));
        }
        if(scenario>=71 && (scenario<75 || scenario>77) && scenario<87) {
            assert(clockUs>=cutoff() && historyStop==1);
            if(scenario==72 || scenario==78)assert(clockUs>=952980000);
        }
        if((scenario>=75 && scenario<=77) || scenario==88) {
            assert(clockUs>=360400000 && clockUs<=360420000 && syncs==4 && !historyStop);
            assert(trace.find("Thena TSENS-check")!=string::npos);
        }
        if(scenario==86) {
            assert(guardStrikes==0 && load(maxDC)==800 && load(warm60)>50 && load(warm62)>50);
        }
        if(scenario==87) {
            assert(clockUs==360000000 && syncs==4 && !historyStop && load(maxDC)==850);
            assert(trace.find("Thena TSENS-check")!=string::npos);
        }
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
        assert(load(stopping));
        if(scenario>=80)assert(dell_submit_us()==200000);
        const auto last=trace.size();dell_bench_status();assert(trace.size()==last);
        if (scenario==57) assert(!starts && !mappedInput);
        if (scenario==55) assert(armed && clockUs<31000000 && syncs==4);
        if (scenario>=60) assert(!dell_snapshot_burst());
        if ((scenario>=64 && scenario<=67) || scenario==69 || scenario==70) {
            const unsigned expected = scenario==64 ? 27u : scenario==65 ? 4u :
                                      (scenario==66 || scenario==67) ? 2u :
                                      scenario==69 ? 5u : 9u;
            assert(seenWords==expected);
            assert(armed && syncs==4 && trace.find("Thena deadline")==string::npos);
            assert(clockUs<=35100000);
        }
        if (scenario>=33 && scenario<=48) {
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
            if (scenario==44) assert(k.idle==50 && p.idle==50 && load(usable)==3 && !drops);
            if (scenario==45) assert(k.bad==50 && p.bad==50 && load(usable)==3 && drops==100);
            if (scenario==46) assert(k.low==1 && !k.reads && !p.polls && bus.broken && bus.stage==BusError);
            if (scenario==47) assert(q.ons[0]==1 && !q.resets[0] && !q.ons[1] && !k.polls);
            if (scenario==48) assert(load(usable)==1 && k.active==1 && !p.polls && !p.active);
        }
        printf("PASS %s case %u stop=%s elapsed_ms=%llu\n",shortCheck?"short":"hid",scenario,phase,
               static_cast<unsigned long long>(clockUs/1000));
    }
}
