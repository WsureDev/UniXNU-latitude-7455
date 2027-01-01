// SPDX-License-Identifier: BSD-2-Clause-Patent
// Execute the actual board copy on ordinary guarded buffers. This does not
// emulate a physical refresh or assume how quickly a panel can be written.
#include "DellFrame.h"
#include "YogaXr10.h"
#include "DellHistory.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using std::string;
using std::vector;
static void paint(uint32_t width,uint32_t height,bool xr,unsigned offset) {
    const uint64_t rgb=uint64_t(width)*4*height,alloc=rgb+rgb/4,mem=alloc+16384;
    assert(dellCacheExtent(width,height,width*4,alloc,mem,true)==(dellPanelSize(width,height)?rgb:mem));
    assert(dellCacheExtent(width,height,width*4,alloc,mem,false)==mem);
    assert(dellCacheExtent(width,height,width*4+4,alloc,mem,true)==mem);
    assert(dellCacheExtent(width,height,width*4,rgb-1,mem,true)==mem);
    assert(dellCacheExtent(width,height,width*4,mem+1,mem,true)==mem);
    assert(dellCacheExtent(width,height-1,width*4,alloc,mem,true)==mem);
    assert(!dellCanReuse(true,3,4,xr,xr) && !dellCanReuse(true,3,3,xr,!xr));
    const size_t stride=width+16;
    const uint32_t guard=0x71561234u, mark=0xff3388ccu;
    const size_t visible=uint64_t(width)*height*4, bytes=4*stride*height;
    vector<uint32_t> in(stride*height+1,0),out(stride*height+offset+1,guard);
    vector<uint32_t> shadow(visible/4+2,guard),expected(out);
    auto *dst=out.data()+offset;
    auto *ref=expected.data()+offset;
    bool prior=xr;
    const auto draw=[&](bool valid,bool mode) {
        const bool reuse=dellCanReuse(valid,3,3,prior,mode);
        prior=mode;
        return dellCopyChanged(dst,bytes,stride*4,in.data(),bytes,stride*4,width,height,
                               shadow.data()+1,visible,reuse,mode);
    };
    const auto reference=[&](bool mode) {
        if(mode)assert(yogaCopyXr10Rows(ref,bytes,stride*4,in.data(),bytes,stride*4,width,height));
        else assert(native_legacy_copy_pixels(ref,bytes,stride*4,in.data(),bytes,stride*4,width,height));
        assert(out==expected && shadow.front()==guard && shadow.back()==guard);
    };
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
        in[y*stride+x]=0x00112233u;
    assert(draw(false,xr)==visible);
    reference(xr);
    assert(!draw(true,xr));
    // The mapping need not be readable. A forced invalidation must repaint it.
    dst[0]=guard;assert(!draw(true,xr) && dst[0]==guard);
    assert(draw(false,xr)==visible);reference(xr);
    const auto cursor=[&](unsigned x,unsigned y,uint32_t v) {
        for(unsigned j=y;j<y+32;++j)for(unsigned i=x;i<x+32;++i)in[stride*j+i]=v;
    };
    cursor(17,1,mark);assert(draw(true,xr)==4096);reference(xr);
    cursor(17,1,0x00112233u);cursor(width-32,height-32,mark);
    const uint64_t moved=draw(true,xr);assert(moved==8192);reference(xr);
    assert(!draw(true,xr));
    // Check all 32 bit positions at every index in a tile. In XR10 the
    // top pair and low pair of each channel must never touch the GOP.
    for(unsigned bit=0;bit<32;++bit) {
        const uint32_t toggle=uint32_t(1)<<bit;
        const bool visibleBit=!xr || (bit<30 && bit%10>=2);
        for(unsigned x=0;x<16;++x)in[x]^=toggle;
        assert(draw(true,xr)==(visibleBit?64u:0u));
        reference(xr);
    }
    assert(draw(true,!xr)==visible);
    reference(!xr);
    assert(draw(true,xr)==visible);
    reference(xr);
    // Random sparse edits and format transitions, including first/last pixels.
    uint32_t r=17;
    for(unsigned iteration=0;iteration<7;++iteration){
        for(unsigned i=0;i<230;++i){
            r=r*1664525u+1013904223u;
            in[stride*((r>>16)%height)+(r%width)]=r;
        }
        in[0]=r;in[(height-1)*stride+width-1]=~r;
        const bool mode=iteration<3?xr:!xr;
        const uint64_t n=draw(true,mode);
        assert(n<=visible && (iteration!=3 || n==visible));reference(mode);
    }
    const auto reject=[&](size_t d,size_t s,size_t old,unsigned w,void *back) {
        assert(dellCopyChanged(dst,d,stride*4,in.data(),s,stride*4,w,height,
                               back,old,true,xr)==UINT64_MAX);
    };
    reject(bytes-1,bytes,visible,width,shadow.data()+1);
    reject(bytes,bytes-1,visible,width,shadow.data()+1);
    reject(bytes,bytes,visible-1,width,shadow.data()+1);
    reject(bytes,bytes,visible,width-1,shadow.data()+1);
    reject(bytes,bytes,visible,width,nullptr);
    reject(bytes,bytes,visible,width,reinterpret_cast<uint8_t *>(shadow.data())+1);
    assert(out==expected);
    std::printf("PASS %s %ux%u full=%llu moved=%llu unchanged=0 padding+fallback+format changes\n",
        xr?"XR10":"BGRA",width,height,(unsigned long long)visible,(unsigned long long)moved);
}
// Alternate aligned and word-aligned destination rows. Both source and
// shadow start four bytes off a pair boundary. Keep different colours in
// adjacent lanes so swapped words or cross-lane XR10 shifts are visible.
static void pairs(bool xr) {
    constexpr unsigned width=32,height=3,inStride=width+2,outStride=width+1;
    constexpr unsigned count=width*height;
    constexpr uint32_t poison=0x917baffe;
    alignas(uint64_t) uint32_t source[1+inStride*height]={};
    alignas(uint64_t) uint32_t shadow[1+count+1]={};
    alignas(uint64_t) uint32_t screen[2+outStride*height+1]={};
    uint32_t *in=source+1,*out=screen+2,*back=shadow+1;
    shadow[0]=shadow[count+1]=poison;
    for(auto &v:screen)v=poison;
    for(unsigned i=0;i<inStride*height;++i)in[i]=0x53ac109fu*(i+1);
    auto draw=[&](bool valid) {
        return dellCopyChanged(out,4*outStride*height,4*outStride,
                               in,4*inStride*height,4*inStride,width,height,
                               back,4*count,valid,xr);
    };
    auto pixel=[&](uint32_t p) {
        return xr ? 0xff000000u | ((p>>2)&255u) | (((p>>12)&255u)<<8) | (((p>>22)&255u)<<16) : p;
    };
    auto guards=[&]() {
        assert(shadow[0]==poison && shadow[count+1]==poison);
        assert(screen[0]==poison && screen[1]==poison && out[outStride*height]==poison);
        for(unsigned y=0;y<height;++y)assert(out[y*outStride+width]==poison);
    };
    for(bool valid:{false,true}) {
        if(valid)for(unsigned i=0;i<inStride*height;++i)in[i]=~in[i];
        assert(draw(valid)==4*count);
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto p=in[y*inStride+x];
            assert(out[y*outStride+x]==pixel(p) && back[y*width+x]==p);
        }
        guards();
        assert(draw(true)==0);
    }
    // Mark clean neighbours in the mock GOP. A wider store on either
    // single-lane edit would silently overwrite those marks. XR10 changes
    // in discarded bits alone must leave them untouched, including at edges.
    for(unsigned lane:{0u,1u}) {
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            out[y*outStride+x]=poison;
            if((x&1)==lane)in[y*inStride+x]^=1u<<2;
            else if(xr)in[y*inStride+x]^=0xc0300c03u;
        }
        assert(draw(true)==4*(count/2));
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto expected=(x&1)==lane ? pixel(in[y*inStride+x]) : poison;
            assert(out[y*outStride+x]==expected);
        }
        guards();
        assert(draw(true)==0);
    }
    std::printf("PASS %s paired full and dirty writes, alternating alignment, untouched neighbours\n",
                xr?"XR10":"BGRA");
}
static void summaries() {
    {
        DellHistory::Row extended={1,1080200,642,7,913,179999,1};
        assert(extended.valid(1));
        extended.ms=1081001;
        assert(extended.valid(1));
        extended.ms=8162228; // Real unlimited run, USB snapshot 5500.
        extended.key=extended.pad=UINT32_MAX;
        assert(extended.valid(1));
    }
    const string a="[128us] Thena trail first=537 ms=64670 peak=646 key=0 pad=0 copy=60343 stop=0\n";
    const string b="[999us] Thena trail first=537 ms=90000 peak=646 key=3 pad=834 copy=60343 stop=0\n";
    const string c="[4us] Thena trail first=584 ms=120001 peak=622 key=2 pad=5 copy=56 stop=1\n";
    const string d="[42us] Thena trail first=684 ms=550 peak=330 key=0 pad=0 copy=0 stop=0\n";
    const string both=string(511,'?')+"\n"+a+b+a+c;
    auto feed=[](DellHistory::Reader &r,const string &s){
        r.feed(reinterpret_cast<const uint8_t *>(s.data()),unsigned(s.size()),700);
    };
    for(size_t split=0;split<=both.size();++split){
        DellHistory::Reader r={};
        feed(r,both.substr(0,split));feed(r,both.substr(split));
        assert(r.slots[0].first==537 && r.slots[0].key==3 && r.slots[0].pad==834);
        assert(r.slots[1].first==584 && r.slots[1].stop==1 && r.slots[1].peak==622);
        feed(r,d);assert(r.slots[0].first==584 && r.slots[1].first==684);
    }
    for(const auto &pair:vector<std::pair<string,string>>{
        {"537","0"},{"537","701"},{"537","18446744073709551616"},{"64670","1"},
        {"64670","4294967297"},{"key=0","key=-1"},{"peak=646","peak=49"},
        {"pad=0","pad=4294967296"},{"copy=60343","copy=70000"},{"stop=0","stop=8"},
        {"stop=0","stop=0 secret"},{"stop=0","stop=0"+string(1,'\0')+"9"},{"\n",""}}) {
        DellHistory::Reader r={};string bad=a;
        bad.replace(a.find(pair.first),pair.first.size(),pair.second);feed(r,bad);
        assert(!r.slots[1].first);
    }
    std::printf("PASS bounded numeric history, %zu splits, stale, truncated, oversized and out-of-order rows\n",both.size()+1);
}
int main(){
    assert(dellPanelSize(2560,1596)&&dellPanelSize(2560,1600)&&!dellPanelSize(2944,1840));
    summaries();
    for(bool xr:{false,true}) {
        pairs(xr);
        paint(96,67,xr,1);paint(2560,1596,xr,2);paint(2560,1600,xr,1);
    }
}
