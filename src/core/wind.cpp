// 風的實作與檔位表。
#include "wind.h"

#include <algorithm>
#include <cmath>

#include "types.h"

namespace {

// ---- 可調參數 ----
// ← → 決定風向（吹向左 / 無 / 吹向右），↑ ↓ 決定風速（由慢到快；檔位數 = 陣列長度），兩者獨立。
// 這裡的數字是「相對風力」（0~1），各場景再乘上自己的最大值，所以同一檔風在雨和雪裡強度一致。
constexpr float WIND_STRENGTH_LEVELS[] = {0.3f, 0.65f, 1.0f};
constexpr float WIND_EASE_SECONDS = 0.8f;           // 風力追上目標值的時間常數（越大轉向越慢）

constexpr int WIND_LEVEL_COUNT = countOf(WIND_STRENGTH_LEVELS);
static_assert(WIND_LEVEL_COUNT >= 1, "WIND_STRENGTH_LEVELS must not be empty");

} // namespace

float Wind::target() const {
    return static_cast<float>(dir) * WIND_STRENGTH_LEVELS[level];
}

void Wind::step(float dt) {
    cur += (target() - cur) * (1.0f - std::exp(-dt / WIND_EASE_SECONDS));
}

bool Wind::handleKey(int key) {
    switch (key) {
    case K_LEFT:  dir   = std::max(-1, dir - 1);                       return true;
    case K_RIGHT: dir   = std::min(1, dir + 1);                        return true;
    case K_UP:    level = std::min(WIND_LEVEL_COUNT - 1, level + 1);   return true;
    case K_DOWN:  level = std::max(0, level - 1);                      return true;
    default:      return false;
    }
}
