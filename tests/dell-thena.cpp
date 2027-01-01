// SPDX-License-Identifier: MIT
#include "DellSensors.h"
#include "DellGeni.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
using namespace Thena;

static void put16(uint8_t *p,unsigned v) { p[0]=uint8_t(v); p[1]=uint8_t(v>>8); }
static void desc(uint8_t *b,Port p) {
    put16(b,30); put16(b+2,256); put16(b+4,reportBytes(p)); put16(b+6,0x21);
    put16(b+8,0x22); put16(b+10,p==Keys?11:31); put16(b+16,0x24);
    put16(b+18,0x25); put16(b+20,p==Keys?0x6243:0x4f3); put16(b+22,p==Keys?0:0x32fb);
}
// Synthetic short items of the measured lengths, never device bytes.
static void reportFixture(uint8_t *d, Port p) {
    const uint8_t top[]={0x05,1,0x09,2,0xa1,1,0x85,1,0x75,8,0x95,8,0x81,2};
    const uint8_t pad[]={0xa4,0x85,84,0x95,28,0x81,2,0xb4};
    unsigned pos=sizeof top;
    memcpy(d,top,pos);
    if (p==Pad) {
        memcpy(d+pos,pad,sizeof pad); pos+=sizeof pad;
        const uint8_t config[]={0xc0,0x05,0x0d,0x09,0x0e,0xa1,1,0x85,3,
            0x09,0x52,0x15,0,0x25,10,0x75,16,0x95,1,0xb1,2,0x04};
        memcpy(d+pos,config,sizeof config); pos+=sizeof config;
    }
    d[pos++]=0x0a;d[pos++]=1;d[pos++]=0;
    while (pos+1<reportBytes(p)) { d[pos++]=0x09;d[pos++]=1; }
    assert(pos+1==reportBytes(p));
    d[pos]=0xc0;
}
struct Sensors {
    unsigned condition=0;
    unsigned statusReads=0;
    bool read(unsigned addr,unsigned off,uint32_t &v) {
        if (condition==1) return false;
        // Only version, control and TRDY are reproduced from snapshot 388.
        // Status values below are synthetic: the previous image skipped them.
        const uint32_t ctrl[] = {0x9d60fff9,0x9d603ff9,0x9d603ff9,0x9d63fff9};
        if (addr>=srotBase(0) && addr<=srotBase(3)) {
            assert(off==0 || off==4);
            v=off ? ctrl[(addr-srotBase(0))/4096] : 0x20080000;
            if (off && condition==2) v&=~(1u<<21);
            if (off && condition==3) v&=~(1u<<4);
            if (!off && condition==11) v=0x10080000;
            if (off && condition==12) v|=2;
            if (off && condition==15) v|=(1u<<18);
            if (off && condition==17) v&=~1u;
            if (off && condition==22 && addr==srotBase(0)) v^=1u<<20;
            return true;
        }
        assert(addr>=tmBase(0) && addr<=tmBase(3));
        assert(off==0xe4 || (off>=0xa0 && off<=0xdc && off%4==0));
        if (off==0xe4) v=(condition==4 || condition==9 || condition==10 || condition>=18) ? 0:1;
        else {
            ++statusReads;
            if (condition==24) { v=(1u<<21)|emergencyDC; return true; }
            if (condition==25) { v=(1u<<21)|680u; return true; }
            if (condition>=18) {
                // Snapshot 390 supplied only bank maxima and one final hole.
                // These per-point words and subsequent recovery are synthetic.
                const uint32_t maxima[]={405,417,436,396};
                if (condition==23) { // snapshot 401, synthetic per-point values
                    const uint32_t groups[]={445,458,471,428};
                    v=(1u<<21)|groups[(addr-tmBase(0))/4096];
                    return true;
                }
                v=(1u<<21)|maxima[(addr-tmBase(0))/4096];
                if (addr==tmBase(1) && off==0xa8) {
                    if (condition==18) v=417; // valid bit clear
                    if (condition==20) v=(1u<<21)|limitDC;
                    if (condition==21) return false;
                }
                return true;
            }
            assert(ctrl[(addr-tmBase(0))/4096] & (8u<<((off-0xa0)/4)));
            v=(1u<<21)|483u;
            if (condition==9) v=483; // stable value without VALID
            if (condition==10 && addr==tmBase(0) && off==0xa4) v=0;
            if (condition==13 && addr==tmBase(2) && off==0xa8) return false;
            if (condition==14 && addr==tmBase(0) && off==0xd0) v=0;
            if (condition==16 && addr==tmBase(3) && off==0xd8) v=(1u<<21)|1501;
            if (addr==tmBase(3) && off==0xb4) {
                if (condition==5) v=0;
                if (condition==6) v=(1u<<21)|0xfff;
                if (condition==7 || condition==10) v=(1u<<21)|limitDC;
                if (condition==8) v=(1u<<21)|(limitDC-1);
            }
        }
        return true;
    }
};
static void sensors() {
    Thermal t={};
    assert(Thermal::decode(0xffe)==-2 && Thermal::decode(0x7ff)==2047);
    for (unsigned i=0; i<=17; ++i) {
        Sensors s{i}; t.sample(s); assert(t.safe()==(i==0 || i==4 || i==8));
        assert(t.retryable()==(i==5 || i==9 || i==14));
        if (i==0 || i==4) {
            assert(t.high==483 && t.ready==15 && s.statusReads==50);
            assert(t.trdy==(i==4 ? 0u:15u));
        }
        if (i==7) assert(t.high==limitDC && t.complete());
        if (i==8) assert(t.high==limitDC-1);
        if (i==9) assert(!t.high && !t.ready && s.statusReads==50);
        if (i==10) assert(t.high==limitDC && t.missing(0)==2);
        if (i==13) assert(t.fault==4);
        if (i==14) assert(t.missing(0)==0x1000);
        if (i==2 || i==3 || i==11 || i==12 || i==15 || i==17)
            assert(!s.statusReads && t.rejected==15);
    }
    Sensors partial{18}, live{19};
    t.sample(partial);
    assert(t.reads==50 && !t.safe() && t.high==436 && t.valid[1]==0x7fb);
    assert(t.holes[0][1]==4 && t.missing(1)==4 && t.rounds==1 && !t.trdy);
    t.retry(partial);
    assert(t.retryable() && partial.statusReads==51 && t.holes[1][1]==4);
    t.retry(live);
    assert(t.safe() && t.reads==52 && live.statusReads==1 && t.holes[2][1]==0);
    t.retry(live);
    assert(t.rounds==3 && live.statusReads==1);
    t.sample(partial); // no valid bit from the preceding acquisition
    assert(!t.safe() && t.missing(1)==4 && t.reads==50 && t.rounds==1);
    t.retry(partial); t.retry(partial); t.retry(live);
    assert(!t.safe() && !t.retryable() && t.rounds==3 && t.reads==52);
    for (unsigned i=20; i<=22; ++i) {
        Sensors bad{i};
        t.sample(partial); t.retry(bad); t.retry(live);
        assert(!t.safe() && t.rounds==2 && !t.retryable());
        if (i==20) assert(t.high==limitDC);
        if (i==21) assert(t.fault==2);
        if (i==22) assert(t.rejected==1);
    }
}

