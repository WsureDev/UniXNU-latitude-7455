// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include "DellSafety.h"

// Retain only two numeric summaries from the latest validated log. No change
// to the two-slot container, sector count or the atomic commit procedure.
// The previous payload is untrusted. It never affects the boot or the guard.
namespace DellHistory {
struct Row {
    uint64_t first;
    unsigned ms,peak,key,pad,copy,stop;
    bool valid(uint64_t last) const {
        // Unbounded desktop runs can outlive the old timed profiles. Trust
        // only representable counters, chronological fields and known stop codes.
        return first && first<=last && peak>=Thena::Safety::sensorMinDC &&
               peak<=Thena::Safety::sensorMaxDC && copy<=ms && stop<=4;
    }
};
struct Reader {
    Row slots[2];
    // Maximum serialized field widths of the two u64 and six u32 values.
    char line[sizeof("[18446744073709551615us] Thena trail first=18446744073709551615"
                     " ms=4294967295 peak=4294967295 key=4294967295 pad=4294967295"
                     " copy=4294967295 stop=4294967295")];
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
