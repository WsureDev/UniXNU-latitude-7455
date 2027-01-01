// SPDX-License-Identifier: MIT
#include <cassert>
#include <cstdint>
#include <cstring>
#include "YogaKeySession.h"
#include "YogaKeyTrace.h"

static void testTrace() {
    using T = YogaKeyTrace;
    T trace{};
    T::Totals totals;
    assert(!trace.sample(totals));
    // c93e778 stopped recording after eight opens and 24 method calls.
    constexpr unsigned bootCalls = 24;
    for (unsigned i = 0; i < bootCalls; ++i) {
        trace.opened();
        assert(!trace.observe(T::Success, {11, 0, 0, 0, 0}));
    }
    assert(!trace.observe(T::MissingUserBag, {186, 17, 1, 0, 0xe00002f0}));
    const T::Event probe = {11, 78, 1, 1, 0xe00002c7};
    assert(trace.observe(T::Unsupported, probe));
    assert(!trace.observe(T::Unsupported, probe));
    assert(trace.observe(T::Unsupported, {11, 74, 2, 0, 0xe00002c7}));
    assert(trace.observe(T::Unsupported, {136, 74, 2, 0, 0xe00002c7}));
    assert(trace.observe(T::Unsupported, {136, 74, 1, 0, 0xe00002c7}));
    assert(trace.observe(T::Unsupported, {136, 74, 1, 1, 0xe00002c7}));
    assert(trace.observe(T::Error, {136, 74, 1, 1, 0xe00002c2}));
    const T::Event sidp = {136, 84, 4, 0, 0xe00002e6};
    for (unsigned i = 0; i < bootCalls; ++i) {
        assert(trace.observe(T::Unsupported, sidp));
        assert(!trace.observe(T::Unsupported, sidp));
        assert(trace.sample(totals));
        assert(!trace.sample(totals));
        assert(totals.opens == bootCalls && totals.userMisses == 1 && totals.errors == 1);
        assert(totals.unsupported == 6 + 2 * (i + 1));
        assert(totals.repeated == 1 + (i + 1));
        assert(totals.calls == bootCalls + totals.userMisses + totals.unsupported + totals.errors);
    }
}

int main() {
    testTrace();
    YogaKeySession s;

    // Before handshake: all operational selectors return NotReady, including selector 84.
    assert(s.request(YogaKeySession::kSelFileVault, 4, 0, true, false, true) == YogaKeySession::NotReady);
    assert(s.request(YogaKeySession::kSelLockState, 1, 1, true, true, false) == YogaKeySession::NotReady);

    // Invalid handshake shapes are rejected without marking the session connected.
    assert(s.request(YogaKeySession::kSelHandshake, 1, 0, true, false, false) == YogaKeySession::Invalid);
    assert(s.request(YogaKeySession::kSelHandshake, 0, 1, false, true, false) == YogaKeySession::Invalid);
    assert(s.request(YogaKeySession::kSelHandshake, 0, 0, false, false, true) == YogaKeySession::Invalid);
    assert(!s.connected);

    // Clean handshake succeeds.
    assert(s.request(YogaKeySession::kSelHandshake, 0, 0, false, false, false) == YogaKeySession::Success);
    assert(s.connected);

    // Selector 84 (0x54, aks_fv_sidp_status / aks_fv_owners_exist) validates pointer flags
    // and answers UnsupportedMode (mapped to kIOReturnUnsupportedMode = 0xe00002e6).
    assert(s.request(YogaKeySession::kSelFileVault, 4, 0, false, false, true) == YogaKeySession::Invalid);
    assert(s.request(YogaKeySession::kSelFileVault, 4, 1, true, false, true) == YogaKeySession::Invalid);
    assert(s.request(YogaKeySession::kSelFileVault, 4, 0, true, false, true) == YogaKeySession::UnsupportedMode);
    assert(s.request(YogaKeySession::kSelFileVault, 0, 0, false, false, false) == YogaKeySession::UnsupportedMode);

    // Other SEP/FV selectors (e.g., 74 and 78 probed by applekeystored keystore-init) stay Unsupported.
    assert(s.request(74, 2, 0, true, false, true) == YogaKeySession::Unsupported);
    assert(s.request(78, 1, 1, true, true, false) == YogaKeySession::Unsupported);

    // Existing keybag / state / wrap-unwrap protocol stays intact.
    assert(s.request(YogaKeySession::kSelGetSystem, 0, 1, false, true, false) == YogaKeySession::System);
    assert(s.request(YogaKeySession::kSelLockState, 1, 1, true, true, false) == YogaKeySession::LockState);
    assert(s.request(YogaKeySession::kSelDeviceState, 1, 0, true, false, true) == YogaKeySession::DeviceState);
    assert(s.request(YogaKeySession::kSelExtendedDeviceState, 1, 0, true, false, true) == YogaKeySession::DeviceState);
    assert(!YogaKeySession::isPerUserHandle(1, 0));
    assert(!YogaKeySession::isPerUserHandle(1, static_cast<uint64_t>(static_cast<int64_t>(-3))));
    // Both zero- and sign-extended IOKit scalars name the same 32-bit handle.
    assert(!YogaKeySession::isPerUserHandle(1, static_cast<uint32_t>(-6)));
    assert(!YogaKeySession::isPerUserHandle(1, static_cast<uint64_t>(-6)));
    assert(YogaKeySession::isPerUserHandle(1, static_cast<uint32_t>(-5)));
    assert(YogaKeySession::isPerUserHandle(1, static_cast<uint32_t>(-7)));
    assert(YogaKeySession::isPerUserHandle(1, static_cast<uint32_t>(-501)));
    assert(!YogaKeySession::isPerUserHandle(0, static_cast<uint64_t>(-501)));
    assert(!YogaKeySession::isPerUserHandle(2, static_cast<uint64_t>(-501)));
    assert(YogaKeySession::isPerUserHandle(1, static_cast<uint64_t>(static_cast<int64_t>(-501))));

    uint8_t key[32], plain[32], blob[YogaKeySession::kTagBytes + 32], out[32], der[192];
    const uint8_t id[] = "latitude-7455-test-uuid";
    YogaKeySession::deriveDeviceKey(id, sizeof(id) - 1, key);
    for (unsigned i = 0; i < sizeof(plain); ++i) plain[i] = static_cast<uint8_t>(i ^ 0x5au);
    YogaKeySession::wrapKey(key, plain, sizeof(plain), blob);
    assert(YogaKeySession::unwrapKey(key, blob, sizeof(blob), out));
    assert(memcmp(plain, out, sizeof(plain)) == 0);
    blob[0] ^= 1u;
    assert(!YogaKeySession::unwrapKey(key, blob, sizeof(blob), out));
    assert(YogaKeySession::encodeDeviceState(der, sizeof(der)) > 32 && der[0] == 0x31);
    return 0;
}
