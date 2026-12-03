#pragma once

#include <stdint.h>

namespace gameboy {

// Board hooks for sensing a USB plug-in on D+ while the host is stopped (the pads are detached
// from the USB PHY in between). notifyFromIsr runs in interrupt context.
struct UsbPlugDetector {
    bool (*begin)();
    void (*end)();
    bool (*plugged)();
    void (*watch)(bool on, void (*isr)(void *arg), void *arg);
    bool (*wakeup)(bool on);
    void (*notifyFromIsr)();
};

// All methods except start, stop and setMapping are safe to poll from the game task.
class Controller {
public:
    enum class Transport : uint8_t { Bluetooth = 0, UsbSerial = 1 };
    // Bluetooth owns NimBLE: stop any other BLE service first.
    // UsbSerial takes the native USB port until stop().
    static bool start(Transport transport = Transport::Bluetooth);
    static Transport transport();
    static bool supportsTransport(Transport transport);
    // Requests teardown and waits at most timeoutMs (clamped to 3000 ms).
    // False means teardown is still in progress; retry until active() is false.
    static bool stop(uint32_t timeoutMs = 3000);
    // True while the transport is running or the USB host is parked.
    static bool active();
    static bool stopping();
    // Link and recent report are both required; stale input releases at 2 seconds.
    static bool connected();
    // Game Boy bit order: A, B, Select, Start, Right, Left, Up, Down.
    static uint8_t buttons();
    static uint8_t rawButtons();
    static uint32_t reportCount();
    static uint32_t lastReportAgeMs();
    // Without a detector the USB host never parks. Set it before start().
    static void setUsbPlugDetector(const UsbPlugDetector *detector);
    // Parks the USB host when no controller connects within its window or one is unplugged, and
    // restarts it on a plug-in. menu is false while a game owns the controller.
    static void service(bool menu);
    static bool parked();
    static bool plugPending();
    // Milliseconds until service() must run without any other event; UINT32_MAX if none.
    static uint32_t nextServiceMs();
    // Light-sleep wake on a plug-in; arm before sleeping and disarm after waking.
    static bool armPlugWake(bool on);
    // Eight distinct single-bit HID masks in Game Boy bit order; persist stores them in NVS.
    static bool setMapping(const uint8_t mapping[8], bool persist = true);
};

}
