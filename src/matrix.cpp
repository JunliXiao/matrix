// ============================================================
//  matrix.cpp — 終端機動畫的外殼（主迴圈、輸出層、面板層）
//
//  架構分成三塊，彼此只透過 core/ 裡的幾個小型別溝通：
//
//    輸出層  ConsoleSession / Renderer / FrameClock
//            只認得「格子網格」(Cell)，完全不知道畫面上是什麼
//    面板層  InfoPanel
//            中央資訊看板，由外殼在場景畫完之後疊上去
//    模擬層  Scene（scenes/ 底下每個場景一個檔案）
//            決定每一格該顯示什麼，並處理自己專屬的按鍵
//
//  按鍵：
//    全域（外殼處理）  Enter 看板開關 ／ A、S 上一個、下一個場景（循環）／ Q、Esc 離開
//    Matrix 場景       Space 換配色 ／ Z 落速 ／ X 密度（皆循環）
//    Rain / Snow 場景  ← → 風向（吹向左 / 無 / 吹向右，不循環）
//                      ↑ ↓ 風速（慢 / 中 / 快，不循環）／ X 密度（循環）
//                      風向風速兩個場景共用，切換場景時保持不變
//  其餘按鍵一律轉交給目前的場景，場景不認得的就忽略。
//  目錄：core/（型別、Scene 介面、風、小工具）、scenes/（各場景）；其餘仍在這個檔案。
//  編譯時要列出所有 .cpp（見 build.bat）；timeBeginPeriod / timeEndPeriod 需要 winmm。
// ============================================================

#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <conio.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include "core/scene.h"
#include "core/types.h"
#include "core/util.h"
#include "core/wind.h"
#include "scenes/scenes.h"

// ============================================================
//  可調參數（外殼）。各場景與風的參數在它們自己的檔案開頭。
// ============================================================

// ---- 全域 ----
constexpr int   TARGET_FPS = 15;                    // 目標畫面更新率
constexpr float MAX_DT = 0.1f;                      // 單幀時間上限（秒），避免視窗被卡住後雨滴瞬間飛出去
constexpr ULONGLONG SYSINFO_INTERVAL_MS = 1000;     // CPU / RAM 更新間隔

// ============================================================
//  輸出層
// ============================================================


// 直接用 WriteFile 輸出，繞過 CRT 的緩衝；單次上限 32KB，避免整幀重畫時單次寫入過大
static void writeAll(HANDLE h, const char* p, size_t n) {
    while (n > 0) {
        DWORD toWrite = static_cast<DWORD>(n > 32768 ? 32768 : n);
        DWORD written = 0;
        if (!WriteFile(h, p, toWrite, &written, nullptr) || written == 0) break;
        p += written;
        n -= written;
    }
}

static void writeStr(HANDLE h, const char* s) { writeAll(h, s, std::strlen(s)); }

// 主控台的啟動與還原：UTF-8、ANSI 跳脫序列、關閉快速編輯、1ms 計時器精度、隱藏游標
class ConsoleSession {
public:
    ConsoleSession() {
        SetConsoleOutputCP(CP_UTF8);
        hOut_ = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD outMode = 0;
        GetConsoleMode(hOut_, &outMode);
        SetConsoleMode(hOut_, outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);

        // 關閉「快速編輯模式」：否則滑鼠點一下會進入文字選取，輸出被擋住、動畫就暫停
        hIn_ = GetStdHandle(STD_INPUT_HANDLE);
        GetConsoleMode(hIn_, &origInMode_);
        SetConsoleMode(hIn_, (origInMode_ & ~ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);

        // 把系統計時器精度拉到 1ms：預設約 15.6ms，Sleep 會被湊整，影格間隔就會忽長忽短
        timeBeginPeriod(1);

        // 隱藏游標並清空螢幕
        writeStr(hOut_, "\x1B[?25l\x1B[2J");
    }

    // 結束時恢復游標、顏色與主控台輸入模式
    ~ConsoleSession() {
        writeStr(hOut_, "\x1B[0m\x1B[?25h\x1B[2J\x1B[H");
        SetConsoleMode(hIn_, origInMode_);
        timeEndPeriod(1);
    }

    ConsoleSession(const ConsoleSession&) = delete;
    ConsoleSession& operator=(const ConsoleSession&) = delete;

    HANDLE out() const { return hOut_; }

    // 目前可見視窗的大小（不是整個緩衝區）；查詢失敗時回傳 false，呼叫端沿用舊值
    bool querySize(int& w, int& h) const {
        CONSOLE_SCREEN_BUFFER_INFO csbi{};
        if (!GetConsoleScreenBufferInfo(hOut_, &csbi)) return false;
        w = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        h = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
        return true;
    }

private:
    HANDLE hOut_ = nullptr;
    HANDLE hIn_ = nullptr;
    DWORD  origInMode_ = 0;
};

// 格子網格 + 差異比對輸出。場景只負責把這一幀寫進 beginFrame() 給的陣列，
// 其餘（和上一幀比對、只送有變的格子、組跳脫序列）都在這裡。
class Renderer {
public:
    // 視窗大小改變：重新配置，並讓下一幀整幀重畫
    void resize(int w, int h) {
        w_ = w;
        h_ = h;
        const size_t cellCount = static_cast<size_t>(w) * h;
        cur_.assign(cellCount, Cell{});
        prev_.assign(cellCount, INVALID_CELL);
        // 預先配置足夠的記憶體空間（以整幀重畫的最壞情況估算），執行期間幾乎零記憶體重新分配
        frame_.reserve(cellCount * 16);
    }

