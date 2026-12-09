#ifndef AC79_CORE_BUTTON_H
#define AC79_CORE_BUTTON_H

#include <stdint.h>

enum ButtonId {
    BTN_NONE  = 0,
    BTN_K11   = 1,
    BTN_K9    = 2,
    BTN_K6    = 3,
    BTN_K6_K9 = 4,
};

/**
 * Debounced ADKey input interface for Xiaodu PCB's 3 physical buttons + combo.
 */
class ButtonClass {
public:
    ButtonId current(uint16_t *out_raw = nullptr) const;
    uint16_t readRaw(void) const;
    ButtonId poll(uint16_t *out_raw = nullptr);
    const char *name(ButtonId id) const;

private:
    ButtonId cand_ = BTN_NONE;
    uint8_t cand_cnt_ = 0U;
    ButtonId stable_ = BTN_NONE;
};

/**
 * Battery voltage, USB charger status, heap stats, and bootloader handoff.
 */
class PowerClass {
public:
    uint32_t batteryMillivolts(uint16_t *out_raw = nullptr) const;
    uint8_t batteryPercent(void) const;
    bool isCharging(void) const;
    uint32_t freeHeap(void) const;
    void rebootToBootloader(void) const;
};

extern ButtonClass Button;
extern PowerClass Power;

#endif /* AC79_CORE_BUTTON_H */
