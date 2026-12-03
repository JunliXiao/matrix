// 模擬層的介面：每個場景（Matrix、Rain、Snow …）都實作它。
#pragma once

#include "core/types.h"

class Scene {
public:
    virtual ~Scene() = default;

    // 視窗大小改變，或這個場景剛被切換進來時呼叫。在這裡重新配置、重新散佈內部狀態。
    virtual void resize(int w, int h) = 0;

    // 依實際經過的時間 dt（秒）推進模擬。
    virtual void update(float dt) = 0;

    // 把這一幀的畫面寫進 grid（w×h，列優先；呼叫前已清成空白，w、h 永遠等於最後一次 resize）。
    // reserved 是中央看板的保留區：場景不必在那裡畫東西，外殼畫完之後會再清一次並疊上看板；
    // 有「逐格狀態」的場景可以順便在這裡重設該區的狀態。看板關閉時 reserved 是空矩形。
    virtual void draw(Cell* grid, int w, int h, const Rect& reserved) = 0;

    // 場景專屬按鍵（外殼已處理掉 Enter / A / S / Q）。字母鍵一律是大寫，方向鍵是 K_UP 等代碼。
    // 回傳 true 表示「索引對應到的顏色或字變了」，外殼會讓下一幀整幀重畫。
    virtual bool onKey(int key) = 0;

    // 目前的調色盤：PAL_SIZE 個元素，索引 = Cell.color，未使用的填 nullptr。
    virtual const char* const* palette() const = 0;
};
