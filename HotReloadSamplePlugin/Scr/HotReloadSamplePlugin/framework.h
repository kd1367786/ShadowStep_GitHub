#pragma once

// HotReload プラグイン側の共通ヘッダー。
// 生成されたプラグイン側ソースでも、アプリ側と同じエンジン共通PCHを使う。
// これにより ModelData / ShaderManager / AssetsDX12 / ImGui / XMMATRIX などをそのまま使える。
// 通常のGameObjectソースと同じ書き方に揃えるため。
//
// 現在のframework-DLL構成では、実際のエンジン実装は
// EngineCore.dll にあり、このプラグインは EngineCore.lib をimport libとしてリンクする。
// そのため、プラグイン生成ソースから同じ共通エンジンヘッダーを見るのは意図した構成。
// Project1側ソースと同じヘッダー構成に合わせる。

// Runtime 側のプラグインなので、エンジン共通PCHからエディタ (Editor/ImGuiManager.h) を取り込まない。
// エディタ機能を使う箇所は明示的に include する（Runtime → Editor の依存を見える化するため）。
#ifndef ENGINECORE_PCH_EXCLUDE_EDITOR
#define ENGINECORE_PCH_EXCLUDE_EDITOR
#endif
#include "EngineCore/Pch.h"
#include "Framework/HotReload/HotReloadPluginGameObject.h"
