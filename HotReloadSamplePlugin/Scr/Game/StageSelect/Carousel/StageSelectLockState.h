#pragma once

// ロック演出の鎖リグ構築・進行度・火花パーティクル。

#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"

namespace StageSelectRuntime
{
	struct LockLink
	{
		ECS::Entity entity{};
		float localX = 0.0f;
	};


	struct LockChain
	{
		ECS::Entity parent{};
		std::vector<LockLink> links;
		float maxAbsX = 0.0f;
		// 飛び込んでくる端。親のローカルXのうち、画面の上を向いている側から入れる。
		float entrySign = 1.0f;
	};


	struct LockRig
	{
		ECS::Entity root{};
		ECS::Entity padlock{};
		std::vector<ECS::Entity> members;
		std::vector<LockChain> chains;
		bool valid = false;
	};


	LockRig BuildLockRig(ECS::World& world, const cmp_StageSelectCarousel& carousel);


	// Editor（Play前）は、シーンのスプライトをそのまま見せて配置を調整できるようにする。
	// Play中はシーンのスプライトを隠し、sys_StageSelectLockFx が同じ配置で描き直す。
	void ApplyLockUiProgress(ECS::World& world, const cmp_StageSelectCarousel& carousel, bool customDraw);


	// 選択中のステージが未開放なら1、開放済みなら0。
	float ResolveLockTarget(const cmp_StageSelectCarousel& carousel);


	// ---- 火花（着地の「ガチャン」で散る） ----
	struct LockSpark
	{
		float x = 0.0f, y = 0.0f;
		float vx = 0.0f, vy = 0.0f;
		float life = 0.0f, maxLife = 1.0f;
		float size = 10.0f;
		float spin = 0.0f;
	};


	struct LockFxShared
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		std::vector<LockSpark> sparks;
		uint32_t seed = 0x9E3779B9u;
	};


	// 別のシーン・別のWorldの火花を描かないように、持ち主が変わったら捨てる。
	LockFxShared& LockSharedFor(ECS::World& world);


	void SpawnLockSparks(LockFxShared& s, float x, float y, int count, float speed, float size);


	bool EntityCanvasPosition(ECS::World& world, ECS::Entity entity, float& outX, float& outY);


	// 施錠の進捗を目標へ寄せる。施錠はlockInSeconds、解除はlockOutSecondsで進む。
	// 途中で選択が変わってもその場から引き返すので、演出が飛ばない。
	void UpdateLockProgress(cmp_StageSelectCarousel& carousel, float dt);


	// 着地の閃光・揺れ・火花と、時間で減っていく値の更新（Play中だけ）。
	void UpdateLockFx(ECS::World& world, cmp_StageSelectCarousel& carousel, float dt, float previousProgress);

}
