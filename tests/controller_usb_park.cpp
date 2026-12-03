#include "../src/controller/UsbParkPolicy.h"
#include <assert.h>
#include <string>

using gameboy::controller_detail::UsbParkPolicy;
using Policy = UsbParkPolicy<struct FakePort>;

struct FakePort {
    std::string trace;
    bool hostRunning = false, stopOk = true, startOk = true, detectOk = true;
    bool detached = false, level = false, watching = false, waking = false, wakeOk = true;

    bool stopHost() {
        trace += "S";
        if (!stopOk) return false;
        hostRunning = false;
        return true;
    }
    bool startHost() {
        trace += "H";
        if (!startOk) return false;
        assert(!detached);
        hostRunning = true;
        return true;
    }
    bool detectBegin() {
        trace += "D";
        assert(!hostRunning);
        if (!detectOk) return false;
        detached = true;
        return true;
    }
    void detectEnd() {
        trace += "E";
        assert(detached);
        detached = false;
    }
    bool plugged() {
        assert(detached);
        return level;
    }
    void watch(bool on) { watching = on; }
    bool wakeup(bool on) {
        if (on && !wakeOk) return false;
        waking = on;
        return true;
    }
};

static void run(Policy &policy, uint32_t from, uint32_t to, bool connected, bool menu = true) {
    for (uint32_t t = from; t <= to; t += 100) policy.service(t, connected, menu);
}

int main() {
    using Change = Policy::Change;
    {   // Nothing plugged: parked once the window passes, not before.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(1000);
        assert(policy.service(2900, false, true) == Change::None && !policy.parked());
        assert(policy.service(3000, false, true) == Change::Parked);
        assert(policy.parked() && port.detached && port.watching && port.trace == "SD");
        assert(policy.nextServiceMs() == Policy::kNever);
        assert(policy.service(4000, false, true) == Change::None);
    }
    {   // A connection inside the window keeps the host; an unplug afterwards parks at once.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        assert(policy.service(500, true, true) == Change::None);
        assert(policy.service(60000, true, true) == Change::None && !policy.parked());
        assert(policy.service(60100, false, true) == Change::Parked);
        assert(!port.level && port.watching);
    }
    {   // Gameplay never parks, even after the window and a lost controller.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        run(policy, 0, 10000, false, false);
        assert(!policy.parked() && port.trace.empty());
        assert(policy.service(10100, false, true) == Change::Parked);
    }
    {   // A plug-in restarts the host with a fresh window; a connection keeps it.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        policy.service(2000, false, true);
        assert(policy.service(2100, false, true) == Change::None);
        port.level = true;
        assert(policy.plugPending());
        assert(policy.service(5000, false, true) == Change::Resumed);
        assert(!policy.parked() && port.hostRunning && !port.detached && !port.watching);
        assert(policy.service(6900, false, true) == Change::None);
        assert(policy.service(6900, true, true) == Change::None);
        assert(policy.service(7100, true, true) == Change::None && !policy.parked());
    }
    {   // A device that never connects is ignored until D+ goes low, then watched again.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        policy.service(2000, false, true);
        port.level = true;
        assert(policy.service(2100, false, true) == Change::Resumed);
        port.level = true;
        assert(policy.service(4100, false, true) == Change::Parked);
        assert(!port.watching && !policy.plugPending());
        assert(policy.nextServiceMs() == Policy::kIgnoredPlugPollMs);
        assert(policy.armWake(true) && !port.waking);
        for (uint32_t t = 4200; t < 9000; t += 1000) assert(policy.service(t, false, true) == Change::None);
        assert(policy.parked() && port.hostRunning == false);
        port.level = false;
        assert(policy.plugPending());
        assert(policy.service(9100, false, true) == Change::None);
        assert(!policy.plugPending() && port.watching && policy.nextServiceMs() == Policy::kNever);
        port.level = true;
        assert(policy.service(9200, false, true) == Change::Resumed);
    }
    {   // Unplugged and replugged before parking finishes: D+ is already high, so restart at once.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        policy.service(100, true, true);
        port.level = true;
        assert(policy.service(200, false, true) == Change::Resumed);
        assert(port.hostRunning && !port.detached && port.trace == "SDEH");
    }
    {   // The wake source follows parking and plug state.
        FakePort port;
        Policy policy(port);
        assert(policy.armWake(true) && !port.waking);
        port.hostRunning = true;
        policy.hostStarted(0);
        policy.service(2000, false, true);
        assert(policy.armWake(true) && port.waking);
        assert(policy.armWake(false) && !port.waking);
        port.wakeOk = false;
        assert(!policy.armWake(true) && !port.waking);
        port.wakeOk = true;
        assert(policy.armWake(true) && port.waking);
        port.level = true;
        assert(policy.service(2100, false, true) == Change::Resumed && !port.waking && !port.detached);
    }
    {   // Release while parked restores the pads and disarms the wake source.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        policy.service(2000, false, true);
        policy.armWake(true);
        policy.release();
        assert(!policy.parked() && !port.detached && !port.watching && !port.waking);
        assert(policy.service(9000, false, true) == Change::None);
        policy.release();
    }
    {   // A host that is slow to stop is retried before the pads are touched.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        port.stopOk = false;
        policy.hostStarted(0);
        assert(policy.service(2000, false, true) == Change::None && !port.detached);
        assert(policy.service(2100, false, true) == Change::None && port.trace == "SS");
        port.stopOk = true;
        assert(policy.service(2200, false, true) == Change::Parked && port.trace == "SSSD");
    }
    {   // Pads that cannot detach leave the host running and parking off until it connects.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        port.detectOk = false;
        policy.hostStarted(0);
        assert(policy.service(2000, false, true) == Change::None);
        assert(port.hostRunning && !policy.parked() && port.trace == "SDH");
        assert(policy.service(60000, false, true) == Change::None && port.trace == "SDH");
        assert(policy.service(60100, true, true) == Change::None);
        port.detectOk = true;
        assert(policy.service(60200, false, true) == Change::Parked);
    }
    {   // A host that will not restart leaves the pads detached with the plug ignored.
        FakePort port;
        Policy policy(port);
        port.hostRunning = true;
        policy.hostStarted(0);
        policy.service(2000, false, true);
        port.startOk = false;
        port.level = true;
        assert(policy.service(2100, false, true) == Change::None);
        assert(policy.parked() && port.detached);
        port.level = true;
        assert(!policy.plugPending());
        port.level = false;
        port.startOk = true;
        assert(policy.service(2200, false, true) == Change::None && port.watching);
        port.level = true;
        assert(policy.service(2300, false, true) == Change::Resumed);
    }
    return 0;
}
