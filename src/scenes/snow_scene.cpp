// Snow 雪場景。
// 可調參數、類別與字元集都在這個檔案裡；外部只透過 makeSnowScene() 取得場景。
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
constexpr float SNOW_FALL_SPEED[] = {2.5f, 4.5f, 7.0f};      // 落下速度（列／秒），固定不可調；最近一層 ÷ ROWS_PER_METER = 自然落速（約 1 公尺／秒）
constexpr float SNOW_SPEED_JITTER = 0.25f;                    // 每片速度的隨機偏差（±25%）
constexpr int   SNOW_LAYER_SHARE_PERCENT[] = {50, 33, 17};   // 各層佔雪花總數的百分比（加起來 100）

// 左右搖擺：每片雪有自己的相位、頻率與幅度（幅度 = 該層上限 × 0.5~1 的隨機倍率）
constexpr float SNOW_SWAY_AMPLITUDE[] = {0.5f, 1.0f, 1.8f};  // 各層搖擺幅度上限（格）
constexpr float SNOW_SWAY_FREQ_MIN = 0.8f;                    // 搖擺角速度範圍（rad/s；2π / 這個值 = 週期秒數）
constexpr float SNOW_SWAY_FREQ_MAX = 2.0f;

// X 鍵：密度，每格畫面面積平均有幾片雪，由稀疏到密集（檔位數 = 陣列長度）
constexpr float SNOW_DENSITY_LEVELS[] = {0.012f, 0.03f, 0.07f};
constexpr int   SNOW_DEFAULT_DENSITY_LEVEL = 1;

// 風對雪的影響：雪花的橫向速度 = 側風風速 × SNOW_WIND_FOLLOW（1 = 完全跟著風走）。
// 落下的垂直速度不受風影響。雪的自然落速慢（最近一層約 1 公尺／秒），所以同樣的風，
// 雪會比雨飄得斜得多，不需要另外設定。遠處的層依落速比例縮小橫向速度（視差，見 core/world.h）。
constexpr float SNOW_WIND_FOLLOW = 1.0f;

// 雪花字元（Unicode 碼點）：每列一層（由遠到近），每片雪生成時從該列隨機挑一個，之後不變。
// 每列最多 6 個，不足的自動補 0（0 代表這一列結束，所以字元本身不可為 0）。
// 預設只用 ASCII：寬度一定是 1 格、每種字型都有。想換更像雪花的字元，請先確認三件事：
//   1. 寬度：East Asian「Ambiguous」字元（如 U+00B7 · 、U+2022 • 、U+00B0 °）
//      在中日韓區域設定的 conhost 可能被當成 2 格，後面整行都會錯位；
//   2. 字型涵蓋：conhost 的字型回退比 Windows Terminal 弱，缺字會變方框或寬度不同；
//   3. emoji 呈現：U+2744 ❄ 之類可能被換成彩色 emoji 字型，不吃前景色。
// 候選：U+2219 ∙（寬度為中性，Consolas 有）。請在 conhost 與 Windows Terminal 都實際看過再採用。
constexpr uint16_t SNOW_GLYPHS[][6] = {
    {'.'},        // 遠
    {'+', '*'},   // 中
    {'*', 'o'},   // 近
};

// 雪花顏色（xterm 256 色編號）：遠 → 近由暗灰到亮白
constexpr int SNOW_COLOR[] = {245, 250, 231};
constexpr int SNOW_PANEL_BORDER_COLOR = 250;        // 中央看板：邊框
constexpr int SNOW_PANEL_TEXT_COLOR   = 231;        // 中央看板：文字
// ============================================================

// 每一列（層）至少要有一個字元，否則生成雪花時沒有東西可挑
constexpr bool snowGlyphRowsNonEmpty() {
    for (int r = 0; r < countOf(SNOW_GLYPHS); ++r)
        if (SNOW_GLYPHS[r][0] == 0) return false;
    return true;
}
static_assert(snowGlyphRowsNonEmpty(), "every row of SNOW_GLYPHS needs at least one glyph");

