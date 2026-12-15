#pragma once

// ドーム投影・UI配置・クリスタル表示など画面レイアウト。

#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"

namespace StageSelectRuntime
{
	int WrapIndex(long long value, int count);


	void EmitSelected(ECS::World& world, ECS::Entity entity, int index);


	// 構図をドームEntityへ書き込む。
	// 見えない位置のドームはScale 0にする。位置まで飛ばすとカメラの外へ出た時に
	// カリング結果が毎フレーム変わるため、位置は列の延長線上に置いたままにする。
	void ApplyLayout(ECS::World& world, ECS::Entity self, cmp_StageSelectCarousel& carousel, bool customLockDraw);


	// 画面上の点(NDC)の下にあるドームの添字。無ければ -1。重なりは選択に近い方を返す。
	int PickDomeAtNdc(const cmp_StageSelectCarousel& carousel, const Math::Vector3& origin, const ImVec2& pointerNdc);

	// 列を1つ送った時に、ドームが画面上で横へ動く量(NDC)。次のステージが右なら正。
	// ドラッグでつかんだドームがカーソルについて来るように、移動量をこれで割って列の位置にする。
	float DomeStepNdcX(const cmp_StageSelectCarousel& carousel, const Math::Vector3& origin);


	void DrawHint(const cmp_StageSelectCarousel& carousel);


	struct CrystalFit
	{
		DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
		float radius = 0.0f;
		// ステージ画像を貼っているパーツの上書きパス。中に映す絵として使う。
		std::string imagePath;
		// メッシュの水晶パーツ（m_partOverrides の添字）。見えなくするのに使う。
		int crystalPart = -1;
		// 台座の上面（ワールド）。接地の影と集光を落とす面。
		DirectX::XMFLOAT3 baseCenter{ 0.0f, 0.0f, 0.0f };
		float baseRadius = 0.0f;
		bool hasBase = false;
	};



	// ドームEntityから、水晶パーツのワールド中心・半径と、中に映す画像を取り出す。
	bool ResolveCrystalFit(ECS::World& world, ECS::Entity dome, const cmp_StageSelectCarousel& carousel, CrystalFit& out);



	void SyncCrystalMeshVisibility(ECS::World& world, const cmp_StageSelectCarousel& carousel);



	CrystalCanvasAnchor ResolveSelectedCrystalAnchor(ECS::World& world, const cmp_StageSelectCarousel& carousel);

}
