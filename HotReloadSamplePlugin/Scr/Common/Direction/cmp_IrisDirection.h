#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// 画面を円形に開閉するアイリス演出用コンポーネント。
	// IrisIn  : 黒い画面から円形に開いてゲーム画面を見せる。
	// IrisOut : ゲーム画面から円形に閉じて黒くする。
	struct cmp_IrisDirection : public IComponent
	{
		enum class Direction : int
		{
			IrisIn = 0,
			IrisOut = 1,
		};

		bool enabled = true;

		// true の時だけ描画する。IrisIn完了時は hideWhenFullyOpen により自動で false になる。
		bool visible = false;

		// 0.0 = 完全に閉じて黒、1.0 = 完全に開いて通常表示。
		float progress = 1.0f;

		int direction = static_cast<int>(Direction::IrisIn);
		bool playing = false;
		float duration = 0.55f;
		float timer = 0.0f;

		bool playOnSceneStart = false;
		int playOnSceneStartDirection = static_cast<int>(Direction::IrisIn);
		bool runtimeSceneStartPlayed = false;

		// true: IrisInで開き切ったら描画を止める。通常ゲーム中に無駄なOverlayを残さないため既定ON。
		bool hideWhenFullyOpen = true;

		// true: IrisOut完了後、黒画面を保持する。リトライ/シーン遷移前の暗転に使うため既定ON。
		bool keepBlackAfterIrisOut = true;

		// 画面内の中心。0.5,0.5 が中央。プレイヤー位置に寄せたい場合はノード/コードから変更する。
		DirectX::XMFLOAT2 center01{ 0.5f, 0.5f };

		// 端のぼかし。画面短辺に対する割合。
		float softness01 = 0.055f;

		// 1.0より大きくすると、完全に開いた時に画面隅まで確実に抜ける。
		float radiusScale = 1.08f;

		// 円の分割数。大きいほど丸いが、ImGui描画頂点が増える。
		int segments = 96;

		DirectX::XMFLOAT4 color{ 0.0f, 0.0f, 0.0f, 1.0f };

		std::string runtimeStatus = "Iris Direction待機中";

		void RequestPlay(Direction dir, float durationOverride = -1.0f, bool snapStart = true)
		{
			direction = static_cast<int>(dir);
			duration = (durationOverride > 0.0f) ? durationOverride : std::max(0.0f, duration);
			timer = 0.0f;
			playing = true;
			visible = true;

			if (snapStart)
			{
				progress = (dir == Direction::IrisIn) ? 0.0f : 1.0f;
			}

			runtimeStatus = (dir == Direction::IrisIn) ? "Iris In再生中" : "Iris Out再生中";
		}

		void RequestIrisIn(float durationOverride = -1.0f, bool snapStart = true)
		{
			RequestPlay(Direction::IrisIn, durationOverride, snapStart);
		}

		void RequestIrisOut(float durationOverride = -1.0f, bool snapStart = true)
		{
			RequestPlay(Direction::IrisOut, durationOverride, snapStart);
		}

		void Stop(bool keepCurrentVisible = true)
		{
			playing = false;
			visible = keepCurrentVisible;
			runtimeStatus = keepCurrentVisible ? "Iris停止 / 現在状態を保持" : "Iris停止 / 非表示";
		}

		void SetOpened()
		{
			playing = false;
			progress = 1.0f;
			visible = !hideWhenFullyOpen;
			runtimeStatus = "Iris Opened";
		}

		void SetClosed()
		{
			playing = false;
			progress = 0.0f;
			visible = true;
			runtimeStatus = "Iris Closed";
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		static void LoadVec2(const Json& json, const char* key, DirectX::XMFLOAT2& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 2)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
			}
		}

		static void LoadVec4(const Json& json, const char* key, DirectX::XMFLOAT4& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 4)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
				out.z = json[key][2].get<float>();
				out.w = json[key][3].get<float>();
			}
		}
	};
}