class SnowScene : public Scene {
public:
    explicit SnowScene(Wind& wind) : wind_(wind) {
        // 調色盤：面板邊框、面板文字，加上每層一個色位。每個色碼都自帶完整屬性（以 0 開頭）
        colors_[0] = sgr256(SNOW_PANEL_BORDER_COLOR, true);
        colors_[1] = sgr256(SNOW_PANEL_TEXT_COLOR, true);
        pal_[PAL_PANEL_BORDER] = colors_[0].c_str();
        pal_[PAL_PANEL_TEXT]   = colors_[1].c_str();
        for (int l = 0; l < LAYERS; ++l) {
            colors_[2 + l] = sgr256(SNOW_COLOR[l], false);
            pal_[flakeColor(l)] = colors_[2 + l].c_str();
            for (uint16_t g : SNOW_GLYPHS[l]) {      // 該層的字元表：讀到 0 為止
                if (g == 0) break;
                glyphs_[l].push_back(g);
            }
        }
    }

    // pal_ 指向自己的字串成員，所以不可複製或搬移
    SnowScene(const SnowScene&) = delete;
    SnowScene& operator=(const SnowScene&) = delete;

    void resize(int w, int h) override {
        width_ = w;
        height_ = h;
        for (int l = 0; l < LAYERS; ++l)
            adjustLayer(l, /*rescatter=*/true); // 開場就已經在下雪：散佈在整個畫面
    }

    void update(float dt) override {
        if (width_ <= 0 || height_ <= 0) return;
        const float w = static_cast<float>(width_);
        // 側風 → 最近一層的橫向速度（格／秒，帶正負號，往右為正）；其他層依落速比例縮小（透視）
        const float nearVx = wind_.speedMps() * SNOW_WIND_FOLLOW * ROWS_PER_METER * CELL_ASPECT;
        for (int l = 0; l < LAYERS; ++l) {
            const float windVx = nearVx * (SNOW_FALL_SPEED[l] / SNOW_FALL_SPEED[LAYERS - 1]);
            for (Flake& f : layers_[l]) {
                f.y += SNOW_FALL_SPEED[l] * f.speed * dt;
                f.x += windVx * dt;
                f.phase += f.omega * dt;
                if (f.phase > TWO_PI) f.phase -= TWO_PI;   // dt 有上限（MAX_DT），減一次就夠
                f.x = std::fmod(f.x, w);                   // 橫向環繞：密度不會因為風而偏向某一側
                if (f.x < 0.0f) f.x += w;
                if (f.y >= static_cast<float>(height_))
                    spawn(f, l, /*anywhere=*/false);       // 落出畫面：從頂端重新落下
            }
        }
    }

    void draw(Cell* grid, int w, int h, const Rect&) override {
        if (w <= 0 || h <= 0) return;
        for (int l = 0; l < LAYERS; ++l) {                 // 由遠到近，近的蓋過遠的
            for (const Flake& f : layers_[l]) {
                const int cy = static_cast<int>(std::floor(f.y));
                if (cy < 0 || cy >= h) continue;
                int cx = static_cast<int>(std::floor(f.x + f.amp * std::sin(f.phase))) % w;
                if (cx < 0) cx += w;
                grid[static_cast<size_t>(cy) * w + cx] = Cell{f.glyph, flakeColor(l)};
            }
        }
    }

    bool onKey(int key) override {
        if (wind_.handleKey(key)) return false;            // ← →：風向（風的狀態與 Rain 共用）
        if (key == 'X') {                                  // X：密度循環
            densityLevel_ = (densityLevel_ + 1) % DENSITY_LEVEL_COUNT;
            for (int l = 0; l < LAYERS; ++l)
                adjustLayer(l, /*rescatter=*/false);       // 增加的隨機出現在畫面上，減少的直接移除
        }
        return false;                                      // 配色固定，不需要整幀重畫
    }

