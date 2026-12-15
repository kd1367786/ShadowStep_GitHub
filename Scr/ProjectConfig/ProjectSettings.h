#pragma once

// このプロジェクト（ゲーム）固有の設定。EngineCore はゲーム名やシーン名を持たず、ここを参照する。

// 起動時・HotReload の復帰先などに使う既定シーン（ProjectSceneIds.inl の名前）。
#define PROJECT_DEFAULT_SCENE_ID scn_Title

// アプリのウィンドウタイトル。
#define PROJECT_WINDOW_TITLE L"Shadow Step"

// 起動時に使う空(スカイ)の HDR 画像（プロジェクト相対パス）。
#define PROJECT_DEFAULT_SKY_HDR "Asset/Environment/qwantani_dusk_2_puresky_4k.hdr"

// HotReload で読み込むゲームプラグインの名前（DLL / vcxproj / VSプロジェクト名）。
#define PROJECT_PLUGIN_NAME "HotReloadSamplePlugin"

// HotReload のコード生成が、ゲーム固有のソースを置くフォルダ（プラグイン相対）。
#define PROJECT_PLUGIN_GAME_SOURCE_DIR "Scr/Game"
