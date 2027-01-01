// SPDX-License-Identifier: MIT
// Native IOHIDFamily bridge for this Latitude 7455 only. No synthetic key
// injection, report logging, ACPI emulation or replacement of system services.
#include "DellMultitouch.h"
#include "DellSafety.h"
#include <libkern/c++/OSIterator.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/thread.h>
#include <mach/kmod.h>

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
extern kern_return_t OSKextLoadKextWithIdentifier(const char *);
void dell_hid_ctor(void) __asm__("__GLOBAL__sub_I_DellHid.cpp");
unsigned dell_input_mask(void);
bool dell_precision_ready(void);
void dell_input_pump(unsigned,bool (*)(unsigned,const uint8_t *,unsigned));
void dell_hid_launch(void);
void dell_bootlog_row(const char *,unsigned);
void dell_mt_status(void);
bool dell_mt_report(Thena::Frame,const uint8_t *,unsigned,uint64_t);
void dell_hid_checkpoint(Thena::HidStage);
}
static_assert(sizeof(IOHIDDevice)==DELL_HID_SIZE,"IOHIDDevice header and target size must agree");

namespace {
namespace mt=Thena::MT;
struct TouchStats {
    unsigned started,top,stack,features,native,tails,fallback,errors,peak;
};
TouchStats stats;
void add(unsigned &v) { __atomic_add_fetch(&v,1u,__ATOMIC_RELAXED); }
unsigned value(const unsigned &v) { return __atomic_load_n(&v,__ATOMIC_RELAXED); }
void save(unsigned &v,unsigned n) { __atomic_store_n(&v,n,__ATOMIC_RELAXED); }
enum Stack : unsigned { Interface=1, Driver=2, Device=4, Client=8 };
}

