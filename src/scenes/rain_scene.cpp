// Rain 雨場景。
// 可調參數、類別與字元集都在這個檔案裡；外部只透過 makeRainScene() 取得場景。
#include "scenes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "../core/scene.h"
#include "../core/types.h"
#include "../core/util.h"
#include "../core/wind.h"
#include "../core/world.h"

namespace {

// ---- 可調參數 ----
// 景深層由遠到近（近的畫在上面）。層數 = 這一區第一個陣列的長度；
// 所有「每層一個值」的陣列長度必須一致，不一致編譯時會報錯。
constexpr float RAIN_FALL_SPEED[]  = {18.0f, 28.0f, 40.0f};  // 落下速度（列／秒），固定不可調；最近一層 ÷ ROWS_PER_METER = 自然落速（約 6 公尺／秒）
constexpr int   RAIN_STREAK_LEN[]  = {2, 3, 5};              // 雨絲長度（列）；建議不小於「每幀位移」= 速度 / FPS
constexpr int   RAIN_LAYER_SHARE_PERCENT[] = {45, 35, 20};   // 各層佔雨滴總數的百分比（加起來 100）
constexpr float RAIN_SPEED_JITTER = 0.1f;                     // 每滴速度的隨機偏差（±10%）

// X 鍵：密度，每格畫面面積平均有幾滴雨，由稀疏到密集（檔位數 = 陣列長度）
constexpr float RAIN_DENSITY_LEVELS[] = {0.015f, 0.04f, 0.09f};
constexpr int   RAIN_DEFAULT_DENSITY_LEVEL = 1;

// 風對雨的影響：雨滴的橫向速度 = 側風風速 × RAIN_WIND_FOLLOW（1 = 完全跟著風走）。
// 落下的垂直速度不受風影響；雨絲的斜率（橫向幾格 / 縱向幾列）由「側風風速」和「最近一層的落速」
// 自動換算（見 core/world.h），不需要另外設定。終端機格子約 1:2，斜率 0.5 約等於 '\' 字元本身的傾斜角。
constexpr float RAIN_WIND_FOLLOW = 1.0f;
// 實際斜率小於此值時畫成直線，否則畫成 '/' 或 '\'
constexpr float RAIN_VERTICAL_THRESHOLD = 0.2f;
// 垂直雨絲的字元：遠、中、近（¦ 是 U+00A6，窄寬度、各字型都有，用來表現遠處較淡的細絲）
constexpr uint16_t RAIN_VERTICAL_GLYPH[] = {0x00A6, '|', '|'};

// 雨絲顏色（xterm 256 色編號）：每層一組，頭部較亮、尾巴較暗
constexpr int RAIN_HEAD_COLOR[] = {31, 39, 117};
constexpr int RAIN_TAIL_COLOR[] = {24, 32, 39};
constexpr int RAIN_PANEL_BORDER_COLOR = 39;         // 中央看板：邊框
constexpr int RAIN_PANEL_TEXT_COLOR   = 159;        // 中央看板：文字

class RainScene : public Scene {
public:
    explicit RainScene(Wind& wind) : wind_(wind) {
        // 調色盤：每層兩個色位（頭部、尾巴）加上面板的邊框與文字。
        // 每個色碼都以 0 開頭、自帶完整屬性，不依賴前一格留下的粗體狀態。
        colors_[0] = sgr256(RAIN_PANEL_BORDER_COLOR, true);
        colors_[1] = sgr256(RAIN_PANEL_TEXT_COLOR, true);
        pal_[PAL_PANEL_BORDER] = colors_[0].c_str();
        pal_[PAL_PANEL_TEXT]   = colors_[1].c_str();
        for (int l = 0; l < LAYERS; ++l) {
            colors_[2 + 2 * l]     = sgr256(RAIN_HEAD_COLOR[l], false);
            colors_[2 + 2 * l + 1] = sgr256(RAIN_TAIL_COLOR[l], false);
            pal_[headColor(l)] = colors_[2 + 2 * l].c_str();
            pal_[tailColor(l)] = colors_[2 + 2 * l + 1].c_str();
        }
    }

