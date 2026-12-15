#pragma once

#include "Pch.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <CubismFramework.hpp>
#include <Model/CubismUserModel.hpp>
#include <Motion/IParameterProvider.hpp>

class Texture;

namespace Live2D { namespace Cubism { namespace Framework {
	class ICubismModelSetting;
	class ACubismMotion;
}}}

namespace HRLive2D
{
	// *.model3.json から読む Live2D モデル。
	//
	// 注意: CubismUserModel はコンストラクタで Framework のメモリ確保を使う。
	//       HRLive2D::EnsureFramework() が成功してから作ること（メンバーとして直接持つと、起動前に作られて落ちる）。
	//
	// 公式サンプル（LAppModel）と同じ手順で、モーション → 表情・まばたき・呼吸・視線・口パク・物理・
	// パーツの切り替え（UpdateScheduler）→ モデル更新、の順に進める。描画は HRLive2D::Renderer。
	class Model final : public Csm::CubismUserModel
	{
	public:
		enum Priority { PriorityNone = 0, PriorityIdle = 1, PriorityNormal = 2, PriorityForce = 3 };

		Model();
		~Model() override;

		bool Load(const std::string& model3JsonPathUtf8, std::string& outError);
		bool IsLoaded() const { return m_loaded; }

		void Update(float dt);

		// モーション（model3.json のグループ名と番号）。番号が負なら、そのグループからでたらめに選ぶ。
		bool StartMotion(const char* group, int index, int priority);
		bool IsMotionFinished();
		// 何も再生していない時に流す待機モーションのグループ（既定 "Idle"）。
		void SetIdleGroup(const std::string& group) { m_idleGroup = group; }
		// 表情（model3.json の名前）。同じ表情を続けて頼んでも始め直さない。
		void SetExpression(const std::string& name);
		const std::string& Expression() const { return m_expression; }
		// 視線（-1..1。+X 右、+Y 上）。
		void SetLook(float x, float y) { SetDragging(x, y); }
		// 口の開き 0..1（口パク）。
		void SetMouth(float value) { m_mouth.value = value; }

		Csm::CubismModel* CoreModel() const { return _model; }
		Csm::CubismModelMatrix* ModelMatrix() const { return _modelMatrix; }
		const std::shared_ptr<Texture>& TextureAt(int index) const;
		int TextureCount() const { return static_cast<int>(m_textures.size()); }

	private:
		// 口パクの値を Framework（CubismLipSyncUpdater）へ渡す。
		struct MouthProvider final : public Csm::IParameterProvider
		{
			float value = 0.0f;
			Csm::csmBool Update() override { return true; }
			Csm::csmBool Update(Csm::csmFloat32) override { return true; }
			Csm::csmFloat32 GetParameter() override { return value; }
		};

		bool ReadJsonFile(const std::string& relative, std::vector<uint8_t>& out) const;

		bool m_loaded = false;
		std::string m_dir;  // model3.json のフォルダ（末尾に / 付き）
		Csm::ICubismModelSetting* m_setting = nullptr;
		std::map<std::string, Csm::ACubismMotion*> m_motions;      // "グループ_番号"
		std::map<std::string, Csm::ACubismMotion*> m_expressions;
		std::vector<std::shared_ptr<Texture>> m_textures;
		Csm::csmVector<Csm::CubismIdHandle> m_eyeBlinkIds;
		Csm::csmVector<Csm::CubismIdHandle> m_lipSyncIds;
		MouthProvider m_mouth;
		Csm::csmBool m_motionUpdated = false;
		std::string m_idleGroup = "Idle";
		std::string m_expression;
		uint32_t m_seed = 0x6C8E9CF5u;
	};
}
