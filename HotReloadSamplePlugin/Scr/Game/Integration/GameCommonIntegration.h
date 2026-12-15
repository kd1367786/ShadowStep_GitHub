#pragma once

// Game(ゲーム固有) → Common(汎用) の接続点。
//
// 依存の向きは常に Game → Common。Common は Game を include せず、
// ここで Game 側の型・判断を Common の拡張フック（*Hooks / CameraExtension）へ登録する。
// プラグインの OnLoad で Install、OnUnload で Uninstall を呼ぶ。

#include <cstdint>

#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace GameCommonIntegration
{
	// nodeRegistry: ゲーム固有ノードの登録先。ownerId: 登録解除に使う識別子（プラグインのownerId）。
	void Install(Debug::NodeGraph::NodeGraphFunctionRegistry& nodeRegistry, uint64_t ownerId);

	// Install で登録したフックをすべて外す（NodeGraphのノードはホストが ownerId で解除する）。
	void Uninstall(uint64_t ownerId);

	namespace Detail
	{
		void InstallCamera(uint64_t ownerId);
		void InstallStage(Debug::NodeGraph::NodeGraphFunctionRegistry& nodeRegistry, uint64_t ownerId);
		void InstallPresentation(uint64_t ownerId);
	}
}
