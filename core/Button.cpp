#include "Button.h"
#include "board.h"
#include "board_xiaodu.h"
#include "osal.h"

ButtonClass Button;
PowerClass Power;

static ButtonId map_xiaodu_key(int key)
{
    switch (key) {
    case XIAODU_KEY_PWR:       return BTN_K11;
    case XIAODU_KEY_MODE:      return BTN_K9;
    case XIAODU_KEY_MIC:       return BTN_K6;
    case XIAODU_KEY_NET_COMBO: return BTN_K6_K9;
    default:                   return BTN_NONE;
    }
}

ButtonId ButtonClass::current(uint16_t *out_raw) const
{
    return map_xiaodu_key(board_read_adkey(out_raw));
}

uint16_t ButtonClass::readRaw(void) const
{
    uint16_t raw = 0U;
    (void)board_read_adkey(&raw);
    return raw;
}

ButtonId ButtonClass::poll(uint16_t *out_raw)
{
    ButtonId key = current(out_raw);
    if (key == cand_) {
        if (cand_cnt_ < 2U) {
            cand_cnt_++;
        }
    } else {
        cand_ = key;
        cand_cnt_ = 1U;
    }

    if (cand_cnt_ >= 2U && cand_ != stable_) {
        ButtonId prev = stable_;
        stable_ = cand_;
        if (prev == BTN_NONE && stable_ != BTN_NONE) {
            return stable_;
        }
    }
    return BTN_NONE;
}

const char *ButtonClass::name(ButtonId id) const
{
    switch (id) {
    case BTN_K11:   return "K11";
    case BTN_K9:    return "K9";
    case BTN_K6:    return "K6";
    case BTN_K6_K9: return "K6+K9";
    default:        return "NONE";
    }
}

uint32_t PowerClass::batteryMillivolts(uint16_t *out_raw) const
{
    return board_read_vbat_mv(out_raw);
}

uint8_t PowerClass::batteryPercent(void) const
{
    return board_vbat_percent(board_read_vbat_mv(nullptr));
}

bool PowerClass::isCharging(void) const
{
    return board_is_charging() != 0;
}

uint32_t PowerClass::freeHeap(void) const
{
    return (uint32_t)xPortGetPhysiceMemorySize();
}

void PowerClass::rebootToBootloader(void) const
{
    board_reboot_to_bootloader();
}
