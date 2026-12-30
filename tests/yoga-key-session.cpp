// SPDX-License-Identifier: MIT
#include <cassert>
#include <cstdint>
#include <cstring>
#include "YogaKeySession.h"

int main() {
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