// One checked IOHIDDevice vtable, three independent instances. The
// keyboard and ordinary pointer are both started before the MT bridge.
class DellThenaHID : public IOHIDDevice {
    OSDeclareDefaultStructors(DellThenaHID)
    bool isPad=false, isMT=false;
    uint8_t query=0;
    IOWorkLoop *loop=nullptr;
    IOCommandGate *gate=nullptr;
    static IOReturn deliver(OSObject *target,void *data,void *len,void *,void *) {
        auto *self=OSDynamicCast(DellThenaHID,target);
        if (!self || !data) return kIOReturnBadArgument;
        auto *md=IOBufferMemoryDescriptor::withBytes(data,reinterpret_cast<uintptr_t>(len),kIODirectionNone);
        if (!md) return kIOReturnNoMemory;
        const auto rc=self->handleReport(md,kIOHIDReportTypeInput,0);
        md->release();
        return rc;
    }
    void removeGate() {
        if (gate && loop) loop->removeEventSource(gate);
        OSSafeReleaseNULL(gate);
    }
public:
    using IOHIDDevice::getReport;
    using IOHIDDevice::setReport;
    void select(unsigned i) { isPad=i==Thena::Pad; isMT=i==Thena::Ports; }
    IOWorkLoop *getWorkLoop() const override {return loop;}
    OSString *newTransportString() const override {return OSString::withCString("I2C");}
    OSString *newProductString() const override {
        if (isMT) return OSString::withCString("Latitude 7455 Multitouch");
        return OSString::withCString(isPad ? "Latitude 7455 Touchpad" : "Latitude 7455 Keyboard");
    }
    OSNumber *newVendorIDNumber() const override {return OSNumber::withNumber(isMT?mt::VENDOR:(isPad?0x04f3:0x6243),32);}
    OSNumber *newProductIDNumber() const override {return OSNumber::withNumber(isMT?mt::PRODUCT:(isPad?0x32fb:0),32);}
    OSNumber *newVersionNumber() const override {
        return isMT ? OSNumber::withNumber(mt::VERSION,32) : IOHIDDevice::newVersionNumber();
    }
    OSNumber *newReportIntervalNumber() const override {
        return isMT ? OSNumber::withNumber(Thena::Safety::normalPollMs*1000u,32) : IOHIDDevice::newReportIntervalNumber();
    }
    IOReturn newReportDescriptor(IOMemoryDescriptor **d) const override {
        if (!d) return kIOReturnBadArgument;
        *d=isMT ? IOBufferMemoryDescriptor::withBytes(mt::kDescriptor,sizeof mt::kDescriptor,kIODirectionOutIn)
                 : isPad ? IOBufferMemoryDescriptor::withBytes(Thena::pointerDescriptor,sizeof Thena::pointerDescriptor,kIODirectionNone)
                 : IOBufferMemoryDescriptor::withBytes(Thena::keyboardDescriptor,sizeof Thena::keyboardDescriptor,kIODirectionNone);
        return *d ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    IOReturn getReport(IOMemoryDescriptor *md,IOHIDReportType type,IOOptionBits opt) override {
        if (!isMT || !md || type!=kIOHIDReportTypeFeature) return kIOReturnUnsupported;
        add(stats.features);
        uint8_t buf[mt::MAX_FEATURE];
        const auto n=mt::feature(uint8_t(opt),__atomic_load_n(&query,__ATOMIC_RELAXED),buf,sizeof buf);
        if (!n) return kIOReturnUnsupported;
        auto *b=OSDynamicCast(IOBufferMemoryDescriptor,md);
        if (n>(b?b->getCapacity():md->getLength())) return kIOReturnNoSpace;
        if (b) b->setLength(n);
        return md->writeBytes(0,buf,n)==n ? kIOReturnSuccess : kIOReturnError;
    }
    IOReturn setReport(IOMemoryDescriptor *md,IOHIDReportType type,IOOptionBits opt) override {
        if (!isMT || !md || type!=kIOHIDReportTypeFeature) return kIOReturnUnsupported;
        // Only the virtual sensor's indirect feature query has mutable state.
        if (uint8_t(opt)==1) {
            uint8_t bytes[2]={};
            const auto n=md->readBytes(0,bytes,sizeof bytes);
            if (!n || (bytes[0]==1 && n<sizeof bytes)) return kIOReturnBadArgument;
            __atomic_store_n(&query,bytes[0]==1?bytes[1]:bytes[0],__ATOMIC_RELAXED);
        }
        return kIOReturnSuccess;
    }
    bool submitMT(uint8_t *bytes,unsigned len) {
        return isMT && gate && len>=mt::prefix && len<=mt::capacity &&
            gate->runAction(&DellThenaHID::deliver,bytes,reinterpret_cast<void *>(uintptr_t(len)))==kIOReturnSuccess;
    }
    bool start(IOService *provider) override {
        if (!setProperty("HIDDefaultBehavior",true) || !setProperty("Built-In",true)) return false;
        loop=IOWorkLoop::workLoop();
        if (!loop) return false;
        gate=IOCommandGate::commandGate(this);
        if (!gate || loop->addEventSource(gate)!=kIOReturnSuccess) {OSSafeReleaseNULL(gate); return false;}
        if (IOHIDDevice::start(provider)) return true;
        removeGate();
        return false;
    }
    bool submit(const uint8_t *p,unsigned n) {
        if (!gate || !p || n!=Thena::outputBytes(isPad ? Thena::Pad : Thena::Keys)) return false;
        uint8_t local[sizeof(Thena::Output::bytes)]={};
        memcpy(local,p,n);
        return gate->runAction(&DellThenaHID::deliver,local,reinterpret_cast<void *>(uintptr_t(n)))==kIOReturnSuccess;
    }
    void stop(IOService *provider) override {removeGate(); IOHIDDevice::stop(provider);}
    void free() override {
        OSSafeReleaseNULL(gate);
        OSSafeReleaseNULL(loop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(DellThenaHID,IOHIDDevice)

namespace {
DellThenaHID *device[Thena::Ports],*bridge;
mt::Encoder encoder;
mt::Route route;

// Match descendants of this interface only. A USB trackpad on another
// provider cannot take ownership of the ELAN. Missing classes or iterators
// leave our independent pointer usable.
unsigned attachedStack(IORegistryEntry *parent,unsigned level=Interface) {
    auto *it=parent->getChildIterator(gIOServicePlane);
    if (!it) return 0;
    unsigned bits=0;
    while (auto *obj=it->getNextObject()) {
        auto *node=OSDynamicCast(IORegistryEntry,obj);
        if (!node) continue;
        const char *name=node->getMetaClass()->getClassName();
        if (!name) continue;
        if (level==Interface && !node->metaCast("IOHIDInterface")) continue;
        if (level==Driver && strncmp(name,"AppleMultitouch",sizeof("AppleMultitouch")-1)) continue;
        if (level==Device && !node->metaCast("AppleMultitouchDevice")) continue;
        if (level==Client && !node->metaCast("AppleMultitouchDeviceUserClient")) continue;
        bits|=level;
        if (level!=Client) bits|=attachedStack(node,level<<1);
    }
    it->release();
    return bits;
}

bool sendMT(uint64_t now) {
    uint8_t bytes[mt::capacity];
    unsigned n=encoder.emit(now,bytes);
    if (bridge->submitMT(bytes,n)) return true;
    add(stats.errors);
    return false;
}
void releaseMT(uint64_t now) {
    if (!encoder.busy()) return;
    encoder.update({});
    // On reset or bus loss there may be no further poll. Finish the
    // outstanding protocol stages through Out and idle before returning.
    sendMT(now);
    while (encoder.needsTail()) sendMT(now);
}
void attachBridge(IOService *resource) {
    const auto top=OSKext::loadKextWithIdentifier("com.apple.driver.AppleTopCaseHIDEventDriver",
        true,false,kOSKextExcludeNone,kOSKextExcludeNone,nullptr);
    save(stats.top,unsigned(top));
    auto *d=new DellThenaHID;
    const bool valid=d && d->init();
    if (valid) d->select(Thena::Ports);
    const bool attached=valid && d->attach(resource);
    if (!attached || !d->start(resource)) {
        if (attached) d->detach(resource);
        OSSafeReleaseNULL(d);
        add(stats.errors);
        return;
    }
    if (!(d->getState()&kIOServiceRegisteredState)) d->registerService();
    bridge=d;
    save(stats.started,1);
}

bool sendInput(unsigned i,const uint8_t *p,unsigned n) {
    return i<Thena::Ports && device[i] && device[i]->submit(p,n);
}
unsigned attachInput() {
    dell_hid_checkpoint(Thena::Family);
    const auto family=OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily");
    auto name=OSSymbol::withCString("IOHIDDevice");
    auto meta=name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
    OSSafeReleaseNULL(name);
    const unsigned size=meta ? meta->getClassSize() : 0;
    IOLog("Thena IOHIDFamily load=%x size=%u\n",unsigned(family),size);
    if (size!=DELL_HID_SIZE) return 0;
    dell_hid_checkpoint(Thena::EventDriver);
    const auto event=OSKext::loadKextWithIdentifier("com.apple.iokit.IOHIDEventDriver",
        true,false,kOSKextExcludeNone,kOSKextExcludeNone,nullptr);
    dell_hid_checkpoint(Thena::Resource);
    auto *match=IOService::serviceMatching("IOHIDResource");
    // This dedicated worker can wait until publication. A slow boot must
    // not disable both input devices before IOHIDResource is available.
    auto *resource=match ? IOService::waitForMatchingService(match) : nullptr;
    OSSafeReleaseNULL(match);
    IOLog("Thena IOHIDEventDriver load=%x resource=%u\n",unsigned(event),unsigned(resource!=nullptr));
    if (!resource) return 0;
    dell_hid_checkpoint(Thena::MetaClass);
    void *handle=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {resource->release(); return 0;}
    dell_hid_ctor();
    const auto rc=OSMetaClass::postModLoad(handle);
    if (rc) {resource->release(); IOLog("Thena IOHID class=%x\n",unsigned(rc)); return 0;}
    dell_hid_checkpoint(Thena::Attaching);
    unsigned result=0;
    for (unsigned i=0;i<Thena::Ports;++i) {
        if (!(dell_input_mask()&(1u<<i))) continue;
        auto *d=new DellThenaHID;
        bool valid=d && d->metaCast("IOHIDDevice") && d->init();
        if (valid) d->select(i);
        bool attached=valid && d->attach(resource);
        bool started=attached && d->start(resource);
        IOLog("Thena IOHID port=%u init=%u attach=%u start=%u\n",i,unsigned(valid),unsigned(attached),unsigned(started));
        if (!started) {
            if (attached) d->detach(resource);
            OSSafeReleaseNULL(d);
        } else {
            device[i]=d; // fixed internal device, retained for this boot
            result |= 1u<<i;
        }
    }
    if ((result&(1u<<Thena::Pad)) && dell_precision_ready()) attachBridge(resource);
    resource->release();
    return result;
}
void inputThread(void *,wait_result_t) {
    const unsigned mask=attachInput();
    // A failed match must be distinguishable from silent hardware.
    // Continue reading both verified devices, send only to started ones.
    dell_input_pump(mask,sendInput);
    thread_terminate(current_thread());
}
}
// The existing input worker serializes all access to route and encoder.
// No registry walks on idle polls. Re-evaluate at gesture boundaries.
extern "C" bool dell_mt_report(Thena::Frame frame,const uint8_t *buf,unsigned len,uint64_t now) {
    if (!bridge) return false;
    if (frame==Thena::NoEvent) {
        if (encoder.needsTail()) { sendMT(now); add(stats.tails); }
        return false;
    }
    mt::Contacts contacts={};
    if (frame!=Thena::Precision || !contacts.parse(buf,len)) {
        if (frame==Thena::Precision) add(stats.errors);
        releaseMT(now);
        route.fallback(false);
        return false;
    }
    if (contacts.count>value(stats.peak)) save(stats.peak,contacts.count);
    unsigned stack=value(stats.stack);
    const bool probe=!route.active;
    if (probe) {
        stack=attachedStack(bridge);
        save(stats.stack,stack);
    }
    const bool engaged=contacts.active();
    if (!route.choose(engaged,stack&Client)) {
        // The Apple driver may need an empty frame to create its device.
        // Never send a physical press to two services on the same stroke.
        if (encoder.busy()) releaseMT(now);
        else if (probe && (stack&Driver) && !(stack&Device)) sendMT(now);
        add(stats.fallback);
        return false;
    }
    // Keep the original button in route.active, including a press with no
    // contact. DellBench owns both edges on the independent HID pointer.
    // The native client receives only paths and macOS handles tap gestures.
    contacts.button=false;
    if (!encoder.update(contacts) || !sendMT(now)) {
        releaseMT(now);
        route.fallback(engaged);
        return false;
    }
    add(stats.native);
    return true;
}
extern "C" void dell_mt_status(void) {
    char line[256];
    const int n=snprintf(line,sizeof line,
        "\nThena MT start=%u top=%x stack=%x features=%u native=%u tails=%u fallback=%u errors=%u peak=%u\n",
        value(stats.started),value(stats.top),value(stats.stack),value(stats.features),
        value(stats.native),value(stats.tails),value(stats.fallback),value(stats.errors),value(stats.peak));
    if (n>0 && n<int(sizeof line)) dell_bootlog_row(line,unsigned(n));
}
extern "C" void dell_hid_launch(void) {
    thread_t thread=nullptr;
    if (kernel_thread_start(inputThread,nullptr,&thread)==KERN_SUCCESS) thread_deallocate(thread);
    else {
        dell_hid_checkpoint(Thena::NoWorker);
        IOLog("Thena IOHID worker unavailable\n");
    }
}
