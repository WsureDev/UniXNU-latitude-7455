// SPDX-License-Identifier: MIT
// Native IOHIDFamily bridge for this Latitude 7455 only. No synthetic key
// injection, report logging, ACPI emulation or replacement of system services.
#include "DellInput.h"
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
void dell_input_pump(unsigned,bool (*)(unsigned,const uint8_t *,unsigned));
void dell_hid_launch(void);
void dell_hid_checkpoint(Thena::HidStage);
}
static_assert(sizeof(IOHIDDevice)==DELL_HID_SIZE,"IOHIDDevice header and target size must agree");

class DellThenaHID : public IOHIDDevice {
    OSDeclareDefaultStructors(DellThenaHID)
    bool isPad=false;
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
    void select(unsigned i) {isPad=i==Thena::Pad;}
    IOWorkLoop *getWorkLoop() const override {return loop;}
    OSString *newTransportString() const override {return OSString::withCString("I2C");}
    OSString *newProductString() const override {
        return OSString::withCString(isPad ? "Latitude 7455 Touchpad" : "Latitude 7455 Keyboard");
    }
    OSNumber *newVendorIDNumber() const override {return OSNumber::withNumber(isPad?0x04f3:0x6243,32);}
    OSNumber *newProductIDNumber() const override {return OSNumber::withNumber(isPad?0x32fb:0,32);}
    IOReturn newReportDescriptor(IOMemoryDescriptor **d) const override {
        if (!d) return kIOReturnBadArgument;
        *d=isPad ? IOBufferMemoryDescriptor::withBytes(Thena::pointerDescriptor,sizeof Thena::pointerDescriptor,kIODirectionNone)
                 : IOBufferMemoryDescriptor::withBytes(Thena::keyboardDescriptor,sizeof Thena::keyboardDescriptor,kIODirectionNone);
        return *d ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    IOReturn getReport(IOMemoryDescriptor *,IOHIDReportType,IOOptionBits) override {return kIOReturnUnsupported;}
    IOReturn setReport(IOMemoryDescriptor *,IOHIDReportType,IOOptionBits) override {return kIOReturnUnsupported;}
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
DellThenaHID *device[Thena::Ports];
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
            device[i]=d; // lifetime of the fixed internal hardware, bounded test only
            result |= 1u<<i;
        }
    }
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
extern "C" void dell_hid_launch(void) {
    thread_t thread=nullptr;
    if (kernel_thread_start(inputThread,nullptr,&thread)==KERN_SUCCESS) thread_deallocate(thread);
    else {
        dell_hid_checkpoint(Thena::NoWorker);
        IOLog("Thena IOHID worker unavailable\n");
    }
}
