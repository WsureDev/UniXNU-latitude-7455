// SPDX-License-Identifier: BSD-2-Clause-Patent
// Ordinary RAM, not an emulation of a GOP aperture. Compare to the exact
// desktop baseline with both execution orders, checking every resulting pixel.
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "DellFrame.h"
namespace baseline {
#include "DesktopBaseline.h"
}

using Pixels=std::vector<uint32_t>;
constexpr unsigned width=2560,height=1596,pixels=width*height;
constexpr uint64_t bytes=uint64_t(pixels)*sizeof(uint32_t);
struct Frame {
    Pixels dst=Pixels(pixels),shadow=Pixels(pixels);
    std::vector<unsigned long long> ns;
};
static unsigned long long median(std::vector<unsigned long long> v) {
    std::sort(v.begin(),v.end());
    return (v[v.size()/2]+v[(v.size()-1)/2])/2;
}
static void compare(const char *name,unsigned edits,bool valid,unsigned long rounds) {
    Frame before,after;
    Pixels input(pixels);
    auto draw=[&](Frame &frame,auto copy,bool reuse) {
        auto t=std::chrono::steady_clock::now();
        auto n=copy(frame.dst.data(),bytes,width*4,input.data(),bytes,width*4,
                    width,height,frame.shadow.data(),bytes,reuse,true);
        auto e=std::chrono::steady_clock::now();
        assert(n==(reuse ? uint64_t(edits)*4 : bytes));
        frame.ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(e-t).count());
    };
    draw(before,baseline::dellCopyChanged,false);
    draw(after,dellCopyChanged,false);
    before.ns.clear();after.ns.clear();
    for(unsigned long i=0;i<rounds;++i) {
        for(unsigned j=0;j<edits;++j)input[j]^=0x3fcff3fcu;
        if(i%2) {
            draw(after,dellCopyChanged,valid);draw(before,baseline::dellCopyChanged,valid);
        } else {
            draw(before,baseline::dellCopyChanged,valid);draw(after,dellCopyChanged,valid);
        }
        assert(before.dst==after.dst && before.shadow==after.shadow);
    }
    std::printf("PASS %s pixels=%u pairs=%lu baseline_ns=%llu candidate_ns=%llu\n",
                name,edits,rounds,median(before.ns),median(after.ns));
}
int main(int argc,char **argv) {
    if(argc!=2)return 1;
    char *end=nullptr;
    const auto rounds=std::strtoul(argv[1],&end,10);
    if(!rounds || *end || argv[1][0]=='-' || rounds%2)return 1; // balance A/B and B/A
    compare("first",pixels,false,rounds);
    compare("dense",pixels,true,rounds);
    compare("half",pixels/2,true,rounds);
    compare("single",1,true,rounds);
    compare("same",0,true,rounds);
}
