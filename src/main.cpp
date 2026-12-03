// ============================================================
//  main.cpp — 外殼：主迴圈、全域按鍵、場景切換
//
//  架構分成四塊，彼此只透過 core/ 裡的幾個小型別溝通：
//
//    平台層  platform/：主控台、鍵盤、影格計時、CPU / RAM / 時間取樣
//            介面是 platform.h，目前只有 Windows 實作；整個專案只有實作檔會碰作業系統 API
//    輸出層  core/renderer.*：格子網格與差異比對，只產生要輸出的字串
//    面板層  core/info_panel.*：中央資訊看板，由外殼在場景畫完之後疊上去
//    模擬層  scenes/ 底下每個場景一個檔案，各自決定每一格該顯示什麼、處理自己專屬的按鍵
//
//  按鍵：
//    全域（外殼處理）  Enter 看板開關 ／ A、S 上一個、下一個場景（循環）／ Q、Esc 離開
//    Matrix 場景       Space 換配色 ／ Z 落速 ／ X 密度（皆循環）
//    Rain / Snow 場景  ← → 風向（吹向左 / 無 / 吹向右，不循環）
//                      X 密度（循環；數量與亮度都是漸進地變化，不會突然冒出或消失）
//                      風向兩個場景共用，切換場景時保持不變；風速與落下斜度的換算見 core/wind.cpp、core/world.h
//  其餘按鍵一律轉交給目前的場景，場景不認得的就忽略。
//  目錄（皆在 src/ 底下）：core/（型別、Scene 介面、風、小工具、Renderer、InfoPanel）、
//        platform/（作業系統相關）、scenes/（各場景與場景清單）。
//  編譯：在專案根目錄執行 build.bat（自動收集 src/ 底下所有 .cpp）。
// ============================================================

#include <cstddef>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <vector>

#include "core/info_panel.h"
#include "core/renderer.h"
#include "core/scene.h"
#include "core/types.h"
#include "core/wind.h"
#include "platform/platform.h"
#include "scenes/scenes.h"

// ============================================================
//  可調參數（外殼）。各場景與風的參數在它們自己的檔案開頭。
// ============================================================

// ---- 全域 ----
constexpr int   TARGET_FPS = 15;                    // 目標畫面更新率
constexpr float MAX_DT = 0.1f;                      // 單幀時間上限（秒），避免視窗被卡住後雨滴瞬間飛出去
constexpr unsigned SYSINFO_INTERVAL_MS = 1000;      // CPU / RAM 更新間隔

// ============================================================
//  外殼：主迴圈
// ============================================================

int main() {
    ConsoleSession console;

    std::srand(static_cast<unsigned int>(std::time(nullptr)));

    Wind wind; // 風：Rain、Snow 共用，由外殼持有

    std::vector<std::unique_ptr<Scene>> scenes = makeAllScenes(wind);   // 新增場景只需要動 scenes/
    size_t sceneIdx = 0;

    Renderer renderer;
    InfoPanel panel;
    SystemSampler sampler(SYSINFO_INTERVAL_MS);
    FrameClock frameClock(TARGET_FPS, MAX_DT);

    int width = 0, height = 0;

    // 切換場景：新場景依目前視窗大小重新配置；索引對應的字與顏色都換了，所以整幀重畫
    auto switchTo = [&](size_t next) {
        if (next == sceneIdx) return;
        sceneIdx = next;
        scenes[sceneIdx]->resize(width, height);
        renderer.invalidate();
    };

    while (true) {
        // 1. 偵測鍵盤按鍵（無需按 Enter，非阻塞式偵測）
        if (console.keyAvailable()) {
            const int key = console.readKey();
            if (key == '\r') {                          // Enter：看板開關
                panel.toggle();
            } else if (key == 'A' || key == 'S') {      // A / S：上一個 / 下一個場景（循環）
                const size_t n = scenes.size();
                switchTo(key == 'A' ? (sceneIdx + n - 1) % n : (sceneIdx + 1) % n);
            } else if (key == 'Q' || key == 27 || key == 3) {
                break;                                  // 按 Q、ESC 或 Ctrl+C 退出
            } else if (key >= 0) {                      // 其餘交給目前的場景
                if (scenes[sceneIdx]->onKey(key)) renderer.invalidate();
            }
        }

        // 2. 動態取得目前終端機視窗大小（支援即時拉大縮小 RWD）
        int curW = width, curH = height;
        console.querySize(curW, curH);
        if (curW != width || curH != height) {
            width = curW;
            height = curH;
            console.write("\x1B[2J");
            renderer.resize(width, height);
            scenes[sceneIdx]->resize(width, height);
        }

        // 3. 組出這一幀：場景先畫，看板再疊上去
        Scene& scene = *scenes[sceneIdx];
        const Rect reserved = panel.refresh(width, height, sampler.sample());
        Cell* grid = renderer.beginFrame();
        scene.draw(grid, width, height, reserved);
        panel.draw(grid, width, height);

        // 4. 和上一幀比對並輸出
        console.write(renderer.present(scene.palette()));

        // 5. 推進模擬，然後睡到下一幀
        const float dt = frameClock.consumeDt();
        wind.step(dt);
        scene.update(dt);
        frameClock.waitNextFrame();
    }

    return 0;
}
