#pragma once

// シーン遷移のアイリス（円形ワイプ）描画。

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_set>
#include <filesystem>
#include "Framework/Scene/SceneManager.h"
#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Asset/AssetMeta.h"

namespace SceneLoading
{
	bool IsIrisOutInFlowPath(const std::string& pathText);


	void DrawSceneTransitionIris(float openProgress);

}
