// 模擬層的介面（合約與呼叫時機見 docs/DESIGN.md §4）。
#pragma once

#include "core/types.h"

class Scene {
public:
    virtual ~Scene() = default;

    // 被切換進來或視窗大小改變時呼叫：重新配置並重新散佈內部狀態。
    virtual void resize(int w, int h) = 0;

    // 依實際經過的秒數推進模擬。
    virtual void update(float dt) = 0;

    // 把這一幀寫進 grid（w×h，列優先，已清成空白；w、h 等於最後一次 resize）。
    // reserved 是看板保留區，不必畫（看板關閉時為空矩形）。
    virtual void draw(Cell* grid, int w, int h, const Rect& reserved) = 0;

    // 場景專屬按鍵（字母為大寫、方向鍵為 K_*）。回傳 true = 顏色對應變了，需要整幀重畫。
    virtual bool onKey(int key) = 0;

    // 調色盤：PAL_SIZE 個元素，索引 = Cell.color，未使用的填 nullptr。
    virtual const char* const* palette() const = 0;
};
