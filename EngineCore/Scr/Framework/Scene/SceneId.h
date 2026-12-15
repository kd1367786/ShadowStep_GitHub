#pragma once
#include <cstdint>

// シーンの識別子。中身（シーン名の一覧）はエンジンではなくプロジェクト側が持つ。
//   Scr/ProjectConfig/ProjectSceneIds.inl : シーン名の一覧（HotReload の Scene 生成が追記する）
//   Scr/ProjectConfig/ProjectSettings.h   : 既定シーン（PROJECT_DEFAULT_SCENE_ID）
enum class SceneId : uint32_t
{
#if __has_include("Scr/ProjectConfig/ProjectSceneIds.inl")
#include "Scr/ProjectConfig/ProjectSceneIds.inl"
#endif
};

#if __has_include("Scr/ProjectConfig/ProjectSettings.h")
#include "Scr/ProjectConfig/ProjectSettings.h"
#endif

#ifdef PROJECT_DEFAULT_SCENE_ID
inline constexpr SceneId kDefaultSceneId = SceneId::PROJECT_DEFAULT_SCENE_ID;
#else
inline constexpr SceneId kDefaultSceneId = static_cast<SceneId>(0);
#endif