struct Model {
    unsigned problem=0, op=0, selected=0, n=0, pop=0, writes=0, sends=0, polls=0, clock=0;
    unsigned cancels=0, aborts=0;
    unsigned txBytes=0, modeWords=0, txDepth=16;
    bool nackMode=false;
    bool fed=false, configured=false;
    bool board401=false, alias=false;
    unsigned failLayout=0, ons[2]={}, resets[2]={}, layouts[2]={};
    uint8_t data[reportMax]={};
    void delay(unsigned us) { assert(us<=50); assert(++polls<5000); }
    bool read(uint32_t a,unsigned r,uint32_t &v) {
        v=0;
        if (problem==1) return false;
        if (board401) {
            if (a>=tlmm && !r) { v=a==pin(67)?0x83:(a==pin(3)?1:0x1c7);return true; }
            if (a==votes) {v=0x8102afd0;return true;}
            if (a==functional) {v=r==0x14?0x100001:0x4000;return true;}
            if (a==engine && r==0x68) {v=0x303;return true;}
            if (a==engine && r==0xe28) {v=32u<<16;return true;}
            if (a==engine && r==0x278) {v=0x702818;return true;}
        }
        if (a>=tlmm) {
            if (r==0 && (a==pin(0)||a==pin(1))) v=problem==2?0:4;
            return true;
        }
        if (a==votes) {assert(r==0x20);v=8;return true;}
        if (a==functional || a==ahb) {if (problem==3) v=0x80000000;return true;}
        assert(a==engine);
        switch (r) {
            case 0x68: v=problem==4?0:0x300;break;
            case 0x40:
                if (problem==5 || (problem==15 && configured) ||
                    (sends && ((problem==13 && !cancels) || (problem==14 && !aborts) || problem==16))) v=1;
                break;
            case 0xe28:v=(problem==6?2:16)<<16;break;
            case 0xe24:v=txDepth<<16;break;
            case 0x48: v=0x21;break;
            case 0x278:v=problem==7?1:0x503018;break;
            case 0x610:
                if (problem==8 || problem>=13) v=0;
                else if (problem==9) v=0x401;
                else if (op==1 && !fed) v=1u<<30;
                else if (op==1 && txBytes==11 && nackMode) v=0x409;
                else if (op==2 && n>inputMax && failLayout==1) v=0x401;
                else if (op==2 && n>inputMax && failLayout==2) v=0;
                else if (op==2 && n>inputMax && n-pop>32 && failLayout!=3) v=1u<<26;
                else v=board401?0x8000081:1;
                break;
            case 0x804:
                if (op==2 && n>inputMax) {
                    v=failLayout==2 ? 0u : failLayout==4 ? 65u : n-pop>32 ? 8u : (n-pop+3)/4;
                    break;
                }
                if (op==2) v=problem==10 ? 0x1ffffff : (problem==11 ? 0 : (n+3)/4);
                break;
            case 0x780:
                for (unsigned i=0;i<4 && pop<n;++i) v|=uint32_t(data[pop++])<<(8*i);
                break;
        }
        return true;
    }
    bool write(unsigned a,unsigned r,uint32_t v) {
        assert(a==engine || (a==votes && r==0x20));
        if (a==votes) { clock=v; assert(v==(8|0x7c0)); return true; }
        ++writes;
        if (r==0x614) configured=true;
        if (r==0x604) {
            assert(sends && problem!=15);
            if (!cancels) { assert(v==4); ++cancels; }
            else { assert(v==2 && !aborts); ++aborts; }
        }
        if (r==0x270) n=v;
        if (r==0x26c) txBytes=v;
        if (r==0x600) {
            op=v>>27; selected=(v>>9)&0x7f;fed=false;
            assert(selected==5 || selected==0x2c);
            if (op==2) {
                pop=0;
                Port p=selected==5?Keys:Pad;
                if (n==30) { desc(data,p); if (alias) put16(data+6,0x24); }
                else if (n>inputMax) {
                    assert(n==reportBytes(p));
                    reportFixture(data,p);
                    ++layouts[p];
                }
            }
            ++sends;
        }
        if (r==0x700) {
            assert(op==1);
            if (txBytes==11) {
                const uint32_t expected[]={0x03330024u,0x00050025u,0x00000303u};
                assert(selected==0x2c && modeWords<3 && v==expected[modeWords]);
                fed=++modeWords==3;
                return true;
            }
            assert(v==0x20 || v==0x21 || v==0x08000024 || v==0x01000024);
            Port p=selected==5?Keys:Pad;
            if (v==0x08000024) ++ons[p];
            if (v==0x01000024) ++resets[p];
            fed=true;
        }
        return problem!=12;
    }
};
static void transfer() {
    for (unsigned i=0; i<17; ++i) {
        Model m{i}; Bus<Model> bus={};
        bool ok=bus.open(m);
        if ((i>=1 && i<=7) || i==12) {
            assert(!ok && !m.sends);
            if (i<8) assert(!m.writes);
            continue;
        }
        assert(ok && m.clock==(8|0x7c0));
        Endpoint k={},p={};
        if (i!=0) {
            assert(!bus.identify(Keys,k) && bus.broken);
            if (i==13 || i==14 || i==16) {
                assert(m.cancels==1 && m.aborts==unsigned(i!=13) && bus.stage==Timeout);
            }
            if (i==15) assert(!m.cancels && !m.aborts && !m.sends && bus.stage==Busy);
            unsigned sends=m.sends;
            assert(!bus.identify(Pad,p) && sends==m.sends);
            continue;
        }
        assert(bus.identify(Keys,k) && k.size==11 && bus.identify(Pad,p) && p.size==31);
        assert(bus.powerOrReset(Keys,k,false) && bus.powerOrReset(Keys,k,true));
        uint8_t b[64]={};
        assert(bus.transfer(Pad,nullptr,0,b,p.size));
        assert(!bus.transfer(Pad,nullptr,0,b,65));
        assert(!bus.transfer(Ports,nullptr,0,b,31));
        assert(!bus.transfer(Keys,b,2,b,30));
        assert(!bus.transfer(Pad,b,4,nullptr,0));
        assert(m.sends==7);
    }
}