    // 格子內容沒變、但「索引對應到的顏色或字」變了（切換場景、換主題）時呼叫：下一幀整幀重畫
    void invalidate() { std::fill(prev_.begin(), prev_.end(), INVALID_CELL); }

    // 開始新的一幀：回傳已清成空白的格子陣列（w×h，列優先）
    Cell* beginFrame() {
        std::fill(cur_.begin(), cur_.end(), Cell{});
        return cur_.data();
    }

    // 和上一幀比對，只輸出有變的格子
    void present(HANDLE hOut, const char* const* palette) {
        // 開始同步更新（支援的終端機會等整幀收齊才一次顯示，減少撕裂；不支援的會直接忽略）
        frame_ = "\x1B[?2026h";

        const char* curColor = nullptr; // 目前終端機正在使用的顏色（nullptr = 預設）
        int lastY = -1, lastX = -2;     // 上一個輸出的格子位置，用來判斷游標是否已經在正確位置
        bool anyChange = false;

        for (int y = 0; y < h_; ++y) {
            for (int x = 0; x < w_; ++x) {
                const size_t idx = static_cast<size_t>(y) * w_ + x;
                const Cell& cell = cur_[idx];
                if (cell == prev_[idx]) continue;

                anyChange = true;
                // 緊接在上一個輸出的格子後面時，游標自己會往右一格，不必再定位
                if (!(y == lastY && x == lastX + 1))
                    appendCursorPos(frame_, y + 1, x + 1);

                if (cell.glyph == 0) {
                    frame_ += ' '; // 空白看不出前景色，不需要設色
                } else {
                    const char* color = palette[cell.color];
                    if (color && color != curColor) {
                        curColor = color;
                        frame_ += curColor;
                    }
                    appendUtf8(frame_, cell.glyph);
                }
                lastY = y;
                lastX = x;
            }
        }

        if (curColor) frame_ += "\x1B[0m"; // 整幀結束才重置一次
        frame_ += "\x1B[?2026l";           // 結束同步更新

        // 這一幀就是螢幕上現在的樣子，下一幀拿它來比對（交換比複製快）
        prev_.swap(cur_);

        if (anyChange) writeAll(hOut, frame_.data(), frame_.size());
    }

private:
    int w_ = 0, h_ = 0;
    std::vector<Cell> cur_;   // 這一幀每格該顯示的內容
    std::vector<Cell> prev_;  // 上一幀實際顯示在螢幕上的內容
    std::string frame_;
};

// 固定節奏的影格計時：記錄「下一幀應該開始的時間」，而不是每幀固定 Sleep
class FrameClock {
public:
    explicit FrameClock(int fps) {
        QueryPerformanceFrequency(&freq_);
        frameTicks_ = freq_.QuadPart / fps;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        nextFrame_ = now.QuadPart + frameTicks_;
        prev_ = now.QuadPart;
    }

    // 距離上一次呼叫經過的時間（秒），並套用 MAX_DT 上限。
    // 雨滴依「實際經過的時間」前進，不論終端機顯示得快或慢，速度都一樣
    float consumeDt() {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = static_cast<float>(now.QuadPart - prev_) / static_cast<float>(freq_.QuadPart);
        prev_ = now.QuadPart;
        return dt > MAX_DT ? MAX_DT : dt;
    }

