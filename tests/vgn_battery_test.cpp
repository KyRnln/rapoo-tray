#include "../src/vgn_battery.h"
#include <cassert>

int main() {
    using namespace Device;
    VgnSmoothState state;
    assert(VgnSmoothLevel(state, L"receiver", 65, 3949, false, 0) == 62);
    assert(VgnSmoothLevel(state, L"usb", 80, 4181, true, 1382000) == 62);
    assert(VgnSmoothLevel(state, L"usb", 85, 4226, true, 1442000) == 68);
    assert(VgnSmoothLevel(state, L"usb", 85, 4226, true, 1622000) == 85);
    assert(VgnSmoothLevel(state, L"usb", 85, 4226, true, 1682000) == 86);
    assert(VgnSmoothLevel(state, L"receiver", 100, 4140, false, 1690000) == 100);
    assert(VgnSmoothLevel(state, L"receiver", 95, 4076, false, 1720000) == 97);
    assert(VgnSmoothLevel(state, L"receiver", 95, 4076, false, 1870000) == 94);
    VgnSmoothState cold;
    assert(VgnSmoothLevel(cold, L"receiver", 95, 4076, false, 0) == 94);
    VgnSmoothState restarted;
    const uint64_t record = (10000ULL << 8) | 62;
    assert(!RestoreVgnLevel(restarted, record, 11800, 0));
    assert(!RestoreVgnLevel(restarted, record, 9999, 0));
    assert(RestoreVgnLevel(restarted, record, 10020, 0));
    assert(VgnSmoothLevel(restarted, L"usb", 85, 4181, true, 10000) == 62);
    assert(VgnSmoothLevel(restarted, L"receiver", 100, 4140, false, 18000) == 100);
    assert(RestoreVgnLevel(restarted, record, 10220, 0));
    assert(VgnSmoothLevel(restarted, L"receiver", 95, 4076, false, 60000) == 94);
    assert(VgnInitialLevel(62, 99, 220) == 68);
    assert(VgnInitialLevel(99, 94, 150) == 97);
    VgnSmoothState stale;
    assert(VgnSmoothLevel(stale, L"receiver", 65, 3952, false, 0) == 63);
    assert(VgnSmoothLevel(stale, L"receiver", 95, 4072, false, 120000) == 93);
    assert(VgnVoltageToLevel(4110, false) == 100);
    assert(VgnVoltageToLevel(4110, true) == 99);
    VgnSmoothState full;
    for (int sample = 0; sample < 8; ++sample) {
        assert(VgnSmoothLevel(full, L"usb", 100, 4154, true, sample * 60000) == (sample < 7 ? 99 : 100));
    }
}
