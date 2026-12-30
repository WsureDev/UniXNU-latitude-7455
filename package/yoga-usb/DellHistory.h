// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Retain only two numeric summaries from the latest validated log. No change
// to the two-slot container, sector count or the atomic commit procedure.
// The previous payload is untrusted. It never affects the boot or the guard.
namespace DellHistory {
struct Row {
    uint64_t first;
    unsigned ms,peak,key,pad,copy,stop;
    bool valid(uint64_t last) const {
        const unsigned maxMs = (stop == 1) ? 1081000u : 864000000u;
        return first && first<=last && ms<=maxMs && peak>=50 && peak<=1500 &&
               key<=1000000 && pad<=1000000 && copy<=ms && stop<=4;
    }
};
struct Reader {
    Row slots[2];
    char line[192];
    unsigned len;
    static bool take(const char *&p,const char *s) {
        while(*s)if(*p++!=*s++)return false;
        return true;
    }
    static bool number(const char *&p,uint64_t &v) {
        if(*p<'0'||*p>'9')return false;
        v=0;
        do {
            unsigned n=*p++-'0';
            if(v>(UINT64_MAX-n)/10)return false;
            v=v*10+n;
        } while(*p>='0'&&*p<='9');
        return true;
    }
    static bool field(const char *&p,const char *tag,unsigned &v) {
        uint64_t n;
        if(!take(p,tag)||!number(p,n)||n>UINT32_MAX)return false;
        v=unsigned(n);return true;
    }
    void finish(uint64_t last) {
        if(!len || len>=sizeof(line))return;
        line[len]=0;
        const char *p=line;
        uint64_t stamp;
        Row r={};
        if(!take(p,"[")||!number(p,stamp)||!take(p,"us] Thena trail first=")||!number(p,r.first)||
           !field(p," ms=",r.ms)||!field(p," peak=",r.peak)||!field(p," key=",r.key)||
           !field(p," pad=",r.pad)||!field(p," copy=",r.copy)||!field(p," stop=",r.stop)||
           p!=line+len || !r.valid(last))return;
        if(r.first<slots[1].first)return;
        if(r.first>slots[1].first)slots[0]=slots[1];
        else if(slots[1].stop || r.ms<slots[1].ms || r.peak<slots[1].peak ||
                r.key<slots[1].key || r.pad<slots[1].pad ||
                (slots[1].copy && r.copy!=slots[1].copy))return;
        slots[1]=r;
    }
    void feed(const uint8_t *buf,unsigned size,uint64_t last) {
        for(unsigned i=0;i<size;++i) {
            if(buf[i]=='\n'){finish(last);len=0;}
            else if(len<sizeof(line))line[len++]=char(buf[i]);
        }
    }
};
}
