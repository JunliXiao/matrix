// 場景與輸出層共用的小工具：UTF-8 / 游標序列的字串組裝、隨機數、色碼。
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

// 把一個 BMP 碼點編成 UTF-8 附加到字串尾端
inline void appendUtf8(std::string& s, uint16_t cp) {
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

inline void appendInt(std::string& s, int v) {
    char buf[12];
    int n = 0;
    if (v <= 0) buf[n++] = '0';
    while (v > 0) { buf[n++] = static_cast<char>('0' + v % 10); v /= 10; }
    while (n > 0) s += buf[--n];
}

// 游標移到第 row 列、第 col 欄（都從 1 開始）
inline void appendCursorPos(std::string& s, int row, int col) {
    s += "\x1B[";
    appendInt(s, row);
    s += ';';
    appendInt(s, col);
    s += 'H';
}

// 0 ~ 1 之間的隨機浮點數
inline float frand() { return static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX); }

// 完整自帶屬性的前景色（xterm 256 色）：先 0 重置，再設色（bold = true 時加粗）。
// 以 0 開頭代表不依賴前一格留下的粗體狀態，差異比對輸出時不受格子順序影響。
inline std::string sgr256(int color256, bool bold) {
    std::string s = bold ? "\x1B[0;1;38;5;" : "\x1B[0;38;5;";
    appendInt(s, color256);
    s += 'm';
    return s;
}
