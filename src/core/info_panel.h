// 面板層：中央資訊看板。
// 每幀的流程：refresh() 取得「保留區」→ 場景畫它自己的 → draw() 把看板疊上去。
// 看板顏色不在這裡決定：邊框用 PAL_PANEL_BORDER、文字用 PAL_PANEL_TEXT，由目前場景的調色盤給值。
// 看板不碰任何系統 API：CPU / RAM / 時間由平台層取樣後以 SysInfo 傳進來。
#pragma once

#include <string>
#include <vector>

#include "core/types.h"

class InfoPanel {
public:
    void toggle() { visible_ = !visible_; }

    // 每幀呼叫，info 是平台層取樣的系統讀數。
    // 回傳看板佔用的保留區（含四周各 1 格留白）；看板關閉時回傳空矩形。
    Rect refresh(int w, int h, const SysInfo& info);

    // 把看板寫進格子陣列：先把保留區清成空白（不論場景畫了什麼），再畫文字
    void draw(Cell* grid, int w, int h) const;

private:
    void buildLines(const SysInfo& info);

    bool visible_ = true;     // 程式啟動時固定顯示
    std::vector<std::string> lines_;
    int boxW_ = 0, boxH_ = 0, startX_ = 0, startY_ = 0;
    Rect reserved_;
};