    // pal_ 指向自己的字串成員，所以不可複製或搬移
    RainScene(const RainScene&) = delete;
    RainScene& operator=(const RainScene&) = delete;

    void resize(int w, int h) override {
        width_ = w;
        height_ = h;
        for (int l = 0; l < LAYERS; ++l)
            adjustLayer(l, /*rescatter=*/true); // 開場就已經在下雨：粒子散佈在整個畫面
    }

    void update(float dt) override {
        if (width_ <= 0 || height_ <= 0) return;
        const float slant = currentSlant();
        const float w = static_cast<float>(width_);
        for (int l = 0; l < LAYERS; ++l) {
            const float len = static_cast<float>(RAIN_STREAK_LEN[l]);
            for (Drop& d : layers_[l]) {
                const float dy = RAIN_FALL_SPEED[l] * d.speed * dt;
                d.y += dy;
                d.x += slant * dy;
                d.x = std::fmod(d.x, w);          // 橫向環繞：密度不會因為風而偏向某一側
                if (d.x < 0.0f) d.x += w;
                if (d.y - len >= static_cast<float>(height_))
                    spawn(d, l, /*anywhere=*/false); // 整條雨絲都落出畫面：從頂端重新落下
            }
        }
    }

    void draw(Cell* grid, int w, int h, const Rect&) override {
        if (w <= 0 || h <= 0) return;
        const float slant = currentSlant();
        const bool vertical = std::fabs(slant) < RAIN_VERTICAL_THRESHOLD;
        // 風往右吹，雨往右下落，雨絲從左上連到右下 → '\'；往左吹則是 '/'
        const uint16_t slantGlyph = static_cast<uint16_t>(slant > 0.0f ? '\\' : '/');

        for (int l = 0; l < LAYERS; ++l) {                 // 由遠到近
            const uint16_t glyph = vertical ? RAIN_VERTICAL_GLYPH[l] : slantGlyph;
            for (const Drop& d : layers_[l]) {
                const int headRow = static_cast<int>(std::floor(d.y - 0.5f));
                for (int k = 0; k < RAIN_STREAK_LEN[l]; ++k) {
                    const int cy = headRow - k;            // 從頭部往上，每列一格
                    if (cy < 0 || cy >= h) continue;
                    // 這一列的橫向位置：沿著雨絲往回推 slant × 與頭部的列距
                    const float xr = d.x - slant * (d.y - (static_cast<float>(cy) + 0.5f));
                    int cx = static_cast<int>(std::floor(xr)) % w;
                    if (cx < 0) cx += w;
                    grid[static_cast<size_t>(cy) * w + cx] =
                        Cell{glyph, k == 0 ? headColor(l) : tailColor(l)};
                }
            }
        }
    }

    bool onKey(int key) override {
        if (wind_.handleKey(key)) return false;            // ← →：風向（風的狀態與 Snow 共用）
        if (key == 'X') {                                  // X：密度循環
            densityLevel_ = (densityLevel_ + 1) % DENSITY_LEVEL_COUNT;
            for (int l = 0; l < LAYERS; ++l)
                adjustLayer(l, /*rescatter=*/false);       // 增加的粒子隨機出現在畫面上，減少的直接移除
        }
        return false;                                      // 配色固定，不需要整幀重畫
    }

