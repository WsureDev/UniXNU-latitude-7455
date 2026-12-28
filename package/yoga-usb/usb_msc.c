/* SPDX-License-Identifier: MIT */
/* BOT transport adapted from Snapintosh-X1E a33e9de7, q1n1/platform/uefi/usb-msc-log.c. */
#include "usb_msc.h"
#include "YogaBurst.h"

void *memset(void *, int, size_t);

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static void put_le32(uint8_t *p, uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(n >> (8 * i));
}

/* xhci_send may add a zero-length packet. BOT uses the exact transfer length. */
static int bulk(struct yoga_usb_msc *m, uint32_t endpoint, uint8_t *data, uint32_t bytes, unsigned interval_us)
{
    struct xhci *x = &m->controller;
    struct xhci_device *d = &m->device;
    if (xhci_post(x, d, endpoint, data, bytes) != 1) return -1;
    const uint64_t start = xhci_now_us();
    const uint64_t deadline = start + 2000000;
    uint32_t backoffs = 0;
    int result = 0;
    do {
        result = xhci_reap(x, d, endpoint, bytes);
        if (result) break;
        // Most CBW/CSW completions are short. Back off on long device stalls.
        const uint64_t elapsed = xhci_now_us() - start;
        // Keep short completions off the scheduler timer path.
        // The root image shares a polled bridge with the log writer.
        // Reap first, then back off only for a pending root DATA IN.
        // Preserve DMA ownership until completion and the original BOT deadline.
        if (interval_us && elapsed >= 8) {
            if (elapsed >= 2000000) break;
            const uint64_t left = 2000000 - elapsed;
            xhci_delay_us(left < interval_us ? left : interval_us);
            ++backoffs;
        } else if (elapsed < 80) __asm__ volatile("yield");
        else xhci_delay_us(elapsed < 2500 ? 8 : 50);
    } while (xhci_now_us() < deadline);
    if (backoffs) {
        const unsigned slot = interval_us == 125 ? 0 : interval_us == 250 ? 1 : interval_us == 500 ? 2 : 3;
        __atomic_fetch_add(&m->root_intervals[slot], backoffs, __ATOMIC_RELAXED);
    }
    return result ? result : -1;
}

static int command(struct yoga_usb_msc *m, const uint8_t *cdb, uint8_t length, uint32_t bytes, int input, unsigned interval_us)
{
    memset(m->command, 0, 31);
    put_le32(m->command, 0x43425355u);
    put_le32(m->command + 4, ++m->tag);
    put_le32(m->command + 8, bytes);
    m->command[12] = bytes && input ? 0x80 : 0;
    m->command[14] = length;
    // The BOT CDB starts at byte 15. Use byte stores for the uncached DMA mapping.
    volatile uint8_t *cdb_bytes = m->command + 15;
    for (unsigned i = 0; i < length; ++i) cdb_bytes[i] = cdb[i];

    const uint64_t start = xhci_now_us();
    if (bulk(m, m->out_endpoint, m->command, 31, 0) != 31) return -1;
    const uint64_t sent = xhci_now_us();
    int payload = bytes ? bulk(m, input ? m->in_endpoint : m->out_endpoint, m->buffer, bytes, interval_us) : 0;
    const uint64_t moved = xhci_now_us();
    if (payload < 0 || bulk(m, m->in_endpoint, m->status, 13, 0) != 13 ||
        le32(m->status) != 0x53425355u || le32(m->status + 4) != m->tag) return -1;
    if (cdb[0] == 0x28) {
        __atomic_fetch_add(&m->read_commands, sent - start, __ATOMIC_RELAXED);
        __atomic_fetch_add(&m->read_payload, moved - sent, __ATOMIC_RELAXED);
        __atomic_fetch_add(&m->read_status, xhci_now_us() - moved, __ATOMIC_RELAXED);
    }
    if (m->status[12]) return m->status[12] == 1 ? 1 : -1;
    return (uint32_t)payload == bytes && !le32(m->status + 8) ? 0 : -1;
}

static int configure(struct yoga_usb_msc *m, uint8_t *description)
{
    struct xhci *x = &m->controller;
    struct xhci_device *d = &m->device;
    if (xhci_control(x, d, 0x80, 6, 0x0200, 0, description, 9, 2000) != 9) return -1;
    uint32_t bytes = description[2] | (uint32_t)description[3] << 8;
    if (bytes < 9 || bytes > 4096 ||
        xhci_control(x, d, 0x80, 6, 0x0200, 0, description, bytes, 2000) != (int)bytes) return -1;

    const uint8_t configuration = description[5];
    uint32_t dci[2] = {0}, packet[2] = {0};
    int bot = 0;
    for (uint32_t at = 0; at + 2 <= bytes;) {
        const uint8_t size = description[at], type = description[at + 1];
        if (size < 2 || size > bytes - at) return -1;
        if (type == 4 && size >= 9) {
            if (dci[0] && dci[1]) break;
            dci[0] = dci[1] = 0;
            bot = !description[at + 3] && description[at + 5] == 8 &&
                  description[at + 6] == 6 && description[at + 7] == 0x50;
        } else if (type == 5 && size >= 7 && bot && (description[at + 3] & 3) == 2) {
            const uint8_t address = description[at + 2];
            const uint32_t endpoint = address & 15, direction = address >> 7;
            const uint32_t max_packet = (description[at + 4] | description[at + 5] << 8) & 0x7ff;
            if (endpoint && max_packet && max_packet <= 1024) {
                dci[direction] = endpoint * 2 + direction;
                packet[direction] = max_packet;
                m->burst[direction] = yogaBulkBurst(description + at + size, bytes - at - size,
                                                    d->speed, max_packet);
            }
        }
        at += size;
    }
    const uint32_t type[2] = {2, 6};
    if (!configuration || !dci[0] || !dci[1] ||
        xhci_control(x, d, 0, 9, configuration, 0, NULL, 0, 2000) < 0 ||
        xhci_configure_endpoints(x, d, dci, type, packet, m->burst, 2)) return -1;
    m->out_endpoint = dci[0];
    m->in_endpoint = dci[1];
    return 0;
}

