#!/usr/bin/env python3
"""Run the Arduino Session against host FreeRTOS shims and a CC0 cartridge."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="gb-session-") as tmp:
    work = Path(tmp)
    fake = work / "fake"
    (fake / "freertos").mkdir(parents=True)
    romdir = work / "roms"
    romdir.mkdir()
    rom = romdir / "eink_demo.gb"
    demo = (root / "tests/fixtures/eink_demo.gb").read_bytes()
    rom.write_bytes(demo)
    battery = romdir / "battery.gb"
    battery_data = bytearray(demo)
    battery_data[0x147] = 3  # MBC1 with RAM and battery.
    battery_data[0x149] = 2  # 8 KiB SRAM.
    battery_data[0x150:0x150 + 12] = bytes([
        0x3e, 0x0a, 0xea, 0x00, 0x00, 0x3e, 0x5a, 0xea, 0x00, 0xa0, 0x18, 0xfe,
    ])
    battery_data[0x14d] = (-sum(battery_data[0x134:0x14d]) - 25) & 255
    battery.write_bytes(battery_data)
    (fake / "freertos/FreeRTOS.h").write_text(r'''
#pragma once
#include <stdint.h>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <thread>
struct portMUX_TYPE { std::mutex lock; };
#define portMUX_INITIALIZER_UNLOCKED {}
#define portENTER_CRITICAL(m) (m)->lock.lock()
#define portEXIT_CRITICAL(m) (m)->lock.unlock()
#define pdMS_TO_TICKS(ms) (ms)
#define pdPASS 1
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
''')
    (fake / "freertos/semphr.h").write_text(r'''
#pragma once
#include "FreeRTOS.h"
struct FakeSemaphore { std::mutex mutex; std::condition_variable cv; unsigned count = 0; };
using SemaphoreHandle_t = FakeSemaphore*;
inline SemaphoreHandle_t xSemaphoreCreateBinary() { return new FakeSemaphore; }
inline int xSemaphoreTake(SemaphoreHandle_t sem, uint32_t ms) {
  std::unique_lock<std::mutex> lock(sem->mutex);
  if (!sem->cv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return sem->count; })) return 0;
  --sem->count; return pdTRUE;
}
inline int xSemaphoreGive(SemaphoreHandle_t sem) {
  { std::lock_guard<std::mutex> lock(sem->mutex); ++sem->count; }
  sem->cv.notify_one(); return pdTRUE;
}
inline void vSemaphoreDelete(SemaphoreHandle_t sem) { delete sem; }
''')
    (fake / "freertos/task.h").write_text(r'''
#pragma once
#include "FreeRTOS.h"
struct FakeTask { std::mutex mutex; std::condition_variable cv; unsigned count = 0; };
using TaskHandle_t = FakeTask*;
inline thread_local FakeTask* currentTask = nullptr;
inline int xTaskCreatePinnedToCore(void (*fn)(void*), const char*, unsigned, void* arg,
                                   unsigned, TaskHandle_t* handle, int) {
  auto* task = new FakeTask;
  *handle = task;
  std::thread([=] { currentTask = task; fn(arg); }).detach();
  return pdPASS;
}
inline TaskHandle_t xTaskGetCurrentTaskHandle() { return currentTask; }
inline int xTaskNotifyGive(TaskHandle_t task) {
  { std::lock_guard<std::mutex> lock(task->mutex); ++task->count; }
  task->cv.notify_one(); return pdTRUE;
}
inline unsigned ulTaskNotifyTake(int, uint32_t ms) {
  std::unique_lock<std::mutex> lock(currentTask->mutex);
  currentTask->cv.wait_for(lock, std::chrono::milliseconds(ms), [] { return currentTask->count; });
  unsigned taken = currentTask->count; currentTask->count = 0; return taken;
}
inline void vTaskDelay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
inline void vTaskDelete(void*) {}
inline int xTaskCreatePinnedToCoreWithCaps(void (*fn)(void*), const char* name, unsigned stack, void* arg,
                                           unsigned priority, TaskHandle_t* handle, int core, unsigned) {
  return xTaskCreatePinnedToCore(fn, name, stack, arg, priority, handle, core);
}
inline void vTaskDeleteWithCaps(void* task) { vTaskDelete(task); }
''')
    (fake / "esp_heap_caps.h").write_text(r'''
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
static inline void* heap_caps_malloc(size_t n, int caps) { (void)caps; return malloc(n); }
static inline void* heap_caps_calloc(size_t count, size_t n, int caps) { (void)caps; return calloc(count, n); }
static inline void heap_caps_free(void* p) { free(p); }
''')
    (fake / "esp_attr.h").write_text('#pragma once\n#define IRAM_ATTR\n')
    (fake / "esp_timer.h").write_text(r'''
#pragma once
#include <stdint.h>
#include <chrono>
inline int64_t esp_timer_get_time() {
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
''')
    (work / "session_test.cpp").write_text(r'''
#include <gameboy/GameBoy.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
using namespace std::chrono_literals;
using gameboy::Phase;
gameboy::Session* activeSession = nullptr;
struct Signals {
  std::atomic<int> frames{0}, audio{0}, phaseChanges{0};
  std::atomic<int64_t> sampleUs{0};
  std::atomic<uint32_t> lastRendered{0}, widestGap{0};
};
void phaseChanged(void* context) { static_cast<Signals*>(context)->phaseChanges++; }
int64_t sampleTime(void* context) { return static_cast<Signals*>(context)->sampleUs.load(); }
uint8_t buttons(void*) { return 0; }
void frame(void* context, const uint8_t*, size_t size) {
  if (size != 5760) std::abort();
  auto* signals = static_cast<Signals*>(context);
  signals->frames++;
  const uint32_t index = activeSession->status().frames;
  const uint32_t gap = index - signals->lastRendered.load();
  if (gap > signals->widestGap) signals->widestGap = gap;
  signals->lastRendered = index;
}
void audio(void* context, const int16_t*, size_t count) {
  if (count != 523 && count != 524) std::abort();
  static_cast<Signals*>(context)->audio++;
}
std::string contents(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}
void writeAll(const std::string& path, const std::string& bytes) {
  std::ofstream(path, std::ios::binary) << bytes;
}
template <typename F> void until(F predicate) {
  for (int i = 0; i < 500; ++i) {
    if (predicate()) return;
    std::this_thread::sleep_for(10ms);
  }
  const auto state = activeSession->status();
  std::fprintf(stderr, "timed out: phase=%u error=%d message=%s frames=%u\n",
      unsigned(state.phase), state.error, state.errorMessage, state.frames); std::abort();
}
int main(int argc, char** argv) {
  if (argc != 3) return 2;
  Signals signals;
  gameboy::Session session;
  activeSession = &session;
  if (session.hasCheckpoint(argv[1])) return 11;
  if (!session.begin({&signals, buttons, frame, audio}) || !session.start(argv[1])) return 3;
  until([&] { return session.status().phase == Phase::Playing; });
  until([&] { return signals.frames >= 4 && signals.audio >= 8; });
  session.requestPause();
  until([&] { return session.status().phase == Phase::Paused; });
  int before = signals.frames.load();
  // The producer hands off each completed emulator frame; the display
  // consumer is responsible for coalescing to its own refresh cadence.
  if (before != int(session.status().frames)) return 22;
  std::this_thread::sleep_for(100ms);
  if (signals.frames != before || !session.status().stateAvailable) return 4;
  session.requestResume();
  until([&] { return session.status().phase == Phase::Playing && signals.frames > before; });
  session.requestStop();
  until([&] { return session.status().phase == Phase::Idle; });
  if (!session.join(1000)) return 5;
  if (!session.hasCheckpoint(argv[1])) return 12;
  if (!session.start(argv[1], true)) return 6;
  until([&] { return session.status().phase == Phase::Playing; });
  until([&] { return signals.frames > before + 3; });
  std::filesystem::create_directory(std::string(argv[1]) + ".state.tmp");
  session.requestPause();
  until([&] { return session.status().phase == Phase::SaveFailed; });
  before = signals.frames.load();
  std::this_thread::sleep_for(100ms);
  if (signals.frames != before) return 7;
  std::filesystem::remove(std::string(argv[1]) + ".state.tmp");
  session.requestRetrySave();
  until([&] { return session.status().phase == Phase::Paused; });
  session.requestStop();
  until([&] { return session.status().phase == Phase::Idle; });
  if (!session.join(1000)) return 8;
  if (!session.start(argv[1])) return 9;
  until([&] { return session.status().phase == Phase::Playing; });
  until([&] { return signals.frames > before + 7; });
  std::filesystem::create_directory(std::string(argv[1]) + ".state.tmp");
  session.requestStop();
  until([&] { return session.status().phase == Phase::SaveFailed; });
  std::this_thread::sleep_for(50ms);
  std::filesystem::remove(std::string(argv[1]) + ".state.tmp");
  session.requestRetrySave();
  until([&] {
    const auto phase = session.status().phase;
    if (phase == Phase::Paused) std::abort();
    return phase == Phase::Idle;
  });
  if (!session.join(1000)) return 10;
  // The battery writer sleeps for 250 ms before its SD write in this host
  // build. The emulation callbacks must continue during that delay, and a
  // stop must wait for the writer before freeing its snapshot buffer.
  if (!session.start(argv[2])) return 13;
  until([&] { return session.status().phase == Phase::Playing; });
  until([&] { return session.status().frames >= 12; });
  const auto save = std::string(argv[2]).substr(0, std::string(argv[2]).size() - 2) + "sav";
  if (std::filesystem::exists(save)) return 14;
  before = signals.frames.load();
  std::this_thread::sleep_for(70ms);
  if (signals.frames <= before) return 15;
  session.requestStop();
  if (session.join(0)) return 16;
  until([&] { return session.status().phase == Phase::Idle; });
  if (!session.join(1000) || !std::filesystem::exists(save)) return 17;
  { auto* file = std::fopen(argv[2], "r+b");
    if (!file || std::fseek(file, 0x156, SEEK_SET) || std::fputc(0x5b, file) == EOF ||
        std::fclose(file)) return 21;
  }
  std::filesystem::create_directory(save + ".tmp");
  if (!session.start(argv[2])) return 18;
  until([&] { return session.status().phase == Phase::SaveFailed; });
  before = signals.frames.load();
  std::this_thread::sleep_for(70ms);
  if (signals.frames != before) return 19;
  std::filesystem::remove(save + ".tmp");
  session.requestRetrySave();
  until([&] { return session.status().phase == Phase::Paused; });
  session.requestStop();
  until([&] { return session.status().phase == Phase::Idle; });
  if (!session.join(1000)) return 20;
  // Slots: each is its own save, and only a successful load changes the running game.
  const std::string rom = argv[2], checkpoint = rom + ".state";
  auto paused = [&] { return session.status().phase == Phase::Paused; };
  auto finish = [&] {
    session.requestStop();
    until([&] { return session.status().phase == Phase::Idle; });
    if (!session.join(1000)) std::exit(60);
  };
  auto playThenPause = [&] {
    const auto from = session.status().frames;
    until([&] { return session.status().frames >= from + 12; });
    session.requestPause();
    until(paused);
  };
  for (unsigned slot = 1; slot <= gameboy::kSaveSlots; ++slot) if (session.hasSave(rom.c_str(), slot)) return 41;
  if (!session.hasSave(rom.c_str(), 0) || session.hasSave(rom.c_str(), 4) || session.hasSave("/elsewhere.gb", 1)) return 42;
  if (session.requestSaveSlot(1) || session.startFromSlot(argv[2], 0) || session.startFromSlot(argv[2], 4)) return 43;
  if (!session.start(argv[2])) return 44;
  until([&] { return session.status().phase == Phase::Playing; });
  if (session.requestSaveSlot(1) || session.requestLoadSlot(1)) return 45;
  playThenPause();
  if (session.requestSaveSlot(0) || session.requestSaveSlot(4)) return 46;
  if (!session.requestSaveSlot(1) || session.requestSaveSlot(2)) return 47;
  until(paused);
  if (session.status().slotResult != gameboy::SlotResult::Saved || !session.hasSave(rom.c_str(), 1)) return 48;
  const auto first = contents(rom + ".state.1");
  if (first != contents(checkpoint)) return 49;
  session.requestResume();
  playThenPause();
  if (contents(checkpoint) == first || contents(rom + ".state.1") != first) return 50;
  // An empty slot cannot be loaded, and a failed write keeps the slot's old save.
  const auto later = contents(checkpoint);
  if (!session.requestLoadSlot(2)) return 51;
  until(paused);
  if (session.status().slotResult != gameboy::SlotResult::LoadFailed) return 52;
  std::filesystem::create_directory(rom + ".state.1.tmp");
  if (!session.requestSaveSlot(1)) return 53;
  until(paused);
  std::filesystem::remove(rom + ".state.1.tmp");
  if (session.status().slotResult != gameboy::SlotResult::SaveFailed || contents(rom + ".state.1") != first) return 54;
  if (!session.requestSaveSlot(3)) return 55;
  until(paused);
  if (contents(rom + ".state.3") != later) return 56;
  // A loaded slot becomes the game's progress: both its checkpoint and its battery save.
  writeAll(save, std::string(contents(save).size(), '\x11'));
  if (!session.requestLoadSlot(1)) return 57;
  until(paused);
  if (session.status().slotResult != gameboy::SlotResult::Loaded || contents(checkpoint) != later) return 58;
  finish();
  if (contents(checkpoint) != first || contents(save)[0] != 0x5b) return 59;
  // A start that is stopped before its first frame replaces nothing on the card.
  static std::atomic<bool> hold{false};
  gameboy::Session held;
  activeSession = &held;
  if (!held.begin({&signals, buttons, frame, audio, nullptr, 33334, [](void*) {
        while (hold) std::this_thread::sleep_for(1ms);
      }})) return 61;
  const std::string marker(contents(save).size(), '\x22');
  for (const unsigned slot : {0u, 3u}) {
    writeAll(save, marker);
    hold = true;
    if (!(slot ? held.startFromSlot(argv[2], slot) : held.start(argv[2]))) return 62;
    until([&] { return held.status().phase == Phase::Playing; });
    held.requestStop();
    hold = false;
    until([&] { return held.status().phase == Phase::Idle; });
    if (!held.join(1000)) return 63;
    if (contents(checkpoint) != first || contents(save) != marker) return 64;
  }
  // Starting from a slot plays on from it. A damaged one is refused and changes nothing.
  activeSession = &session;
  if (!session.startFromSlot(argv[2], 3)) return 65;
  until([&] { return session.status().phase == Phase::Playing; });
  playThenPause();
  finish();
  if (contents(checkpoint) == first || contents(checkpoint) == later || contents(save)[0] != 0x5b) return 66;
  const auto kept = contents(checkpoint);
  writeAll(rom + ".state.2", "damaged");
  if (!session.hasSave(rom.c_str(), 2) || !session.startFromSlot(argv[2], 2)) return 67;
  until([&] { return session.status().phase == Phase::Error; });
  if (!session.join(1000) || session.status().error != -18 || contents(checkpoint) != kept) return 68;
  // Without a sample-time hook every emulated frame is drawn.
  const int priorFrames = signals.frames.load();
  if (!session.start(argv[1])) return 30;
  until([&] { return session.status().frames >= 20; });
  session.requestPause();
  until([&] { return session.status().phase == Phase::Paused; });
  if (session.status().rendered != session.status().frames ||
      signals.frames - priorFrames != int(session.status().frames)) return 31;
  session.requestStop();
  until([&] { return session.status().phase == Phase::Idle; });
  if (!session.join(1000)) return 32;
  // A display sample far in the future lets frames be skipped, never two in a row,
  // while audio is still produced for every emulated frame.
  Signals skipping;
  gameboy::Session skipper;
  activeSession = &skipper;
  skipping.sampleUs = std::chrono::duration_cast<std::chrono::microseconds>(
      (std::chrono::steady_clock::now() + 1h).time_since_epoch()).count();
  if (!skipper.begin({&skipping, buttons, frame, audio, sampleTime, 33334, phaseChanged}) ||
      !skipper.start(argv[1])) return 33;
  until([&] { return skipper.status().frames >= 40; });
  skipper.requestPause();
  until([&] { return skipper.status().phase == Phase::Paused; });
  const auto skipStatus = skipper.status();
  if (skipStatus.rendered >= skipStatus.frames || skipStatus.rendered < 2) return 34;
  if (skipping.frames != int(skipStatus.rendered) || skipping.widestGap > 2) return 35;
  if (skipping.audio != int(skipStatus.frames)) return 36;
  // A sample time already past means nothing can be skipped.
  skipping.sampleUs = 1;
  skipper.requestResume();
  until([&] { return skipper.status().phase == Phase::Playing; });
  const auto before2 = skipper.status();
  until([&] { return skipper.status().frames >= before2.frames + 20; });
  skipper.requestPause();
  until([&] { return skipper.status().phase == Phase::Paused; });
  const auto after2 = skipper.status();
  if (after2.rendered - before2.rendered < after2.frames - before2.frames - 1) return 37;
  // Resume wakes the paused task through its notification, not a poll.
  std::vector<double> latencies;
  for (int i = 0; i < 20; ++i) {
    const auto asked = std::chrono::steady_clock::now();
    skipper.requestResume();
    while (skipper.status().phase != Phase::Playing) std::this_thread::sleep_for(100us);
    latencies.push_back(std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - asked).count());
    skipper.requestPause();
    until([&] { return skipper.status().phase == Phase::Paused; });
  }
  std::sort(latencies.begin(), latencies.end());
  if (latencies[10] > 3.0) { std::fprintf(stderr, "resume median %.2f ms\n", latencies[10]); return 38; }
  skipper.requestSave();
  until([&] { return skipper.status().phase == Phase::Paused; });
  skipper.requestStop();
  until([&] { return skipper.status().phase == Phase::Idle; });
  if (!skipper.join(1000)) return 39;
  // Loading, Playing, 22 pause/resume pairs, Saving and Stopping each announce themselves,
  // plus the notice after the task has finished.
  if (skipping.phaseChanges < 40) return 40;
  std::puts("PASS: autostart, pause boundary, async battery autosave, drain, failure retention, retry, stop, save slots");
}
''')
    objects = []
    for source in ["gb_core/gb_emulator.c", "gb_core/gb_video.c",
                   "gb_core/vendor/minigb_apu/minigb_apu.c",
                   "storage/game_catalog.c", "storage/rom_file.c",
                   "storage/save_file.c", "storage/state_file.c"]:
        path = root / "src" / source
        obj = work / (path.name + ".o")
        subprocess.run(["cc", "-std=gnu11", "-O3", "-Wno-unknown-attributes",
                        "-DESP_PLATFORM", "-I" + str(fake),
                        "-DMINIGB_APU_AUDIO_FORMAT_S16SYS",
                        "-I" + str(root / "src/gb_core"), "-I" + str(root / "src/storage"),
                        "-c", str(path), "-o", str(obj)], check=True)
        objects.append(str(obj))
    executable = work / "session_test"
    subprocess.run(["c++", "-std=gnu++17", "-pthread", "-DARDUINO_ARCH_ESP32",
                    "-DGAMEBOY_AUTOSAVE_US=100000", "-DGAMEBOY_TEST_SAVE_DELAY_MS=250",
                    '-DGAMEBOY_ROM_DIRECTORY="' + str(romdir) + '"',
                    "-I" + str(fake), "-I" + str(root / "include"), "-I" + str(root / "src"),
                    str(root / "src/GameBoy.cpp"), str(work / "session_test.cpp"), *objects,
                    "-o", str(executable)], check=True)
    subprocess.run([str(executable), str(rom), str(battery)], check=True)