    const char* const* palette() const override { return pal_; }

private:
    static constexpr int LAYERS = countOf(RAIN_FALL_SPEED);   // 景深層數 = 參數陣列長度
    static constexpr int DENSITY_LEVEL_COUNT = countOf(RAIN_DENSITY_LEVELS);
    static_assert(countOf(RAIN_STREAK_LEN) == LAYERS, "RAIN_STREAK_LEN needs one entry per layer");
    static_assert(countOf(RAIN_LAYER_SHARE_PERCENT) == LAYERS, "RAIN_LAYER_SHARE_PERCENT needs one entry per layer");
    static_assert(countOf(RAIN_VERTICAL_GLYPH) == LAYERS, "RAIN_VERTICAL_GLYPH needs one entry per layer");
    static_assert(countOf(RAIN_HEAD_COLOR) == LAYERS, "RAIN_HEAD_COLOR needs one entry per layer");
    static_assert(countOf(RAIN_TAIL_COLOR) == LAYERS, "RAIN_TAIL_COLOR needs one entry per layer");
    static_assert(PAL_SCENE_0 + 2 * LAYERS <= PAL_SIZE, "too many layers for the palette (raise PAL_SIZE)");
    static_assert(RAIN_DEFAULT_DENSITY_LEVEL >= 0 && RAIN_DEFAULT_DENSITY_LEVEL < DENSITY_LEVEL_COUNT,
                  "RAIN_DEFAULT_DENSITY_LEVEL is out of range");

    static uint8_t headColor(int layer) { return static_cast<uint8_t>(PAL_SCENE_0 + 2 * layer); }
    static uint8_t tailColor(int layer) { return static_cast<uint8_t>(PAL_SCENE_0 + 2 * layer + 1); }

    // 目前雨絲的斜率（橫向格 / 縱向列，帶正負號，往右為正）：
    // 側風速度換成「列／秒」，除以最近一層的落速得到視覺上的 tanθ，再乘 CELL_ASPECT 換成格數
    float currentSlant() const {
        const float windRowsPerSec = wind_.speedMps() * RAIN_WIND_FOLLOW * ROWS_PER_METER;
        return windRowsPerSec / RAIN_FALL_SPEED[LAYERS - 1] * CELL_ASPECT;
    }

    struct Drop {
        float x = 0.0f, y = 0.0f; // 頭部位置（格子座標；格子 c 涵蓋 [c, c+1)），y 可為負（還在畫面上方）
        float speed = 1.0f;       // 這一滴的速度倍率（接近 1）
    };

    // 重新生成一滴雨。anywhere = true：散佈在整個「一輪行程」上（開場、增加密度時）；
    // false：從畫面頂端上方一點點開始（落出畫面後重生）。兩者在穩態下的垂直分佈一致。
    void spawn(Drop& d, int layer, bool anywhere) const {
        const float len = static_cast<float>(RAIN_STREAK_LEN[layer]);
        d.x = frand() * static_cast<float>(width_);
        d.y = anywhere ? -len + frand() * (static_cast<float>(height_) + 2.0f * len)
                       : -frand() * len;
        d.speed = 1.0f + (frand() * 2.0f - 1.0f) * RAIN_SPEED_JITTER;
    }

    size_t targetCount(int layer) const {
        const double total = static_cast<double>(width_) * height_ * RAIN_DENSITY_LEVELS[densityLevel_];
        return static_cast<size_t>(std::lround(total * RAIN_LAYER_SHARE_PERCENT[layer] / 100.0));
    }

    // 讓這一層的雨滴數量符合目前的密度與視窗大小
    void adjustLayer(int layer, bool rescatter) {
        std::vector<Drop>& v = layers_[layer];
        const size_t n = targetCount(layer);
        if (rescatter) v.clear();
        if (v.size() > n) v.resize(n);
        while (v.size() < n) {
            Drop d;
            spawn(d, layer, /*anywhere=*/true);
            v.push_back(d);
        }
    }

    Wind& wind_;
    int width_ = 0, height_ = 0;
    int densityLevel_ = RAIN_DEFAULT_DENSITY_LEVEL;
    std::vector<Drop> layers_[LAYERS];
    std::string colors_[2 + 2 * LAYERS];
    const char* pal_[PAL_SIZE] = {};
};

} // namespace

std::unique_ptr<Scene> makeRainScene(Wind& wind) { return std::make_unique<RainScene>(wind); }
