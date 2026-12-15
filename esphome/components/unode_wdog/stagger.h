// UNODE network watchdog: anti-inrush stagger gate (no hardware, no ESPHome; host-tested in tools/wdog-test).
// Several outlets can decide to switch their relay at the same moment (one switch or router down takes all targets
// with it). Their power bricks must not all come back at once on a small inverter, so the glue code lets at most one
// relay change state per stagger_delay_ms, whatever the direction. The others wait their turn (round robin).
#pragma once
#include <stdint.h>

namespace wdog_core {

class StaggerGate {
 public:
  void set_delay(uint32_t ms) { delay_ = ms; }
  uint32_t delay() const { return delay_; }
  // May a relay change state now?
  bool allowed(uint32_t now) const { return !have_ || delay_ == 0 || (uint32_t) (now - last_) >= delay_; }
  // A relay changed state now.
  void note(uint32_t now) {
    have_ = true;
    last_ = now;
  }

 private:
  uint32_t delay_ = 5000;
  uint32_t last_ = 0;
  bool have_ = false;
};

}  // namespace wdog_core
