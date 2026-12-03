#pragma once

#include <stdint.h>

namespace gameboy { namespace controller_detail {

// Parks the USB gamepad host while nothing is attached and brings it back when D+ shows a plug-in.
// Port: stopHost() (false: still stopping, retried), startHost(), detectBegin() (false: pads
// stay with the PHY), detectEnd(), plugged(), watch(bool), wakeup(bool).
template<class Port>
class UsbParkPolicy {
public:
    static constexpr uint32_t kConnectWindowMs = 2000;
    static constexpr uint32_t kIgnoredPlugPollMs = 1000;
    static constexpr uint32_t kNever = UINT32_MAX;
    enum class Change : uint8_t { None, Parked, Resumed };

    explicit UsbParkPolicy(Port &port) : port_(port) {}

    void hostStarted(uint32_t now) {
        phase_ = Phase::Hosting;
        windowEnd_ = now + kConnectWindowMs;
        connectedSeen_ = false;
        blocked_ = false;
    }

    // menu: no game owns the host, so it may be parked.
    Change service(uint32_t now, bool connected, bool menu) {
        if (phase_ == Phase::Hosting) {
            if (connected) { connectedSeen_ = true; blocked_ = false; return Change::None; }
            if (!menu || blocked_) return Change::None;
            if (!connectedSeen_ && int32_t(now - windowEnd_) < 0) return Change::None;
            afterWindow_ = !connectedSeen_;
            phase_ = Phase::Stopping;
        }
        if (phase_ == Phase::Stopping) return park(now);
        if (phase_ != Phase::Parked) return Change::None;
        if (ignoringPlug_) {
            if (!port_.plugged()) { ignoringPlug_ = false; port_.watch(true); }
            return Change::None;
        }
        if (!port_.plugged()) { port_.watch(true); return Change::None; }
        return resume(now);
    }

    // Ends parking when the controller stops while parked.
    void release() {
        if (phase_ == Phase::Parked) detach();
        phase_ = Phase::Off;
    }

    bool parked() const { return phase_ == Phase::Parked; }
    bool plugPending() const { return parked() && port_.plugged() != ignoringPlug_; }

    uint32_t nextServiceMs() const {
        return parked() && ignoringPlug_ ? kIgnoredPlugPollMs : kNever;
    }

    bool armWake(bool on) {
        if (!on) {
            if (!wakeArmed_) return true;
            wakeArmed_ = false;
            return port_.wakeup(false);
        }
        if (!parked() || ignoringPlug_ || wakeArmed_) return true;
        wakeArmed_ = port_.wakeup(true);
        return wakeArmed_;
    }

private:
    enum class Phase : uint8_t { Off, Hosting, Stopping, Parked };

    Change park(uint32_t now) {
        if (!port_.stopHost()) return Change::None;
        if (!port_.detectBegin()) {
            phase_ = Phase::Off;
            if (port_.startHost()) { hostStarted(now); blocked_ = true; }
            return Change::None;
        }
        phase_ = Phase::Parked;
        ignoringPlug_ = afterWindow_ && port_.plugged();
        if (!ignoringPlug_) port_.watch(true);
        return !ignoringPlug_ && port_.plugged() ? resume(now) : Change::Parked;
    }

    Change resume(uint32_t now) {
        detach();
        phase_ = Phase::Off;
        if (port_.startHost()) { hostStarted(now); return Change::Resumed; }
        if (port_.detectBegin()) { phase_ = Phase::Parked; ignoringPlug_ = true; }
        return Change::None;
    }

    void detach() {
        port_.watch(false);
        armWake(false);
        port_.detectEnd();
    }

    Port &port_;
    Phase phase_ = Phase::Off;
    uint32_t windowEnd_ = 0;
    bool connectedSeen_ = false, afterWindow_ = false, blocked_ = false;
    bool ignoringPlug_ = false, wakeArmed_ = false;
};

} }
