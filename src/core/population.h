// 粒子數量的平滑過渡（Rain、Snow 共用）。
//
// 切換密度時不直接增減粒子，而是讓數量在一段時間內平滑地趨近新的目標：
//   - 要增加：新粒子從「完全透明」開始淡入（先復活還在淡出的，不夠再生成新的）；
//   - 要減少：隨機挑粒子開始淡出，淡到看不見才真正移除；
//   - 每幀增減的數量依指數曲線遞減（一開始快、接近目標時慢），所以變化是漸進、細緻的，沒有突然的跳變。
// 數量穩定（已經等於目標）時，這裡完全不做事，也不消耗任何隨機數。
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <vector>

// 每一層各自一份：還沒湊滿一個整數的增減量，累積到下一幀
struct PopulationState {
    float pendingAdd = 0.0f;
    float pendingRemove = 0.0f;
};

// P 需要有兩個欄位：float fade（0 ~ 1，1 = 完全可見）與 bool dying（正在淡出）。
// spawn(P&) 負責把新粒子的位置等欄位填好；fade 與 dying 由這裡設定。
// transitionSeconds：數量過渡的時間（約完成 95%）；fadeSeconds：單一粒子從無到有（或相反）的時間。
template <typename P, typename SpawnFn>
void stepPopulation(std::vector<P>& v, std::size_t target, float dt, float transitionSeconds,
                    float fadeSeconds, PopulationState& st, SpawnFn spawn) {
    // 1. 推進淡入淡出；淡出到底的才真正移除
    const float fadeStep = fadeSeconds > 0.0f ? dt / fadeSeconds : 1.0f;
    for (P& p : v) {
        if (p.dying)             p.fade -= fadeStep;
        else if (p.fade < 1.0f)  p.fade = std::min(1.0f, p.fade + fadeStep);
    }
    v.erase(std::remove_if(v.begin(), v.end(), [](const P& p) { return p.dying && p.fade <= 0.0f; }), v.end());

    // 2. 和目標的差距（只算沒在淡出的）
    std::size_t alive = 0;
    for (const P& p : v) if (!p.dying) ++alive;

    // 指數趨近：每幀走完剩餘差距的 k 倍，transitionSeconds 後約完成 95%
    const float k = transitionSeconds > 0.0f ? 1.0f - std::exp(-3.0f * dt / transitionSeconds) : 1.0f;

    if (alive < target) {
        st.pendingRemove = 0.0f;
        st.pendingAdd += static_cast<float>(target - alive) * k;
        std::size_t n = static_cast<std::size_t>(st.pendingAdd);
        st.pendingAdd -= static_cast<float>(n);
        n = std::min(n, target - alive);
        for (P& p : v) {                       // 先讓還在淡出的復活（連按密度鍵時比較自然）
            if (n == 0) break;
            if (p.dying) { p.dying = false; --n; }
        }
        while (n-- > 0) {
            P p;
            spawn(p);
            p.fade = 0.0f;
            p.dying = false;
            v.push_back(p);
        }
    } else if (alive > target) {
        st.pendingAdd = 0.0f;
        st.pendingRemove += static_cast<float>(alive - target) * k;
        std::size_t n = static_cast<std::size_t>(st.pendingRemove);
        st.pendingRemove -= static_cast<float>(n);
        n = std::min(n, alive - target);
        while (n-- > 0) {                      // 隨機挑一個還沒在淡出的（alive > target >= 0，所以一定找得到）
            std::size_t idx = static_cast<std::size_t>(std::rand()) % v.size();
            while (v[idx].dying) idx = (idx + 1) % v.size();
            v[idx].dying = true;
        }
    } else {
        st.pendingAdd = 0.0f;
        st.pendingRemove = 0.0f;
    }
}

// 淡入淡出的亮度檔位：fade (0 ~ 1) → 0 .. steps-1；fade <= 0（完全看不見）時回傳 -1，不用畫。
inline int fadeLevel(float fade, int steps) {
    if (fade <= 0.0f) return -1;
    const int level = static_cast<int>(std::ceil(fade * static_cast<float>(steps))) - 1;
    return std::max(0, std::min(steps - 1, level));
}
