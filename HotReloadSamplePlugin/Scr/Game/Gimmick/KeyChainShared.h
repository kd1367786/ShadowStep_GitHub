#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	struct TransformComponent;
	struct cmp_ChainLock;
	struct cmp_KeyItem;
}

// 鍵（cmp_KeyItem）・鎖（cmp_ChainLock）・解放ゾーン（cmp_ChainUnlockZone）が共通で使う処理。
//
// sys_KeyChain の中だけで持っていた関数を、解放ゾーンからも使えるようにここへ出した。
// ファイル名に cmp_ / sys_ を付けていないのは、HotReload の登録一覧の自動生成に
// 拾わせないため（Register_ 関数を持たない純粋な補助モジュール）。
namespace KeyChainShared
{
	struct PlayerRef
	{
		ECS::Entity entity{};
		DirectX::XMFLOAT3 position{};
	};

	DirectX::XMFLOAT3 WorldPositionOf(const ECS::TransformComponent& transform);
	float DistanceSq(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b);

	// シーンにいるプレイヤーの一覧。鍵も鎖もゾーンも同じものを見る。
	std::vector<PlayerRef> CollectPlayers(ECS::World& world);

	// 鎖の箱（ローカルAABBをワールドへ置いたもの）の中で、点に一番近い場所を返す。
	DirectX::XMFLOAT3 ClosestPointOnChainBox(const ECS::cmp_ChainLock& chain,
		const Math::Matrix& worldMatrix, const DirectX::XMFLOAT3& point);

	// 鎖の箱の中心（ワールド）。
	DirectX::XMFLOAT3 ChainBoxCenterWorld(const ECS::cmp_ChainLock& chain, const Math::Matrix& worldMatrix);

	// そのプレイヤーが持っている鍵の中から、一番ふさわしい鍵を選ぶ。無ければ nullptr。
	// Id が一致する鍵を万能鍵より先に使い、Id 無しの鎖には万能鍵を先に使う。
	// 同じ優先度なら列の先頭（先に拾った鍵）から使う。
	ECS::cmp_KeyItem* FindBestHeldKey(ECS::World& world, ECS::Entity holder, const std::string& requiredKeyId);

	// 同じ Entity の Emitter へ Cue を投げる。Cue 名が空、または Component が無ければ何もしない。
	void PlayCues(ECS::World& world, ECS::Entity entity,
		const std::string& effectCue, const std::string& soundCue);

	// その Entity の NodeGraph に、signalKey を受け取って次のノードへつながっているイベントノードがあるか。
	// グラフ自体やノードが無効なら false。
	bool HasConnectedNodeReceiver(ECS::World& world, ECS::Entity entity, std::string_view signalKey);

	// 音・エフェクトをノードエディター側で組めるようにするための窓口。
	// 同じ Entity の NodeGraph に signalKey の受信ノードがつながっていれば、音とエフェクトはノード側に任せて何もしない。
	// 受信ノードが無い時だけ、従来どおり PlayCues で Component に書いた Cue を鳴らす。
	// signalKey が空なら常に PlayCues する。
	void PlayCuesUnlessNodeHandles(ECS::World& world, ECS::Entity entity, std::string_view signalKey,
		const std::string& effectCue, const std::string& soundCue);

	// 今のシーンから名前で Entity を探す。空 / "self" / "this" なら self を返す。
	ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name);
}