    const char* const* palette() const override { return pal_; }

private:
    static constexpr int LAYERS = countOf(SNOW_FALL_SPEED);   // 景深層數 = 參數陣列長度
    static constexpr int DENSITY_LEVEL_COUNT = countOf(SNOW_DENSITY_LEVELS);
    static_assert(countOf(SNOW_LAYER_SHARE_PERCENT) == LAYERS, "SNOW_LAYER_SHARE_PERCENT needs one entry per layer");
    static_assert(countOf(SNOW_SWAY_AMPLITUDE) == LAYERS, "SNOW_SWAY_AMPLITUDE needs one entry per layer");
    static_assert(countOf(SNOW_COLOR) == LAYERS, "SNOW_COLOR needs one entry per layer");
    static_assert(countOf(SNOW_GLYPHS) == LAYERS, "SNOW_GLYPHS needs one row per layer");
    static_assert(PAL_SCENE_0 + LAYERS <= PAL_SIZE, "too many layers for the palette (raise PAL_SIZE)");
    static_assert(SNOW_DEFAULT_DENSITY_LEVEL >= 0 && SNOW_DEFAULT_DENSITY_LEVEL < DENSITY_LEVEL_COUNT,
                  "SNOW_DEFAULT_DENSITY_LEVEL is out of range");
    static constexpr float TWO_PI = 6.28318531f;

    static uint8_t flakeColor(int layer) { return static_cast<uint8_t>(PAL_SCENE_0 + layer); }

    struct Flake {
        float x = 0.0f, y = 0.0f; // 基準位置（不含搖擺）；y 可為負（還在畫面上方）
        float phase = 0.0f;       // 搖擺相位（rad）
        float omega = 1.0f;       // 搖擺角速度（rad/s）
        float amp = 1.0f;         // 搖擺幅度（格）
        float speed = 1.0f;       // 落速倍率（接近 1）
        uint16_t glyph = '*';
    };

    // 重新生成一片雪。anywhere = true：散佈在整個畫面高度（開場、增加密度時）；
    // false：從畫面頂端上方一點點開始（落出畫面後重生）。兩者在穩態下的垂直分佈一致。
    void spawn(Flake& f, int layer, bool anywhere) const {
        f.x = frand() * static_cast<float>(width_);
        f.y = anywhere ? frand() * static_cast<float>(height_) : -frand();
        f.speed = 1.0f + (frand() * 2.0f - 1.0f) * SNOW_SPEED_JITTER;
        f.phase = frand() * TWO_PI;
        f.omega = SNOW_SWAY_FREQ_MIN + (SNOW_SWAY_FREQ_MAX - SNOW_SWAY_FREQ_MIN) * frand();
        f.amp = SNOW_SWAY_AMPLITUDE[layer] * (0.5f + 0.5f * frand());
        const std::vector<uint16_t>& pool = glyphs_[layer];
        f.glyph = pool[static_cast<size_t>(std::rand()) % pool.size()];
    }

    size_t targetCount(int layer) const {
        const double total = static_cast<double>(width_) * height_ * SNOW_DENSITY_LEVELS[densityLevel_];
        return static_cast<size_t>(std::lround(total * SNOW_LAYER_SHARE_PERCENT[layer] / 100.0));
    }

    // 讓這一層的雪花數量符合目前的密度與視窗大小
    void adjustLayer(int layer, bool rescatter) {
        std::vector<Flake>& v = layers_[layer];
        const size_t n = targetCount(layer);
        if (rescatter) v.clear();
        if (v.size() > n) v.resize(n);
        while (v.size() < n) {
            Flake f;
            spawn(f, layer, /*anywhere=*/true);
            v.push_back(f);
        }
    }

    Wind& wind_;
    int width_ = 0, height_ = 0;
    int densityLevel_ = SNOW_DEFAULT_DENSITY_LEVEL;
    std::vector<Flake> layers_[LAYERS];
    std::vector<uint16_t> glyphs_[LAYERS];
    std::string colors_[2 + LAYERS];
    const char* pal_[PAL_SIZE] = {};
};

} // namespace

std::unique_ptr<Scene> makeSnowScene(Wind& wind) { return std::make_unique<SnowScene>(wind); }