static void layoutTests() {
    uint8_t report[reportMax]={};
    for (unsigned i=0; i<Ports; ++i) {
        Port p=Port(i);
        unsigned len=reportBytes(p);
        Model m={}; Bus<Model> link={}; Endpoint e={};
        assert(link.open(m) && !link.readReport(p,report));
        assert(link.identify(p,e) && !link.readReport(Ports,report));
        const uint8_t tx[]={0x21,0};
        assert(!link.transfer(p,tx,2,report,len));
        assert(!link.transfer(p,nullptr,0,report,len));
        assert(link.readReport(p,report) && m.pop==len);
        ReportShape s={};
        assert(s.check(p,report,len) && s.id1==64 && s.id84==(p==Pad?224u:0u));
        assert(s.hasInputMode==(p==Pad));
        assert(link.selectPrecision(s)==(p==Pad));
        assert(m.modeWords==(p==Pad?3u:0u));
        if (p==Pad) {
            m.txDepth=2;
            assert(!link.selectPrecision(s) && !link.broken && m.modeWords==3);
            m.txDepth=16;m.modeWords=0;m.nackMode=true;
            assert(!link.selectPrecision(s) && !link.broken && m.modeWords==3);
            uint8_t read[31]={};
            assert(link.transfer(Pad,nullptr,0,read,sizeof read));
            report[32]=0x53; // Different usage in the same collection.
            assert(s.check(p,report,len) && !s.hasInputMode && !link.selectPrecision(s));
            report[32]=0x52;
        }
        for (unsigned n=0;n<len;++n) assert(!s.check(p,report,n));
        for (unsigned bad : {0xfeu,0xb4u,0xa4u,0x85u,0x07u}) {
            report[len-1]=uint8_t(bad);
            assert(!s.check(p,report,len));
        }
        report[len-1]=0xc0;
        report[11]=255;assert(!s.check(p,report,len));
        report[11]=0;assert(!s.check(p,report,len));
        report[11]=3;assert(s.check(p,report,len)==(p==Pad));
        report[11]=8;report[7]=0;assert(!s.check(p,report,len));
        // Fill all available padding with balanced PUSH/POP. Nesting
        // capacity follows the descriptor length, including on the pad.
        reportFixture(report,p);
        unsigned end=len-1, begin=end;
        while (begin>=2 && report[begin-2]==0x09 && report[begin-1]==1) begin-=2;
        const unsigned pairs=(end-begin)/2;
        assert(pairs>4);
        memset(report+begin,0xa4,pairs);
        memset(report+begin+pairs,0xb4,pairs);
        assert(s.check(p,report,len));
        report[end-1]=0xa4;
        assert(!s.check(p,report,len));
        memset(report,0xa4,len);assert(!s.check(p,report,len));
        uint8_t d[30]={};
        for (unsigned reg : {0u,0x20u,0x22u,0x24u,0xffffu}) {
            desc(d,p);put16(d+6,reg);assert(!e.accept(p,d,sizeof d) && !e.reportReg);
        }
        desc(d,p);put16(d+4,len+1);assert(!e.accept(p,d,sizeof d));
        m.alias=true;
        assert(!link.identify(p,e) && !link.readReport(p,report));
        for (unsigned fail=1; fail<=4; ++fail) {
            Model f={}; f.failLayout=fail;
            Bus<Model> bad={};
            assert(bad.open(f) && bad.identify(p,e));
            assert(!bad.readReport(p,report) && bad.broken && bad.errors==1);
            unsigned sent=f.sends;
            assert(!bad.readReport(p,report) && f.sends==sent);
        }
    }
}

