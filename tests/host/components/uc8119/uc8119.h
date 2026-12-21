#pragma once
// Simulated display: keeps the contract of the real driver for commit() and is_dirty()
#include <cstring>
#include "esphome/core/component.h"

namespace esphome {
namespace uc8119 {

class UC8119 : public Component {
 public:
  UC8119() {
    this->clear();
    memset(this->panel_, 0xFF, sizeof(this->panel_));
  }
  void set_fail_first(uint32_t n) { this->failures_left_ = n; }

  void set_segment(uint8_t i, bool on) {
    if (i >= sizeof(this->fb_) * 8) return;
    uint8_t mask = 1 << (7 - i % 8);
    if (on) this->fb_[i / 8] &= ~mask; else this->fb_[i / 8] |= mask;
  }
  void clear() { memset(this->fb_, 0xFF, sizeof(this->fb_)); }
  bool is_ready() const { return true; }
  bool is_dirty() const { return this->pending_ || memcmp(this->fb_, this->panel_, sizeof(this->fb_)) != 0; }
  bool commit() {
    this->calls++;
    if (!this->is_dirty()) return false;
    if (this->failures_left_ > 0) {
      this->failures_left_--;
      this->pending_ = true;
      return false;
    }
    memcpy(this->panel_, this->fb_, sizeof(this->fb_));
    this->pending_ = false;
    this->refreshes++;
    return true;
  }

  uint32_t calls{0};      // all commit() calls
  uint32_t refreshes{0};  // successful ones

 protected:
  uint8_t fb_[17];
  uint8_t panel_[17];
  uint32_t failures_left_{0};
  bool pending_{false};
};

}  // namespace uc8119
}  // namespace esphome
