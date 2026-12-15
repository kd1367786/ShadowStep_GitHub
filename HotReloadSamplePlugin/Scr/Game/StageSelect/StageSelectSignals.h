#pragma once

// ノードグラフ用プログラムイベント。ハンドルはヘッダで定義し、自動登録は StageSelectSignals.cpp で一度だけ行う。

#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

namespace StageSelectSignals
{
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelectionChanged{ "StageSelectCarousel.SelectionChanged", "選択ステージが変わった", "Stage Select Carousel", "左右キーで選択中のドームが変わった瞬間に発火します。SEやカメラ演出を接続できます。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselLocked{ "StageSelectCarousel.Locked", "ロック中のステージを決定しようとした", "Stage Select Carousel", "未開放のステージでEnterを押した時に発火します。錠前の揺れや不可音を接続できます。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected1{ "StageSelectCarousel.Selected1", "1番のステージを決定", "Stage Select Carousel", "1番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected2{ "StageSelectCarousel.Selected2", "2番のステージを決定", "Stage Select Carousel", "2番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected3{ "StageSelectCarousel.Selected3", "3番のステージを決定", "Stage Select Carousel", "3番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected4{ "StageSelectCarousel.Selected4", "4番のステージを決定", "Stage Select Carousel", "4番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected5{ "StageSelectCarousel.Selected5", "5番のステージを決定", "Stage Select Carousel", "5番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected6{ "StageSelectCarousel.Selected6", "6番のステージを決定", "Stage Select Carousel", "6番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected7{ "StageSelectCarousel.Selected7", "7番のステージを決定", "Stage Select Carousel", "7番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle StageSelectCarouselSelected8{ "StageSelectCarousel.Selected8", "8番のステージを決定", "Stage Select Carousel", "8番目のステージをEnterで決定した時に発火します。移動先はノード側で接続してください。", "cmp_StageSelectCarousel", __FILE__, __LINE__ };
}
