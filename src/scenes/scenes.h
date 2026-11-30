// 場景工廠：外殼只透過這幾個函式取得場景，看不到各場景的內部。
// 每個場景的類別、可調參數、字元集都關在自己的 .cpp 裡。
#pragma once

#include <memory>

#include "../core/scene.h"
#include "../core/wind.h"

std::unique_ptr<Scene> makeMatrixScene();
std::unique_ptr<Scene> makeRainScene(Wind& wind);   // 風向、風速由外殼持有，與 Snow 共用
std::unique_ptr<Scene> makeSnowScene(Wind& wind);