static void packets() {
    uint8_t id[30]={}; Endpoint e={}; desc(id,Keys);
    assert(e.accept(Keys,id,30) && !e.accept(Pad,id,30));
    assert(!e.size && !e.command);
    for (unsigned i=0; i<30; ++i) assert(!e.accept(Keys,id,i));
    id[10]=65; assert(!e.accept(Keys,id,30));
    id[10]=11; id[16]=0x20; assert(!e.accept(Keys,id,30));
    Translator t={}; Output o={};
    uint8_t k[11]={11,0,1,2,0,4,5};
    assert(t.convert(Keys,k,11,o)==Keyboard && o.count==8 && o.bytes[0]==2 && o.bytes[2]==4 && o.bytes[3]==5);
    memset(k+3,0,8); assert(t.convert(Keys,k,11,o)==Keyboard && !o.bytes[2]);
    k[6]=254; assert(t.convert(Keys,k,11,o)==Invalid && !o.count);
    uint8_t m[31]={11,0,1,3,0x81,0x7f};
    assert(t.convert(Pad,m,31,o)==Relative && o.count==pointerBytes && o.bytes[0]==3);
    assert(get16(o.bytes+1)==uint16_t(-127) && get16(o.bytes+3)==127);
    m[4]=0x80;
    assert(t.convert(Pad,m,31,o)==Relative && get16(o.bytes+1)==uint16_t(-128));
    m[0]=31;m[2]=84;m[3]=17;m[6]=0x13;
    put16(m+7,1400);put16(m+9,1300);
    assert(t.convert(Pad,m,31,o)==Precision && o.bytes[0]==1 && o.bytes[1]==0);
    put16(m+7,1403);put16(m+9,1298);
    assert(t.convert(Pad,m,31,o)==Precision && get16(o.bytes+1)==3 && get16(o.bytes+3)==uint16_t(-2));
    put16(m+7,0);put16(m+9,2431);
    assert(t.convert(Pad,m,31,o)==Precision && get16(o.bytes+1)==uint16_t(-1403) && get16(o.bytes+3)==1133);
    m[6]=0x23; put16(m+7,3400);
    assert(t.convert(Pad,m,31,o)==Precision && !o.bytes[1]);
    m[3]=33; m[11]=0x13;
    put16(m+7,0);put16(m+9,0);
    assert(t.convert(Pad,m,31,o)==Precision && o.bytes[0]==1 && !o.bytes[5] && !o.bytes[6]);
    // Small movements must contribute even when each is under a wheel unit.
    int vertical=0,horizontal=0;
    for (unsigned step=1;step<=3528;++step) {
        m[6]=(step&1)?0x13:0x23; m[11]=(step&1)?0x23:0x13;
        put16(m+7,step); put16(m+12,step);
        put16(m+9,step*2431/3528);put16(m+14,step*2431/3528);
        assert(t.convert(Pad,m,31,o)==Precision && !get16(o.bytes+1) && !get16(o.bytes+3));
        vertical+=int8_t(o.bytes[5]); horizontal+=int8_t(o.bytes[6]);
    }
    assert(vertical==-(7940*9/2540) && horizontal==11440*9/2540);
    m[6]=0x33; put16(m+7,0);
    assert(t.convert(Pad,m,31,o)==Precision && !o.bytes[5] && !o.bytes[6] && !t.remX && !t.remY);
    m[6]=m[11];
    assert(t.convert(Pad,m,31,o)==Precision && !t.tracking);
    m[6]=0x32;
    assert(t.convert(Pad,m,31,o)==Precision && !t.tracking);
    m[3]=16; m[6]=0x33; m[11]=0;
    assert(t.convert(Pad,m,31,o)==Precision && !get16(o.bytes+1) && !get16(o.bytes+3) && !o.bytes[0]);
    m[3]=0; assert(t.convert(Pad,m,31,o)==Precision && !o.bytes[0] && !t.tracking);
    m[3]=16;m[6]=3;put16(m+7,3529);assert(t.convert(Pad,m,31,o)==Invalid);
    for (unsigned i=0;i<31;++i) assert(t.convert(Pad,m,i,o)==Invalid);
    m[0]=0; assert(t.convert(Pad,m,31,o)==ResetDone);
    m[0]=m[1]=255;assert(t.convert(Pad,m,31,o)==NoEvent);
    // Every possible prefix length, exact allocation per reported buffer.
    for (unsigned n=2; n<=64; ++n) {
        uint8_t *r=new uint8_t[n]();
        for (unsigned i=0; i<65536; ++i) {
            put16(r,i); if (n>2) r[2]=uint8_t(i%2 ? 84 : 1);
            auto frame=t.convert(Pad,r,n,o);
            if (i>n && i!=65535) assert(frame==Invalid && o.count==0);
        }
        delete[] r;
    }
}
int runThenaUnitTests() {
    sensors(); transfer(); layoutTests(); packets();
    puts("PASS Thena sensor coverage, GENI bounds, HID descriptors and packets");
    return 0;
}
#ifndef THENA_DRIVER_FIXTURE
int main() { return runThenaUnitTests(); }
#endif
