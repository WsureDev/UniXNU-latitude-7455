// SPDX-License-Identifier: MIT
// Link the production BOT code against a deterministic xHC event source.
// No real controller, disk, interrupts, or kernel entry points.
#include "usb_msc.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct yoga_usb_msc m;
static uint8_t cmd[64], status[64], data[YOGA_USB_READ_BYTES];
static uint64_t clock_us, start, latency;
static unsigned posts, calls, pauses, expected, mode;
static uint8_t *ptr;
enum { OK, POST_FAIL, DISCONNECT, TIMEOUT, SHORT, BAD_TAG, RESIDUE, CHECK_CONDITION };
uint64_t xhci_now_us(void) { return ++clock_us; }
void xhci_delay_us(uint64_t us)
{
    assert(us);
    if (us > 50) {
        assert(ptr == data && expected && cmd[15] == 0x28 && us <= expected);
        ++pauses;
    }
    clock_us += us;
}
int xhci_post(struct xhci *x, struct xhci_device *d, uint32_t ep, uint8_t *buf, uint32_t bytes)
{
    assert(x == &m.controller && d == &m.device);
    assert(bytes && (buf == data || (buf == cmd && bytes == 31) || (buf == status && bytes == 13)));
    if (buf == cmd) assert(ep == m.out_endpoint);
    if (buf == status) assert(ep == m.in_endpoint);
    if (buf == data) assert(ep == (cmd[15] == 0x28 ? m.in_endpoint : m.out_endpoint));
    ++posts;
    ptr = buf;
    start = clock_us;
    return !(mode == POST_FAIL && buf == data);
}
int xhci_reap(struct xhci *x, struct xhci_device *d, uint32_t ep, uint32_t bytes)
{
    (void)x; (void)d; (void)ep;
    assert(++calls < 1000000);
    if (ptr == data && mode == DISCONNECT) return -1;
    if (ptr == data && mode == TIMEOUT) return 0;
    if (clock_us - start < (ptr == data ? latency : 117)) return 0;
    if (ptr == status) {
        memcpy(status, "USBS", 4);
        memcpy(status+4, cmd+4, 4);
        if (mode == BAD_TAG) ++status[4];
        if (mode == RESIDUE) status[8] = 1;
        if (mode == CHECK_CONDITION) status[12] = 1;
    }
    return (int)bytes - (ptr == data && mode == SHORT);
}
static void setup(unsigned delay, uint64_t duration, unsigned fault)
{
    memset(&m,0,sizeof m);
    memset(status,0,sizeof status);
    m.command = cmd; m.status = status; m.buffer = data;
    m.in_endpoint=3; m.out_endpoint=2; m.sectors=1024;
    pauses=posts=calls=0; clock_us=0; expected=delay; latency=duration; mode=fault;
}
int main(void)
{
    const unsigned steps[] = {125,250,500,1000};
    setup(0,690,OK);
    assert(!yoga_usb_msc_read(&m,0,8) && !pauses);
    const unsigned baseline=calls;
    setup(0,690,OK);
    assert(!yoga_usb_msc_root_read(&m,0,8,0) && !pauses && calls==baseline);
    assert(!yoga_usb_msc_write(&m,0,8) && !pauses);
    assert(!yoga_usb_msc_sync(&m) && !pauses);
    for (unsigned i=0; i<4; ++i) {
        const unsigned us=steps[i];
        setup(us,690,OK);
        assert(!yoga_usb_msc_root_read(&m,896,128,us));
        assert(calls<baseline && posts==3 && pauses>0 && m.root_intervals[i]==pauses);
        assert(cmd[15]==0x28 && cmd[19]==3 && cmd[20]==128 && cmd[23]==128);
        for (unsigned j=0; j<4; ++j) if (j!=i) assert(!m.root_intervals[j]);
        printf("PASS root interval=%u us, synthetic 690 us payload, all reaps %u -> %u, pauses=%u\n",
               us,baseline,calls,pauses);
        setup(us,0,OK);
        assert(!yoga_usb_msc_root_read(&m,1023,1,us) && !pauses && posts==3);
        for (unsigned f=POST_FAIL; f<=CHECK_CONDITION; ++f) {
            setup(us,180,f);
            assert(yoga_usb_msc_root_read(&m,0,8,us)==-1);
            if (f==TIMEOUT) assert(clock_us-start>=2000000 && clock_us-start<2000010 && posts==2);
            if (f==DISCONNECT || f==POST_FAIL) assert(posts==2 && !pauses);
        }
    }
    setup(0,0,OK);
    assert(yoga_usb_msc_root_read(&m,0,8,999)==-1);
    assert(yoga_usb_msc_root_read(&m,0,0,125)==-1);
    assert(yoga_usb_msc_root_read(&m,0,129,125)==-1);
    assert(yoga_usb_msc_root_read(&m,1023,2,125)==-1 && !posts);
    puts("PASS instant completion, transfer bounds, issue failure, disconnect, timeout, short read, tag, residue, status and ordinary paths");
    return 0;
}
