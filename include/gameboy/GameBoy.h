#pragma once

#include <stddef.h>
#include <stdint.h>

#include <gameboy/RenderPolicy.h>

#ifdef ARDUINO_ARCH_ESP32
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace gameboy {

enum Button : uint8_t {
  A = 1u, B = 2u, Select = 4u, Start = 8u,
  Right = 16u, Left = 32u, Up = 64u, Down = 128u
};

// All callbacks run on the emulator task. Copy frame/audio data before returning.
// The frame is 160x144 pixels, four shades packed left pixel in low two bits.
struct Callbacks {
  void* context = nullptr;
  uint8_t (*buttons)(void*) = nullptr;
  void (*frame)(void*, const uint8_t* packed, size_t bytes) = nullptr;
  void (*audio)(void*, const int16_t* mono, size_t samples) = nullptr;
  // esp_timer time of the display's next sample, or 0 when unknown. Without this hook every
  // frame is drawn; with it a frame no sample could show is emulated without drawing.
  int64_t (*nextSampleUs)(void*) = nullptr;
  int64_t samplePeriodUs = 33334;
  // Runs on the player task whenever the phase changes and once more after the task has
  // finished, so a host waiting on events can poll status() and join(0) without a timer.
  void (*phaseChanged)(void*) = nullptr;
};

enum class Phase : uint8_t {
  Idle, Loading, Paused, Playing, Saving, SaveFailed, Error, Stopping
};

// A game has one automatic save, its checkpoint, and these numbered slots the player fills.
constexpr unsigned kSaveSlots = 3;

// The outcome of the last requestSaveSlot or requestLoadSlot.
enum class SlotResult : uint8_t { None, Saved, Loaded, SaveFailed, LoadFailed };

struct Status {
  Phase phase = Phase::Idle;
  int error = 0;
  char errorMessage[128]{};
  char game[256]{};
  uint32_t frames = 0;
  uint32_t rendered = 0;
  uint64_t busyUs = 0;             // time spent emulating and handing frames over
  bool saveDirty = false;
  bool stateAvailable = false;
  SlotResult slotResult = SlotResult::None;
};

// One Session owns the single core. Mount /sdcard before list/start.
// A failed save phase keeps the core and ROM alive until requestRetrySave succeeds.
class Session {
 public:
  Session() = default;
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  bool begin(Callbacks callbacks);
  bool list(char names[][256], size_t capacity, size_t* count, bool* truncated);
  // Validates ROM identity and checkpoint CRC before offering Continue.
  // Call on the UI task before start, not concurrently with a running game.
  bool hasCheckpoint(const char* romPath);
  // Whether a file is there: slot 0 is the checkpoint, 1 to kSaveSlots the player's. Cheap, because
  // only loading checks the contents.
  static bool hasSave(const char* romPath, unsigned slot);
  // Returns once the task is launched; the load result arrives through status().
  bool start(const char* romPath, bool resumeState = false);
  // Starts from slot 1 to kSaveSlots instead.
  bool startFromSlot(const char* romPath, unsigned slot);
  void requestPause();
  void requestResume();
  void requestSave();
  void requestRetrySave();
  void requestStop();
  // Only while Paused; false otherwise. The phase is Saving or Loading until the game is Paused
  // again with slotResult set. A failure leaves the game and the other saves as they were.
  bool requestSaveSlot(unsigned slot);
  bool requestLoadSlot(unsigned slot);
  Status status() const;
  bool join(uint32_t timeoutMs);

 private:
  static constexpr unsigned kNoSlot = ~0u;

  bool launch(const char* romPath, unsigned slot);
  bool requestSlot(unsigned slot, bool load);
  bool saveSlot(unsigned slot);
  bool loadSlot(unsigned slot);
  void finishSlot(SlotResult result);
  static void taskEntry(void* context);
  static void saveEntry(void* context);
  void run();
  void wake();
  void update(Phase phase, int error = 0, const char* message = nullptr);
  void setDirty(bool dirty);
  bool startSaveWorker();
  bool queueBatterySnapshot();
  bool submitBatteryBuffer();
  void waitBatteryWrite();
  bool persist(bool checkpoint);
  void cleanup();

  Callbacks callbacks_{};
  mutable portMUX_TYPE statusMux_ = portMUX_INITIALIZER_UNLOCKED;
  Status status_{};
  TaskHandle_t task_ = nullptr;
  TaskHandle_t wakeTask_ = nullptr;
  SemaphoreHandle_t done_ = nullptr;
  TaskHandle_t saveTask_ = nullptr;
  SemaphoreHandle_t saveWake_ = nullptr;
  SemaphoreHandle_t saveDone_ = nullptr;
  SemaphoreHandle_t saveExit_ = nullptr;
  std::atomic<bool> saveWorkerStop_{false};
  std::atomic<bool> saveWorkerBusy_{false};
  std::atomic<bool> saveWorkerPending_{false};
  std::atomic<bool> saveWorkerFailed_{false};
  std::atomic<bool> pause_{false};
  std::atomic<bool> resume_{false};
  std::atomic<bool> save_{false};
  std::atomic<bool> retry_{false};
  std::atomic<bool> stop_{false};
  std::atomic<unsigned> saveSlot_{kNoSlot};
  std::atomic<unsigned> loadSlot_{kNoSlot};
  char romPath_[288]{};
  char savePath_[288]{};
  char statePath_[300]{};
  unsigned startSlot_ = kNoSlot;
  uint8_t* rom_ = nullptr;
  uint8_t* saveBuffer_ = nullptr;
  uint8_t* stateBuffer_ = nullptr;
  size_t romSize_ = 0;
  size_t saveSize_ = 0;
  size_t stateSize_ = 0;
  uint32_t romCrc_ = 0;
  bool stateDirty_ = false;
  bool batteryLoaded_ = false;
  bool batteryReplaced_ = false;  // By a loaded slot; a clock-only cartridge never marks itself dirty.
  bool progressed_ = false;       // Until then nothing on the card may be replaced.
};

}
#endif