int yoga_usb_msc_start(struct yoga_usb_msc *m, uintptr_t mmio, uint8_t *dma,
                       uint64_t dma_bus, uint64_t dma_size)
{
    memset(m, 0, sizeof(*m));
    m->step = 1;
    if (xhci_init(&m->controller, mmio, dma, dma_bus, dma_size)) return -1;
    m->step = 3;
    m->command = xhci_alloc(&m->controller, 64, 64);
    m->status = xhci_alloc(&m->controller, 64, 64);
    m->buffer = xhci_alloc(&m->controller, YOGA_USB_READ_BYTES, YOGA_USB_READ_BYTES);
    if (!m->command || !m->status || !m->buffer) goto fail;
    m->step = 2;
    /* URS1/USB1 port 2, direct SuperSpeed bridge. Do not probe the dock. */
    if (xhci_enumerate_ss(&m->controller, &m->device, 2, 3500)) goto fail;
    {
        /* The owner's 152d:0583 bridge presents BOT on alternate 0 and UAS
         * on alternate 1. Leave it on the default interface. */
        m->step = 6;
        uint8_t *b = m->buffer;
        if (xhci_control(&m->controller, &m->device, 0x80, 6, 0x0100, 0, b, 18, 1500) != 18 ||
            b[0] != 18 || b[1] != 1) goto fail;
        m->vid = b[8] | (uint32_t)b[9] << 8;
        m->pid = b[10] | (uint32_t)b[11] << 8;
        if (m->vid != 0x152d || m->pid != 0x0583 || b[4] || !b[17]) goto fail;
    }
    m->step = 3;
    if (configure(m, m->buffer)) goto fail;

    m->step = 4;
    const uint8_t ready[6] = {0};
    const uint8_t sense[6] = {3, 0, 0, 0, 18, 0};
    /* Allow the USB NVMe bridge to become ready on BOT LUN 0. */
    for (unsigned i = 0; i < 20u; ++i) {
        const int result = command(m, ready, sizeof(ready), 0, 0, 0);
        if (result == 0) {
            const uint8_t capacity[10] = {0x25};
            m->step = 5;
            const int rc = command(m, capacity, sizeof(capacity), 8, 1, 0);
            if (rc < 0) goto fail;
            if (rc == 0) {
                if (be32(m->buffer + 4) != YOGA_USB_SECTOR_BYTES || be32(m->buffer) == UINT32_MAX)
                    goto fail;
                m->sectors = be32(m->buffer) + 1;
                if (m->sectors != 120831998u) goto fail;
                return 0;
            }
        }
        if (result < 0) break;
        if (!command(m, sense, sizeof(sense), 18, 1, 0)) {
            m->sense_key = m->buffer[2] & 15;
            m->asc = m->buffer[12];
            m->ascq = m->buffer[13];
        }
        m->step = 4;
        xhci_delay_us(150000);
    }
fail:
    xhci_stop(&m->controller);
    return -1;
}

static int transfer(struct yoga_usb_msc *m, uint32_t lba, uint32_t sectors, int input, unsigned interval_us)
{
    if (!sectors || sectors > YOGA_USB_READ_BYTES / YOGA_USB_SECTOR_BYTES ||
        lba >= m->sectors || sectors > m->sectors - lba) return -1;
    const uint8_t cdb[10] = {(uint8_t)(input ? 0x28 : 0x2a), 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16),
                              (uint8_t)(lba >> 8), (uint8_t)lba, 0,
                              (uint8_t)(sectors >> 8), (uint8_t)sectors, 0};
    return command(m, cdb, sizeof(cdb), sectors * YOGA_USB_SECTOR_BYTES, input, interval_us) ? -1 : 0;
}

int yoga_usb_msc_read(struct yoga_usb_msc *m, uint32_t lba, uint32_t sectors)
{
    return transfer(m, lba, sectors, 1, 0);
}

int yoga_usb_msc_root_read(struct yoga_usb_msc *m, uint32_t lba, uint32_t sectors, unsigned interval_us)
{
    if (interval_us != 0 && interval_us != 125 && interval_us != 250 &&
        interval_us != 500 && interval_us != 1000) return -1;
    return transfer(m, lba, sectors, 1, interval_us);
}

int yoga_usb_msc_write(struct yoga_usb_msc *m, uint32_t lba, uint32_t sectors)
{
    return transfer(m, lba, sectors, 0, 0);
}

int yoga_usb_msc_sync(struct yoga_usb_msc *m)
{
    const uint8_t cdb[10] = {0x35};
    return command(m, cdb, sizeof(cdb), 0, 0, 0);
}