    // 睡到下一幀的預定時間；這一幀花多久就少睡多久，節奏才會穩
    void waitNextFrame() {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const LONGLONG remain = nextFrame_ - now.QuadPart;
        if (remain > 0) {
            Sleep(static_cast<DWORD>(remain * 1000 / freq_.QuadPart));
        } else {
            nextFrame_ = now.QuadPart; // 已經落後（例如視窗剛縮放），重新對齊，不連續補幀
        }
        nextFrame_ += frameTicks_;
    }

private:
    LARGE_INTEGER freq_{};
    LONGLONG frameTicks_ = 0;
    LONGLONG nextFrame_ = 0;
    LONGLONG prev_ = 0;
};


// ============================================================
//  面板層：中央資訊看板
// ============================================================

static ULONGLONG fileTimeToU64(const FILETIME& ft) {
    return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// CPU 使用率要看「兩次取樣之間」的差值，所以需要記住上一次的數值
struct CpuSampler {
    ULONGLONG prevIdle = 0;
    ULONGLONG prevTotal = 0;
    int usage = 0; // 0~100

    void update() {
        FILETIME idle, kernel, user;
        if (!GetSystemTimes(&idle, &kernel, &user)) return;
        ULONGLONG i = fileTimeToU64(idle);
        ULONGLONG total = fileTimeToU64(kernel) + fileTimeToU64(user); // kernel 已包含 idle
        if (prevTotal != 0) {
            ULONGLONG dTotal = total - prevTotal;
            ULONGLONG dIdle = i - prevIdle;
            if (dTotal > 0) usage = static_cast<int>((dTotal - dIdle) * 100 / dTotal);
        }
        prevIdle = i;
        prevTotal = total;
    }
};

static int getRamUsage() {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return 0;
    return static_cast<int>(ms.dwMemoryLoad); // 系統直接給 0~100
}

// 10 格進度條。空格子用 '.'，避免被上色邏輯誤判成邊框字元 '-'
static std::string makeBar(int pct) {
    pct = std::max(0, std::min(100, pct));
    int filled = pct / 10;
    return std::string(filled, '#') + std::string(10 - filled, '.');
}

// 中央看板。每幀的流程：refresh() 取得「保留區」→ 場景畫它自己的 → draw() 把看板疊上去。
// 看板顏色不在這裡決定：邊框用 PAL_PANEL_BORDER、文字用 PAL_PANEL_TEXT，由目前場景的調色盤給值。
class InfoPanel {
public:
    InfoPanel() {
        cpu_.update(); // 先建立基準值
        ramPct_ = getRamUsage();
        lastSample_ = GetTickCount64();
    }

    void toggle() { visible_ = !visible_; }

    // 每幀呼叫。回傳看板佔用的保留區（含四周各 1 格留白）；看板關閉時回傳空矩形。
    // CPU / RAM 即使看板關閉也照常每秒取樣（成本可忽略），這樣重新開啟時讀數是新的，
    // 而不是「關閉期間的平均值」。
    Rect refresh(int w, int h) {
        const ULONGLONG nowTick = GetTickCount64();
        if (nowTick - lastSample_ >= SYSINFO_INTERVAL_MS) {
            cpu_.update();
            ramPct_ = getRamUsage();
            lastSample_ = nowTick;
        }

        if (!visible_) {
            reserved_ = Rect{};
            return reserved_;
        }

        buildLines();
        boxH_ = static_cast<int>(lines_.size());
        boxW_ = static_cast<int>(lines_[0].size());
        startY_ = (h - boxH_) / 2;
        startX_ = (w - boxW_) / 2;
        reserved_ = Rect{startX_ - 1, startY_ - 1, startX_ + boxW_ + 1, startY_ + boxH_ + 1};
        return reserved_;
    }

    // 把看板寫進格子陣列：先把保留區清成空白（不論場景畫了什麼），再畫文字
    void draw(Cell* grid, int w, int h) const {
        if (!visible_) return;

        const int yBeg = std::max(0, reserved_.y0), yEnd = std::min(h, reserved_.y1);
        const int xBeg = std::max(0, reserved_.x0), xEnd = std::min(w, reserved_.x1);
        for (int y = yBeg; y < yEnd; ++y)
            for (int x = xBeg; x < xEnd; ++x)
                grid[static_cast<size_t>(y) * w + x] = Cell{};

        for (int r = 0; r < boxH_; ++r) {
            const int y = startY_ + r;
            if (y < 0 || y >= h) continue;
            for (int c = 0; c < boxW_; ++c) {
                const int x = startX_ + c;
                if (x < 0 || x >= w) continue;
                const char ch = lines_[r][c];
                if (ch == ' ') continue; // 保留區已經清成空白
                const bool isBorder = (ch == '+' || ch == '-' || ch == '|');
                grid[static_cast<size_t>(y) * w + x] =
                    Cell{static_cast<uint16_t>(static_cast<unsigned char>(ch)),
                         isBorder ? PAL_PANEL_BORDER : PAL_PANEL_TEXT};
            }
        }
    }

private:
    void buildLines() {
        // 取得目前系統時間
        std::time_t t = std::time(nullptr);
        std::tm nowTm{};
        localtime_s(&nowTm, &t); // 執行緒安全版本，不用處理回傳指標

        char dateTimeBuf[32];
        std::snprintf(dateTimeBuf, sizeof(dateTimeBuf), "|  %04d-%02d-%02d  %02d:%02d:%02d  |",
                      nowTm.tm_year + 1900, nowTm.tm_mon + 1, nowTm.tm_mday,
                      nowTm.tm_hour, nowTm.tm_min, nowTm.tm_sec);

        char cpuBuf[32], ramBuf[32];
        std::snprintf(cpuBuf, sizeof(cpuBuf), "|  CPU [%s] %3d%% |", makeBar(cpu_.usage).c_str(), cpu_.usage);
        std::snprintf(ramBuf, sizeof(ramBuf), "|  RAM [%s] %3d%% |", makeBar(ramPct_).c_str(), ramPct_);

        lines_.assign({
            "+------------------------+",
            "|   [ SYSTEM  ONLINE ]   |",
            dateTimeBuf,
            "|------------------------|",
            cpuBuf,
            ramBuf,
            "+------------------------+"
        });

        // 寬度是「每行的字元數」，不是行數。取最長那一行，並把較短的行補空白，
        // 避免之後 lines_[r][c] 越界。
        size_t maxW = 0;
        for (const auto& line : lines_)
            maxW = std::max(maxW, line.size());
        for (auto& line : lines_)
            if (line.size() < maxW) line.append(maxW - line.size(), ' ');
    }

    bool visible_ = true;     // 程式啟動時固定顯示
    CpuSampler cpu_;
    int ramPct_ = 0;
    ULONGLONG lastSample_ = 0;
    std::vector<std::string> lines_;
    int boxW_ = 0, boxH_ = 0, startX_ = 0, startY_ = 0;
    Rect reserved_;
};


// ============================================================
//  按鍵
// ============================================================

// 讀一個按鍵（呼叫前請先確認 _kbhit()）。
//  - 方向鍵等擴充鍵在 _getch 會分成兩次回傳：先 0 或 0xE0，再來才是實際鍵碼。
//    這裡一次讀完，方向鍵轉成 K_*，其他擴充鍵回傳 -1（呼叫端應忽略）；
//    否則第二個碼會被誤當成一般按鍵（例如 Delete 的 0x53 就是 'S'）。
//  - 字母一律轉成大寫，場景與外殼只需要判斷大寫。
static int readKey() {
    const int ch = _getch();
    if (ch == 0 || ch == 0xE0) {
        switch (_getch()) {
        case 0x48: return K_UP;
        case 0x50: return K_DOWN;
        case 0x4B: return K_LEFT;
        case 0x4D: return K_RIGHT;
        default:   return -1;
        }
    }
    return (ch >= 'a' && ch <= 'z') ? ch - 'a' + 'A' : ch;
}


// ============================================================
//  外殼：主迴圈
// ============================================================

int main() {
    ConsoleSession console;
    const HANDLE hOut = console.out();

    std::srand(static_cast<unsigned int>(std::time(nullptr)));

    Wind wind; // 風：Rain、Snow 共用，由外殼持有

    std::vector<std::unique_ptr<Scene>> scenes;
    scenes.push_back(makeMatrixScene());
    scenes.push_back(makeRainScene(wind));
    scenes.push_back(makeSnowScene(wind));
    size_t sceneIdx = 0;

    Renderer renderer;
    InfoPanel panel;
    FrameClock frameClock(TARGET_FPS);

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
        if (_kbhit()) {
            const int key = readKey();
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
            writeStr(hOut, "\x1B[2J");
            renderer.resize(width, height);
            scenes[sceneIdx]->resize(width, height);
        }

        // 3. 組出這一幀：場景先畫，看板再疊上去
        Scene& scene = *scenes[sceneIdx];
        const Rect reserved = panel.refresh(width, height);
        Cell* grid = renderer.beginFrame();
        scene.draw(grid, width, height, reserved);
        panel.draw(grid, width, height);

        // 4. 和上一幀比對並輸出
        renderer.present(hOut, scene.palette());

        // 5. 推進模擬，然後睡到下一幀
        const float dt = frameClock.consumeDt();
        wind.step(dt);
        scene.update(dt);
        frameClock.waitNextFrame();
    }

    return 0;
}
