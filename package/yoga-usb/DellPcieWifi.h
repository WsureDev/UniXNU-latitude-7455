// SPDX-License-Identifier: MIT
#pragma once
#include "DellWifi.h"
#include "DellSafety.h"

// Read-only inspection of the firmware handoff. Register references are
// relative to Linux 4282ca8931bb8199f569bb2bb46752b22b6b31f4.
namespace ThenaWifi {
namespace Pcie {
// arch/arm64/boot/dts/qcom/hamoa.dtsi pcie4 (not PCIe6a). Only use the
// first 4 KiB of config, and never take a physical address from hardware.
constexpr uint32_t parf=0x01c08000, dbi=0x7c000000, atu=0x7c001000, cfg=0x7c100000;
constexpr uint32_t dbiBytes=0xf1d, atuBytes=0x1000, configBytes=0x1000;
// Win PnP: segment 4, RP 00:00.0 -> WLAN 01:00.0, Dell NCM825A.
constexpr uint32_t rootId=0x011117cb, wifiId=0x110717cb, wifiSubsystem=0xe0ee105b;
constexpr uint32_t wifiBus=1;

// drivers/pci/controller/dwc/pcie-qcom.c, cfg_sc8280xp -> ops_1_21_0
// uses qcom_pcie_configure_dbi_atu_base() (V2), PARF_LTSSM and LTSSM_EN.
constexpr uint32_t ltssm=0x1b0, ltssmEnable=1u<<8;
constexpr uint32_t dbiBaseLo=0x350, dbiBaseHi=0x354, atuBaseLo=0x634, atuBaseHi=0x638;
constexpr uint32_t slaveSizeLo=0x358, slaveSizeHi=0x35c;

// DesignWare unrolled outbound regions, pcie-designware.h ATU_UNROLL_BASE,
// ATU_REGION_CTRL1/2 and ATU_BUS. Each stride also contains the inbound
// registers at +0x100, which are never touched.
constexpr uint32_t regionStride=1u<<9, enable=1u<<31, cfgShift=1u<<28;
constexpr uint32_t largeRegion=1u<<13, limitHi=0x20;
constexpr uint32_t typeMask=0x1f, memType=0, cfg0=4, cfgTarget=wifiBus<<24;
constexpr uint32_t digest=1u<<8; // ATU_TD (TLP digest, no address change).
constexpr uint32_t dmaBypass=1u<<27; // DWC eDMA/HDMA exclusion, not CPU traffic.
constexpr uint32_t ctrl1=0, ctrl2=4, baseLo=8, baseHi=12, limitLo=16,
                   targetLo=20, targetHi=24;
static_assert(atuBytes%regionStride==0 && atuBytes/regionStride<=32,"outbound bitmap");
// pcie-designware.h PCIE_MSI_ADDR_{LO,HI}, PCIE_MSI_INTR0_*.
// Bank zero is what X1EWifi uses. Its status register is W1C: only read it.
constexpr uint32_t imsiLo=0x820, imsiHi=0x824, imsiEnable=0x828,
                   imsiMask=0x82c, imsiStatus=0x830;
static_assert(imsiStatus+sizeof(uint32_t)<=dbiBytes,"iMSI in RP DBI");

// include/uapi/linux/pci_regs.h. Access aligned dwords through the XNU
// fault guard, then isolate the PCI register fields (no W1C writes).
constexpr uint32_t command=0x04, busNumbers=0x18, subsystem=0x2c, capList=0x34;
constexpr uint32_t memoryEnable=1u<<1, busMaster=1u<<2, hasCaps=1u<<(16+4);
constexpr uint32_t bar0=0x10, bar1=0x14, stdSize=0x100, firstCap=0x40;
constexpr uint32_t bridgeMem=0x20, bridgeMask=0xfff0; // Type 1, 1 MiB granularity.
constexpr uint32_t barAttrs=0xf, nonPrefetchMem64=4;
constexpr uint32_t pmCap=1, msiCap=5, expressCap=0x10, rootType=4, endpointType=0;
constexpr uint32_t msiEnable=1, msiMmc=0x0e, msiMme=0x70, msi64=0x80, msiMaskBit=0x100;
constexpr uint32_t pmControl=4, dStateMask=3;
constexpr uint32_t linkControl=0x10, linkActive=1u<<13, training=1u<<11;
constexpr uint32_t speedMask=0xf, widthMask=0x3f;
constexpr uint32_t aerCap=1, aerUncorrectable=4, aerCorrectable=0x10;

struct Function {
    uint32_t commandStatus=0, pcie=0, portType=0, link=0, msi=0, pm=0, dState=0;
    uint32_t aer=0, ue=0, ce=0, msiControl=0;
};

// hamoa.dtsi pcie4 ranges: 32-bit non-prefetchable MEM, CPU == PCI.
// Snapshot 6581: BAR0 7c400004:0. Windows also reports the same 2 MiB
// allocation on both ends. No BAR sizing write is necessary.
struct Range {
    uint64_t first,last; // inclusive, including a possible 4 GiB boundary
    bool covers(Range r) const {return first<=r.first && r.last<=last;}
    bool intersects(Range r) const {return first<=r.last && r.first<=last;}
};
constexpr Range upstreamMem{0x7c300000,0x7c300000+0x1d00000-1};
constexpr Range sampledBar{Thena::Safety::Wifi::barFirst,Thena::Safety::Wifi::barLast};
inline bool matchesBar(uint32_t lo,uint32_t hi) {
    return (lo&barAttrs)==nonPrefetchMem64 && !hi && (lo&~barAttrs)==sampledBar.first;
}

struct Bridge {
    uint32_t raw;
    Range span() const {
        return {uint64_t(raw&bridgeMask)<<16,(raw&(bridgeMask<<16))|~(bridgeMask<<16)};
    }
    bool reserved() const {return raw&~(bridgeMask|(bridgeMask<<16));}
    bool covers(Range r) const {return !reserved() && span().covers(r);}
};

// Require ONE enabled identity MEM window over the whole requested range.
// Count every overlapping decoder, even non-MEM and partial windows. Never
// infer a route from a disabled slot's stale registers or a slot number.
struct MemRoute {
    Range requested;
    uint32_t hits=0;
    enum State { Unmapped, Malformed, Overlap, WrongType, Attributes, Partial, Translated, Identity };
    State state=Unmapped;
    void add(uint32_t bit,uint32_t c1,uint32_t c2,Range window,uint64_t target) {
        if(!(c2&enable))return;
        if(window.first>window.last)state=Malformed;
        if(!window.intersects(requested))return;
        hits|=bit;
        if(state==Malformed)return;
        if(hits&(hits-1))state=Overlap;
        else if((c1&typeMask)!=memType)state=WrongType;
        // Only attest the ordinary linear mode. Other control bits remain
        // visible in the raw log, without assuming their effects.
        else if((c1&~(largeRegion|digest)) || (c2&~dmaBypass)!=enable)state=Attributes;
        else if(!window.covers(requested))state=Partial;
        else if(target!=window.first)state=Translated;
        else state=Identity;
    }
    const char *status() const {
        switch(state) {
        case Unmapped: return "unmapped";
        case Malformed: return "malformed";
        case Overlap: return "overlap";
        case WrongType: return "type";
        case Attributes: return "attributes";
        case Partial: return "partial";
        case Translated: return "translated";
        case Identity: return "identity";
        }
        return "unknown";
    }
};

struct Parf {
    uint32_t state,dl,dh,al,ah,sl,sh;
    uint64_t space() const {return (uint64_t(sh)<<32)|sl;}
    // Qualcomm: https://lists.openwall.net/linux-kernel/2024/08/14/1591
    // The reset defaults are DBI=0, ATU=0x1000
    // within each SLV_ADDR_SPACE_SIZE block. Linux programs full addresses.
    // Test the actual mask, not an assumed firmware block size.
    bool maps(uint32_t base,uint32_t lo,uint32_t hi) const {
        if(hi)return false;
        if(lo==base)return true;
        const uint64_t size=space();
        return size>=dbiBytes && !(size&(size-1)) && (base&(size-1))==lo;
    }
};

// The extent is the PCI capability address space. Track visited dwords so
// a back edge terminates a malformed list without an arbitrary hop count.
struct Visited {
    uint32_t words[configBytes/sizeof(uint32_t)/32]={};
    bool enter(uint32_t offset) {
        const unsigned dword=offset/sizeof(uint32_t);
        auto &word=words[dword/32];
        const uint32_t bit=1u<<(dword%32);
        if(word&bit)return false;
        word|=bit;
        return true;
    }
};

// Populated only after the full read-only pass. A separate transaction
// must still check the live decoders, both commands and the link.
struct Handoff {
    Function rp{},ep{};
    Bridge bridge{};
    MemRoute route{sampledBar};
    uint32_t barLo=0,barHi=0,buses=0;
    uint64_t slaveBytes=0;
    struct Region { uint32_t control,type,lo,hi,limit,tl,th,upper; };
    Region regions[atuBytes/regionStride]={};
};

template<class Reader> struct Observer {
    Reader &io;
    explicit Observer(Reader &reader):io(reader) {}
    const char *stage="parf";
    bool stop(const char *reason,uint32_t detail=0) {
        io.row("\nThena WLAN stop=%s reason=%s detail=%x\n",stage,reason,detail);
        return false;
    }
    bool read(uint32_t address,uint32_t &v,bool mayBeAllOnes=false) {
        if(!io.read(address,v))return stop("mmio",address);
        if(!mayBeAllOnes && v==~0u)return stop("all-ones",address);
        return true;
    }
    bool clocksOn(const Sample &s,uint32_t mask) {
        const uint32_t missing=mask&~s.cbcrValid;
        if(missing)return stop("clock-unreadable",missing);
        // clk_branch_wait() skips CLK_OFF for HWCG after requesting the
        // clock. An unvoted HWCG setting alone does not establish that.
        const uint32_t halted=mask&s.off&~(s.fsmOn|(s.hwcg&s.voted));
        return !halted || stop("clock-off",halted);
    }
    bool controller(const Sample &s,Parf &p) {
        if(!(s.domainUp&(1u<<Controller)))return stop("controller-not-up");
        if(!(s.domainUp&(1u<<Phy)))return stop("phy-not-up");
        if(!s.resetValid || (s.reset&resetAsserted))return stop("controller-reset",s.reset);
        if(!clocksOn(s,(1u<<Config)|(1u<<Aux)|(1u<<NorthAhb)))return false;
        if(!read(parf+ltssm,p.state) || !read(parf+dbiBaseLo,p.dl) || !read(parf+dbiBaseHi,p.dh) ||
           !read(parf+atuBaseLo,p.al) || !read(parf+atuBaseHi,p.ah) ||
           !read(parf+slaveSizeLo,p.sl) || !read(parf+slaveSizeHi,p.sh))return false;
        io.row("\nThena WLAN parf ltssm=%x dbi=%x:%x atu=%x:%x space=%x:%x\n",
               p.state,p.dh,p.dl,p.ah,p.al,p.sh,p.sl);
        stage="rp";
        if(!p.maps(dbi,p.dl,p.dh))return stop("dbi-route",p.dl);
        // Keep the shared NorthSf CBCR as telemetry. Linux x1e80100.c
        // models CPU -> xs_pcie_4 separately from xm_pcie_4 -> north ANOC.
        // No per-edge CLK_OFF contract is documented there. Both Yoga's
        // X1EWifiProbe and Latitude 7455 (sqlsec/Snapdragon-Hackintosh
        // issue 107) read DBI without changing the firmware clock votes.
        return clocksOn(s,(1u<<Slave)|(1u<<Master)|(1u<<SlaveQ2A));
    }
    bool capabilities(uint32_t base,Function &f) {
        if(!(f.commandStatus&hasCaps))return stop("cap-list-absent");
        Visited visited;
        uint32_t v;
        if(!read(base+capList,v))return false;
        for(uint32_t p=v&0xff; p; p=(v>>8)&0xff) {
            if(p<firstCap || p%4 || !visited.enter(p))return stop("cap-pointer",p);
            if(!read(base+p,v))return false;
            switch(v&0xff) {
            case expressCap:
                if(f.pcie || p+linkControl+4>stdSize)return stop("pcie-cap",p);
                f.pcie=p;
                f.portType=(v>>20)&0xf;
                break;
            case pmCap: f.pm=p; break;
            case msiCap:
                if(f.msi)return stop("msi-cap",p);
                f.msi=p;
                f.msiControl=v>>16;
                break;
            }
        }
        if(!f.pcie || f.portType!=(base==dbi ? rootType : endpointType))
            return stop("pcie-type",f.pcie ? f.portType : ~0u);
        if(f.pm) {
            if(f.pm+pmControl+4>stdSize)return stop("pm-cap",f.pm);
            if(!read(base+f.pm+pmControl,v))return false;
            f.dState=v&dStateMask;
        }
        if(!read(base+f.pcie+linkControl,v))return false;
        f.link=v>>16;
        io.row("\nThena WLAN %s pcie=%x lnksta=%x gen=%u width=%u pm=%x dstate=%s msi=%x\n",
               stage,f.pcie,f.link,f.link&speedMask,(f.link>>4)&widthMask,f.pm,
               !f.pm ? "unknown" : f.dState==0 ? "D0" : f.dState==1 ? "D1" :
               f.dState==2 ? "D2" : "D3",f.msi);
        if(f.msi) {
            // MMC and MME are the encoded exponents, not vector counts.
            const uint32_t ctl=f.msiControl;
            io.row("\nThena WLAN %s msi_ctrl=%x enable=%u mmc=%u mme=%u addr64=%u maskbit=%u\n",
                   stage,ctl,ctl&msiEnable,(ctl&msiMmc)>>1,(ctl&msiMme)>>4,
                   unsigned(!!(ctl&msi64)),unsigned(!!(ctl&msiMaskBit)));
        }
        // PCI_EXT_CAP_NEXT is an absolute 12-bit byte offset. The RP DBI
        // resource ends before the ELBI resource on the same 4 KiB page.
        const uint32_t end=base==dbi ? dbiBytes : configBytes;
        for(uint32_t p=stdSize; p; p=v>>20) {
            if(p<stdSize || p%4 || p+4>end || !visited.enter(p))return stop("ext-pointer",p);
            if(!read(base+p,v))return false;
            if(!v)break;
            if((v&0xffff)!=aerCap)continue;
            if(p+aerCorrectable+4>end)return stop("aer-range",p);
            f.aer=p;
            if(!read(base+p+aerUncorrectable,f.ue) || !read(base+p+aerCorrectable,f.ce))return false;
            break;
        }
        if(f.aer)io.row("\nThena WLAN %s aer=%x ue=%x ce=%x\n",stage,f.aer,f.ue,f.ce);
        else io.row("\nThena WLAN %s aer=absent\n",stage);
        return true;
    }
    bool linkUp(uint32_t link) {
        if(!(link&linkActive))return stop("link-down",link);
        if(link&training)return stop("link-training",link);
        if(!(link&speedMask) || !((link>>4)&widthMask))return stop("link-invalid",link);
        return true;
    }
    bool rootWindows(Bridge &bridge) {
        if(!read(dbi+bridgeMem,bridge.raw))return false;
        const Range span=bridge.span();
        io.row("\nThena WLAN rp mem=%x base=%x limit=%x state=%s bar=%u upstream=%u\n",
               bridge.raw,uint32_t(span.first),uint32_t(span.last),
               bridge.reserved() ? "reserved" : span.first>span.last ? "disabled" : "open",
               unsigned(bridge.covers(sampledBar)),unsigned(bridge.covers(upstreamMem)));
        // All-ones can be legitimate here (e.g. a fully masked bank).
        // Log the raw handoff. No assumption about MSI delivery or ownership.
        uint32_t lo,hi,en,mask,status;
        if(!read(dbi+imsiLo,lo,true) || !read(dbi+imsiHi,hi,true) ||
           !read(dbi+imsiEnable,en,true) || !read(dbi+imsiMask,mask,true) ||
           !read(dbi+imsiStatus,status,true))return false;
        io.row("\nThena WLAN rp imsi addr=%x:%x en0=%x mask0=%x status0=%x\n",
               hi,lo,en,mask,status);
        return true;
    }
    bool window(MemRoute &bar,MemRoute &upstream,Handoff &handoff) {
        // No fixed Yoga region index. A single enabled outbound window
        // must route this entire page to the directly attached 01:00.0.
        bool routed=false;
        uint32_t disabled=0,enabled=0,mem=0;
        for(uint32_t o=0;o<atuBytes;o+=regionStride) {
            const uint32_t r=atu+o;
            const uint32_t bit=1u<<(o/regionStride);
            uint32_t c1,c2,lo,hi,limit,tl,th;
            if(!read(r+ctrl2,c2))return false;
            auto &region=handoff.regions[o/regionStride];
            region.control=c2;
            if(!(c2&enable)) {
                disabled|=bit;
                if(c2)io.row("\nThena WLAN atu ob=%u disabled=1 ctrl2=%x\n",o/regionStride,c2);
                continue;
            }
            enabled|=bit;
            if(!read(r+ctrl1,c1) || !read(r+baseLo,lo) || !read(r+baseHi,hi) ||
               !read(r+limitLo,limit,true) || !read(r+targetLo,tl) || !read(r+targetHi,th))return false;
            io.row("\nThena WLAN atu ob=%u ctrl1=%x ctrl2=%x base=%x:%x limit=%x target=%x:%x\n",
                   o/regionStride,c1,c2,hi,lo,limit,th,tl);
            // An inclusive limit ending on a 4 GiB boundary legitimately
            // has an all-ones low dword. Upper limit applies to large windows.
            uint32_t upper=hi;
            if(c1&largeRegion) {
                if(!read(r+limitHi,upper))return false;
                io.row("\nThena WLAN atu ob=%u limit_hi=%x\n",o/regionStride,upper);
            }
            const uint64_t last=(uint64_t(upper)<<32)|limit;
            region={c2,c1,lo,hi,limit,tl,th,upper};
            const Range source{(uint64_t(hi)<<32)|lo,last};
            const uint64_t target=(uint64_t(th)<<32)|tl;
            if((c1&typeMask)==memType)mem|=bit;
            bar.add(bit,c1,c2,source,target);
            upstream.add(bit,c1,c2,source,target);
            if(hi || lo>cfg+configBytes-1 || last<cfg)continue;
            if(routed)return stop("cfg-overlap",o);
            if((c1&typeMask)!=cfg0 || (c2&cfgShift))return stop("cfg-type",o);
            if(lo>cfg || last<cfg+configBytes-1)return stop("cfg-partial",o);
            if(th || uint64_t(tl)+(cfg-lo)!=cfgTarget)return stop("cfg-target",o);
            routed=true;
        }
        io.row("\nThena WLAN atu enabled=%x disabled=%x mem=%x bar=%s bar_hits=%x upstream=%s upstream_hits=%x\n",
               enabled,disabled,mem,bar.status(),bar.hits,upstream.status(),upstream.hits);
        return routed || stop("cfg-unmapped");
    }
    bool inspect(const Sample &s,Handoff &handoff) {
        Parf p;
        if(!controller(s,p))return false;
        Function rp,ep;
        uint32_t id,buses;
        if(!read(dbi,id))return false;
        if(id!=rootId)return stop("root-id",id);
        if(!read(dbi+command,rp.commandStatus) || !read(dbi+busNumbers,buses))return false;
        if((rp.commandStatus&0xffff)==0xffff)return stop("command",rp.commandStatus);
        io.row("\nThena WLAN rp id=%x cmd=%x bme=%u buses=%x\n",id,rp.commandStatus&0xffff,
               unsigned(!!(rp.commandStatus&busMaster)),buses);
        Bridge bridge;
        if(!capabilities(dbi,rp) || !rootWindows(bridge))return false;
        stage="atu";
        if(!p.maps(atu,p.al,p.ah))return stop("atu-route",p.al);
        if(!(p.state & ltssmEnable))return stop("ltssm-disabled",p.state);
        // Reject a slave block in which a lower register page aliases
        // the CFG0 page, even if the outbound window itself looks valid.
        const uint64_t mask=p.space()-1;
        if(!p.space() || (p.space()&mask) || (dbi&mask)==(cfg&mask) || (atu&mask)==(cfg&mask))
            return stop("cfg-alias",p.sl);
        if((buses&0xff) || ((buses>>8)&0xff)!=wifiBus || ((buses>>16)&0xff)<wifiBus)
            return stop("bus-routing",buses);
        const unsigned requiredPins=(1u<<Rail)|(1u<<Wlan)|(1u<<PerstN);
        if(requiredPins&~s.drivenHigh)return stop("pins-not-high",requiredPins&~s.drivenHigh);
        MemRoute bar{sampledBar},upstream{upstreamMem};
        if(!clocksOn(s,1u<<Pipe) || !linkUp(rp.link) || !window(bar,upstream,handoff))return false;
        stage="ep";
        // Recheck immediately before generating a downstream config read.
        uint32_t v;
        if(!read(dbi+rp.pcie+linkControl,v) || !linkUp(v>>16))return false;
        if(!read(cfg,id))return false;
        if(id!=wifiId)return stop("endpoint-id",id);
        uint32_t sub,lo,hi;
        if(!read(cfg+subsystem,sub))return false;
        if(sub!=wifiSubsystem)return stop("subsystem",sub);
        if(!read(cfg+command,ep.commandStatus))return false;
        if((ep.commandStatus&0xffff)==0xffff)return stop("command",ep.commandStatus);
        if(!read(cfg+bar0,lo) || !read(cfg+bar1,hi))return false;
        io.row("\nThena WLAN ep id=%x sub=%x cmd=%x bme=%u bar0=%x bar1=%x\n",id,sub,
               ep.commandStatus&0xffff,unsigned(!!(ep.commandStatus&busMaster)),lo,hi);
        if(!capabilities(cfg,ep))return false;
        // Report static routing separately from both memory decode enables.
        // None of these observations authorizes a BAR or DMA transaction.
        const bool match=matchesBar(lo,hi);
        io.row("\nThena WLAN mem bar_match=%u bar_route=%u upstream_route=%u rp_mse=%u ep_mse=%u\n",
               unsigned(match),unsigned(match && bar.state==MemRoute::Identity && bridge.covers(sampledBar)),
               unsigned(upstream.state==MemRoute::Identity && bridge.covers(upstreamMem)),
               unsigned(!!(rp.commandStatus&memoryEnable)),unsigned(!!(ep.commandStatus&memoryEnable)));
        io.row("\nThena WLAN enumerated=1 rp_bme=%u ep_bme=%u read_only=1\n",
               unsigned(!!(rp.commandStatus&busMaster)),unsigned(!!(ep.commandStatus&busMaster)));
        handoff.rp=rp;handoff.ep=ep;handoff.bridge=bridge;handoff.route=bar;
        handoff.barLo=lo;handoff.barHi=hi;handoff.buses=buses;handoff.slaveBytes=p.space();
        return true;
    }
};
} // namespace Pcie
} // namespace ThenaWifi
