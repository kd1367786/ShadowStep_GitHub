#pragma once

// プロジェクト（ゲーム）固有の設定を、エンジンが参照するための窓口。
// 実際の値はアプリ側（Project1）の Scr/ProjectConfig/ProjectSettings.h が定義する。
// ファイルが無い / 定義が無い場合はエンジン既定値（ゲームに依存しない値）になる。

#if __has_include("Scr/ProjectConfig/ProjectSettings.h")
#include "Scr/ProjectConfig/ProjectSettings.h"
#endif

// 起動時に使う空(スカイ)の HDR 画像。空文字なら Asset/Environment 内の .hdr から自動で選ぶ。
#ifndef PROJECT_DEFAULT_SKY_HDR
#define PROJECT_DEFAULT_SKY_HDR ""
#endif

// HotReload で読み込むゲームプラグインの名前（DLL / vcxproj / VSプロジェクト名）。
#ifndef PROJECT_PLUGIN_NAME
#define PROJECT_PLUGIN_NAME "GamePlugin"
#endif
#define PROJECT_SETTINGS_WIDEN_IMPL(x) L##x
#define PROJECT_SETTINGS_WIDEN(x) PROJECT_SETTINGS_WIDEN_IMPL(x)
#define PROJECT_PLUGIN_NAME_W PROJECT_SETTINGS_WIDEN(PROJECT_PLUGIN_NAME)

// HotReload のコード生成が、ゲーム固有の obj_/cmp_/sys_/scn_ を置くフォルダ（プラグイン相対）。
#ifndef PROJECT_PLUGIN_GAME_SOURCE_DIR
#define PROJECT_PLUGIN_GAME_SOURCE_DIR "Scr"
#endif
