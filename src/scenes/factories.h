// 各場景的工廠函式，只給 scenes/ 內部使用；外部請用 scenes.h 的 makeAllScenes()。
// 新增場景：寫一個 xxx_scene.cpp 定義它的工廠函式、在這裡加一行宣告、
// 再到 scenes.cpp 的 makeAllScenes() 加一行。主程式完全不用改。
#pragma once

#include <memory>

#include "core/scene.h"
#include "core/wind.h"

std::unique_ptr<Scene> makeMatrixScene();
std::unique_ptr<Scene> makeRainScene(Wind& wind);   // 風向由外殼持有，與 Snow 共用
std::unique_ptr<Scene> makeSnowScene(Wind& wind);
