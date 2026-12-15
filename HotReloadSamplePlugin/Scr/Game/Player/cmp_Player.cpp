#include "Pch.h"
#include "cmp_Player.h"
#include <imgui_stdlib.h>
#include "Scr/Common/Ui/ImGuiScopedTab.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_Player::EditorSection_Move()
{
	ImGui::SliderFloat("移動速度###Move Speed", &m_moveSpeed, 0.1f, 20.f);
	ImGui::SliderFloat("ジャンプ力###Jump Power", &m_jumpPower, 0.1f, 50.f);
	ImGui::SeparatorText("ジャンプ感");
	ImGui::Text("放物線ジャンプ: 有効");
	ImGui::TextDisabled("ジャンプ力は初期の上昇速度です。上昇中も下降中も重力を継続して適用します。");
	ImGui::TextDisabled("頂点での滞空・落下速度の補間・ジャンプ専用の速度制限は使用しません。");

	ImGui::SeparatorText("キャラクターコントローラー");
	ImGui::Checkbox("キャラクターコントローラーを有効化###Enable Character Controller", &m_characterControllerEnabled);
	ImGui::Checkbox("入力移動有効###Input Move Enabled", &m_inputMoveEnabled);
	ImGui::Checkbox("カメラ基準の移動###Camera Relative Move", &m_cameraRelativeMove);
	ImGui::Checkbox("移動方向へ回転###Rotate To Move Direction", &m_rotateToMoveDirection);
	ImGui::Checkbox("移動方向へ滑らかに回転###Smooth Rotate To Move Direction", &m_smoothRotateToMoveDirection);
	ImGui::SliderFloat("回転速度###Rotate Speed", &m_rotateToMoveDirectionSpeedDeg, 0.0f, 1440.0f, "%.1f deg/s");
	ImGui::SliderFloat("回転スナップ角度###Rotate Snap Angle", &m_rotateToMoveDirectionSnapAngleDeg, 0.0f, 10.0f, "%.2f deg");
	ImGui::SliderFloat("モデル前方のヨー角オフセット###Model Forward Yaw Offset", &m_modelForwardYawOffsetDeg, -180.0f, 180.0f, "%.1f deg");
	ImGui::TextDisabled("カメラ相対移動ON: W/S/A/DをPlayerCameraの向き基準で動かします。");
	ImGui::Checkbox("Transformの位置を足元にする###Transform Is Foot Position", &m_useFootPositionAsOrigin);
	ImGui::Text("接地: %s / 壁: %s", m_grounded ? "true" : "false", m_hitWall ? "true" : "false");
	ImGui::Text("垂直速度: %.3f", m_verticalVelocity);
	ImGui::Text("滞空時間: %.3f / 下降時間: %.3f / ジャンプ中: %s",
		m_jumpAirTimeSeconds, m_jumpDescendingTimeSeconds, m_jumpGravityProfileActive ? "ON" : "OFF");

	ImGui::SeparatorText("操作状態 / NodeGraph");
	ImGui::Checkbox("操作状態のシグナルを発行###Emit Action State Signals", &m_actionStateNodeSignalEnabled);
	ImGui::Text("現在の状態: %s", PlayerActionStateToString(m_actionState));
	ImGui::Text("直前の状態: %s", PlayerActionStateToString(m_lastActionState));
	ImGui::Text("このフレームで状態変更: %s", m_actionStateChanged ? "true" : "false");
	ImGui::TextDisabled("NodeGraphのProgramSignal: Player.状態.Wait.Enter / Walk.Enter / Jump.Enter");
}

void ECS::cmp_Player::EditorSection_Collision()
{
	ImGui::SeparatorText("ゴール");
	ImGui::Text("ゴール到達: %s", m_goal ? "true" : "false");
	if (ImGui::Button("ゴール状態をリセット###Reset m_Goal"))
	{
		m_goal = false;
	}
	ImGui::TextDisabled("Goalに触れると sys_Goal が true にします。");

	ImGui::Text("床判定距離: %.3f", m_lastGroundHitDistance);
	ImGui::Text("床の法線: %.2f / %.2f / %.2f", m_groundNormal.x, m_groundNormal.y, m_groundNormal.z);
	ImGui::Text("壁の法線: %.2f / %.2f / %.2f", m_wallNormal.x, m_wallNormal.y, m_wallNormal.z);
	ImGui::SliderFloat("カプセル半径###Capsule Radius", &m_capsuleRadius, 0.05f, 2.0f, "%.3f");
	ImGui::SliderFloat("カプセル円柱高さ###Capsule Cylinder Height", &m_capsuleHeight, 0.05f, 4.0f, "%.3f");
	ImGui::SliderFloat("カプセル Skin 幅###Capsule Skin Width", &m_capsuleSkinWidth, 0.0f, 0.20f, "%.3f");

	ImGui::SeparatorText("ノード衝突 Registration");
	ImGui::Checkbox("Register プレイヤー コライダー 用 CollisionNode###Register Player Collider For CollisionNode", &m_registerNodeCollider);
	ImGui::TextDisabled("ONにするとCollision CueがこのPlayerを検出できます。追加のcmp_Colliderは不要です。");
	ImGui::InputScalar("ノード衝突 TypeMask###Node Collision TypeMask", ImGuiDataType_U32, &m_nodeCollisionTypeMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
	if (ImGui::Button("種類: プレイヤー##PlayerNodeCollision")) m_nodeCollisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
	ImGui::SameLine();
	if (ImGui::Button("種類: Event##PlayerNodeCollision")) m_nodeCollisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Event);
	ImGui::SameLine();
	if (ImGui::Button("種類: プレイヤー|センサー##PlayerNodeCollision")) m_nodeCollisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player) | static_cast<uint32_t>(Physics::CollisionType::Sensor);
	if (ImGui::TreeNode("Node Collision Type選択"))
	{
		auto drawNodeCollisionType = [&](const char* label, Physics::CollisionType bit)
			{
				const uint32_t b = static_cast<uint32_t>(bit);
				bool on = (m_nodeCollisionTypeMask & b) != 0u;
				if (ImGui::Checkbox(label, &on))
				{
					m_nodeCollisionTypeMask = on ? (m_nodeCollisionTypeMask | b) : (m_nodeCollisionTypeMask & ~b);
				}
			};
		drawNodeCollisionType("Default", Physics::CollisionType::Default);
		drawNodeCollisionType("Event", Physics::CollisionType::Event);
		drawNodeCollisionType("Player", Physics::CollisionType::Player);
		drawNodeCollisionType("Enemy", Physics::CollisionType::Enemy);
		drawNodeCollisionType("NPC", Physics::CollisionType::NPC);
		drawNodeCollisionType("Item", Physics::CollisionType::Item);
		drawNodeCollisionType("Sensor", Physics::CollisionType::Sensor);
		ImGui::TextDisabled("StagePoint側のヒット対象Typeと、ここで有効にしたTypeが一致すると検出されます。");
		ImGui::TreePop();
	}

	ImGui::SliderFloat("ステップ高さ###Step Height", &m_stepHeight, 0.0f, 1.0f, "%.3f");
	ImGui::SliderFloat("地面スナップ距離###Ground Snap Distance", &m_groundSnapDistance, 0.0f, 1.5f, "%.3f");
	ImGui::TextDisabled("大きすぎると崖・着地で吸い付きます。通常は0.10～0.20程度です。");
	ImGui::SliderFloat("地面レイ上オフセット###Ground Ray Up Offset", &m_groundRayUpOffset, 0.0f, 1.0f, "%.3f");
	ImGui::Checkbox("Wait 用地面コライダー 実行時###Wait For Ground Collider Runtime", &m_waitForGroundColliderRuntime);
	ImGui::SliderFloat("初期地面探索###Initial Ground Search", &m_initialGroundSearchDistance, 0.0f, 20.0f, "%.2f");
	ImGui::SliderFloat("地面実行時確認間隔###Ground Runtime Check Interval", &m_groundRuntimeCheckIntervalSeconds, 0.02f, 1.0f, "%.2f sec");
	ImGui::Text("床Collider準備: %s / 初期化: %s",
		m_groundRuntimeEverReady ? "READY" : (m_groundRuntimeReadyCached ? "READY" : "WAIT"),
		m_groundInitialized ? "true" : "false");
	ImGui::TextDisabled("Sceneロード直後は床Collider完成まで重力を停止し、最初だけ広めに足元を探索します。");
	ImGui::Checkbox("接地位置の安定化###Stabilize Ground Snap", &m_stabilizeGroundSnap);
	ImGui::SliderFloat("接地安定の許容誤差###Ground Stable Epsilon", &m_groundSnapStableEpsilon, 0.0f, 0.05f, "%.4f");
	ImGui::Text("床の安定判定: %s / %.4f", m_stableGroundYValid ? "true" : "false", m_stableGroundY);
	ImGui::Text("フレーム内Y座標: %.4f -> %.4f / 許容最小値 %.4f",
		m_debugControllerFrameStartY, m_debugControllerFrameEndY, m_debugAuthorizedMinY);
	ImGui::Text("放物線dt %.4f / 加速度 %.3f / フレーム移動量 %.4f",
		m_debugVerticalSimulationDt, m_debugVerticalAcceleration, m_debugVerticalMoveY);
	ImGui::Text("落下保護: %s / 着地モード: %d",
		m_debugAirborneVerticalGuardTriggered ? "CLAMPED" : "OK", m_debugLastLandingMode);
	ImGui::Text("埋まりから外へ出した回数: %d", m_debugEmbeddedRecoveryCount);
	ImGui::TextDisabled("Ballistic dtは実フレーム経過時間をGameplay時間倍率へ変換した値。下降中はVelocityとframe dYが重力で連続的に増えます。");
	ImGui::TextDisabled("着地モード1=落下制限、2=接地安定化。通常は落下保護がOKになります。");
	ImGui::SliderFloat("最大 Slope 角度###Max Slope Angle", &m_maxSlopeAngleDeg, 0.0f, 89.0f, "%.1f deg");
	ImGui::SliderFloat("重力###Gravity", &m_gravity, -80.0f, 0.0f, "%.2f");
	ImGui::SliderFloat("緊急落下時の速度上限###Emergency Fall Speed Limit", &m_terminalFallSpeed, -120.0f, -40.0f, "%.2f");
	ImGui::SliderFloat("空中操作###Air Control", &m_airControl, 0.0f, 1.0f, "%.2f");

	ImGui::SeparatorText("浮遊感（ゴーストらしい動き）");
	ImGui::Checkbox("浮遊感を有効にする###Float Enabled", &m_floatEnabled);
	ImGui::SetItemTooltip("頂点でふわっと滞空し、ゆっくり落ち、横移動に慣性が付きます。OFFで従来の一定重力に戻ります。");
	if (m_floatEnabled)
	{
		ImGui::SliderFloat("頂点とみなす縦の速さ###Float Apex Range", &m_floatApexVelocityRange, 0.0f, 8.0f, "%.2f m/s");
		ImGui::SliderFloat("頂点の重力倍率###Float Apex Gravity", &m_floatApexGravityScale, 0.05f, 1.0f, "x%.2f");
		ImGui::SliderFloat("落下の重力倍率###Float Fall Gravity", &m_floatFallGravityScale, 0.1f, 1.5f, "x%.2f");
		ImGui::SliderFloat("落下の最高速度###Float Fall Limit", &m_floatFallSpeedLimit, -40.0f, -1.0f, "%.1f m/s");
		ImGui::Checkbox("落下中にジャンプ長押しで滑空###Float Glide", &m_floatGlideEnabled);
		if (m_floatGlideEnabled)
		{
			ImGui::SliderFloat("滑空中の落下速度###Float Glide Speed", &m_floatGlideFallSpeed, -10.0f, -0.3f, "%.2f m/s");
			ImGui::SliderFloat("滑空できる秒数###Float Glide Seconds", &m_floatGlideMaxSeconds, 0.0f, 5.0f, "%.2f s");
		}
		ImGui::SliderFloat("加速の秒数（地上）###Float Ground Accel", &m_floatGroundAccelSeconds, 0.0f, 1.0f, "%.2f s");
		ImGui::SliderFloat("止まる秒数（地上）###Float Ground Decel", &m_floatGroundDecelSeconds, 0.0f, 1.0f, "%.2f s");
		ImGui::SliderFloat("加速の秒数（空中）###Float Air Accel", &m_floatAirAccelSeconds, 0.0f, 2.0f, "%.2f s");
		ImGui::SliderFloat("止まる秒数（空中）###Float Air Decel", &m_floatAirDecelSeconds, 0.0f, 3.0f, "%.2f s");
		ImGui::Text("滑空: %s (%.2f s) / 横の速さ %.2f m/s", m_runtimeGliding ? "中" : "-", m_runtimeGlideSeconds,
			std::sqrt(m_runtimeHorizontalVelocity.x * m_runtimeHorizontalVelocity.x + m_runtimeHorizontalVelocity.z * m_runtimeHorizontalVelocity.z));
	}

	if (ImGui::TreeNode("Character 衝突フィルター###Character Collision Filter"))
	{
		auto drawGroupBit = [&](const char* label, Physics::CollisionGroup group)
			{
				const uint16_t bit = static_cast<uint16_t>(group);
				bool enabled = (m_characterCollisionMask & bit) != 0;
				if (ImGui::Checkbox(label, &enabled))
				{
					if (enabled) m_characterCollisionMask = static_cast<uint16_t>(m_characterCollisionMask | bit);
					else         m_characterCollisionMask = static_cast<uint16_t>(m_characterCollisionMask & ~bit);
				}
			};
		drawGroupBit("Default", Physics::CollisionGroup::Default);
		drawGroupBit("Static", Physics::CollisionGroup::Static);
		drawGroupBit("Trigger", Physics::CollisionGroup::Trigger);
		ImGui::TextDisabled("Static/Defaultに加えて、当たり判定だけ(Trigger)も止まる対象にできます。");
		ImGui::TreePop();
	}

	if (ImGui::TreeNode("キャラクター障害物の種別フィルター###Character Block Type Filter"))
	{
		ImGui::TextDisabled("Playerの移動/押し出しが壁として扱うTypeです。Event/Sensor/Damage等は内部で除外します。");
		if (ImGui::SmallButton("壁+床+Bump##PlayerBlockType"))
		{
			m_characterBlockTypeMask =
				static_cast<uint32_t>(Physics::CollisionType::Default) |
				static_cast<uint32_t>(Physics::CollisionType::Ground) |
				static_cast<uint32_t>(Physics::CollisionType::Bump);
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Defaultのみ##PlayerBlockType"))
		{
			m_characterBlockTypeMask = static_cast<uint32_t>(Physics::CollisionType::Default);
		}
		ImGui::Text("ブロックタイプマスク: 0x%08X", static_cast<unsigned>(m_characterBlockTypeMask));
		auto drawBlockType = [&](const char* label, Physics::CollisionType bit)
			{
				const uint32_t b = static_cast<uint32_t>(bit);
				bool on = (m_characterBlockTypeMask & b) != 0u;
				if (ImGui::Checkbox(label, &on))
				{
					m_characterBlockTypeMask = on ? (m_characterBlockTypeMask | b) : (m_characterBlockTypeMask & ~b);
				}
			};
		drawBlockType("Default", Physics::CollisionType::Default);
		drawBlockType("Ground", Physics::CollisionType::Ground);
		drawBlockType("Bump", Physics::CollisionType::Bump);
		ImGui::TreePop();
	}

	if (ImGui::TreeNode("Ground 種類 Filter###Ground Type Filter"))
	{
		ImGui::TextDisabled("足元レイが床・坂として扱う種類タグです。通常は床+Defaultを使います。");
		if (ImGui::SmallButton("床+Default##GroundType"))
		{
			m_groundTypeMask =
				static_cast<uint32_t>(Physics::CollisionType::Ground) |
				static_cast<uint32_t>(Physics::CollisionType::Default);
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("全部##GroundType"))
		{
			m_groundTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
		}
		ImGui::Text("地面タイプマスク: 0x%08X", static_cast<unsigned>(m_groundTypeMask));
		ImGui::TreePop();
	}
}

void ECS::cmp_Player::EditorSection_Hazard()
{
	ImGui::SeparatorText("ゲーム 結果###ゲーム Result");
	ImGui::Separator();
	ImGui::Text("影: %s", m_shadow ? "true" : "false");
	ImGui::Text("影ヒット距離: %.2f", m_shadowHitDistance);
	ImGui::Text("影サンプル数: %d / %d", m_shadowBlockedSamples, m_shadowTotalSamples);
	ImGui::Checkbox("ゲームライト / 影ゾーン有効###Game Light / Shadow Zone Enabled", &m_gameplayLightingZonesEnabled);
	ImGui::Text("安全領域: %s / 危険領域: %s", m_inSafeZone ? "true" : "false", m_inDangerZone ? "true" : "false");
	ImGui::Text("ゲームライト: %d (遮蔽 %d) / 影領域: %d",
		m_activeGameLightCount, m_blockedGameLightCount, m_activeShadowZoneCount);
	ImGui::Text("領域の優先順位: %d / Game Light ダメージ: %.3f/s / 露出: %.2f", m_lightingZonePriority, m_gameLightDamageSpeed, m_gameLightExposure);
	ImGui::Text("夜間同期: %s / 警告 %.2f / 係数 %.3f / Shadow %.3f / ダメージ %.3f/s",
		m_nightDangerActive ? "DANGER" : (m_nightWarningActive ? "WARNING" : "SAFE"),
		m_nightWarningProgress, m_nightDangerFactor, m_nightShadowVisibility, m_nightDamageSpeed);
	ImGui::Text("今回適用した夜間ダメージ: %s", m_nightDamageAppliedThisFrame ? "true" : "false");
	ImGui::TextWrapped("Zone 状態: %s", m_lightingZoneStatus.c_str());

	// 消失ゲージ関連のImGui監視
	ImGui::SeparatorText("消失ゲージ");
	ImGui::Text("消滅ゲージ: %.3f", m_disappearanceGauge);
	ImGui::ProgressBar(m_disappearanceGauge, ImVec2(0.0f, 0.0f));
	ImGui::SliderFloat("Increase 速度 (Sunlight)###Increase Speed (Sunlight)", &m_disappearanceIncreaseSpeed, 0.0f, 2.0f, "%.3f");
	ImGui::SliderFloat("Decrease 速度 (影)###Decrease Speed (Shadow)", &m_disappearanceDecreaseSpeed, 0.0f, 2.0f, "%.3f");
	ImGui::Text("ゲームオーバー: %s", m_gameOver ? "true" : "false");
	if (ImGui::Button("消失ゲージをリセット###Reset Disappearance Gauge"))
	{
		m_disappearanceGauge = 0.0f;
		m_gameOver = false;
	}
	ImGui::TextDisabled("日向で増加、影で減少。1.0でゲームオーバー。");

	ImGui::Checkbox("影確認有効###Shadow Check Enabled", &m_shadowCheckEnabled);

	ImGui::SeparatorText("判定方式");
	ImGui::Checkbox("シャドウマップで判定する", &m_shadowUseShadowMapQuery);
	ImGui::TextDisabled(
		"ON: 描画が使っているシャドウマップを引きます。遮蔽物は「描画されたメッシュ」なので、\n"
		"Colliderの無い装飾物や地形ディテールも正しく影になります。\n"
		"ライトを何灯増やしても判定コストは変わりません。結果は数フレーム遅れます。\n"
		"OFF: 従来の物理レイ。即時ですがColliderを持つ物しか遮蔽できません。");

	// 判定位置の高さは両方式で共通。足元ではなく胴体付近を見る。
	ImGui::SliderFloat("影レイ高さ###Shadow Ray Height", &m_shadowRayHeightOffset, 0.0f, 3.0f);

	if (m_shadowUseShadowMapQuery)
	{
		ImGui::SliderFloat("日向判定しきい値###Lit Threshold", &m_shadowMapQueryLitThreshold, 0.01f, 0.99f, "%.2f");
		ImGui::TextDisabled("この値より明るければ日向。描画の影の濃さを通した後の値なので0.5前後が目安です。");
		ImGui::SliderFloat("日向判定ヒステリシス###Lit Hysteresis", &m_shadowLitHysteresis, 0.0f, 0.5f, "%.2f");
		ImGui::TextDisabled("境界上で日向/影がぱたぱた切り替わるのを防ぎます。");
		ImGui::Text("結果: %s", m_shadowMapQueryResultValid
			? "シャドウマップから取得"
			: "取得できず（結果待ち=影 / カスケード外=直前の判定を保持）");
		ImGui::TextDisabled("カスケードの外は「日向」ではなく「不明」として扱います。"
			"カメラを振っただけで日向へ倒れないようにするためです。");
		ImGui::Text("太陽の可視率: %.3f / 他ライト: %.3f",
			m_shadowMapQuerySunVisibility, m_shadowMapQueryOtherLightVisibility);

		ImGui::SeparatorText("安全マージン");
		ImGui::SliderFloat("Margin サンプル半径###Margin Sample Radius", &m_shadowMarginSampleRadius, 0.1f, 6.0f, "%.2f m");
		ImGui::TextDisabled("この半径で周囲8点も見ます。広いほど早く境界の接近に気付けます。");
		ImGui::ProgressBar(m_shadowSafetyMargin, ImVec2(-FLT_MIN, 0.0f));
		ImGui::TextDisabled("0=境界ぎりぎり / 1=影の奥。段階的な警告に使えます。");
		if (m_shadowSafestDirectionValid)
		{
			ImGui::Text("最も影が深い方向: (%.2f, %.2f)",
				m_shadowSafestDirection.x, m_shadowSafestDirection.y);
		}
		else
		{
			ImGui::TextDisabled("最も影が深い方向: なし（周囲すべて同条件）");
		}

		ImGui::SeparatorText("安全境界の表示");
		ImGui::Checkbox("地面に安全域を描く", &m_shadowSafeZoneOverlayEnabled);
		ImGui::TextDisabled("判定と同じ影を使うので、見えている境界がそのまま安全境界です。");
		if (m_shadowSafeZoneOverlayEnabled)
		{
			ImGui::SliderFloat("オーバーレイ半径###Overlay Radius", &m_shadowSafeZoneOverlayRadius, 2.0f, 60.0f, "%.1f m");
			ImGui::SliderFloat("日向の警告の幅###Band Width", &m_shadowSafeZoneBandWidth, 0.01f, 1.0f, "%.2f");
			ImGui::TextDisabled("境界から日向側へ、暖色で警告する帯の幅。約 %.2f m。", (std::max)(m_shadowSafeZoneBandWidth * 4.0f, 0.3f));
			ImGui::SliderFloat("遠い日向の塗り###Far Fill Ratio", &m_shadowSafeZoneFarFillRatio, 0.0f, 1.0f, "%.2f");
			ImGui::TextDisabled("帯の外の日向に残す塗り。0で境界付近だけ（景色を濁さない）。");
			ImGui::ColorEdit4("安全側（影）", &m_shadowSafeZoneSafeColor.x);
			ImGui::TextDisabled("影の中の面全体の色。A で濃さ。斜めの縞がゆっくり流れます。");
			ImGui::ColorEdit4("危険側（日向）", &m_shadowSafeZoneDangerColor.x);
			ImGui::ColorEdit4("境界線", &m_shadowSafeZoneEdgeColor.x);
			ImGui::TextDisabled("画面上で常に同じ太さの線＋やわらかい光で描きます。");
		}
	}
	else
	{
		ImGui::SliderFloat("影レイ開始オフセット###Shadow Ray Start Offset", &m_shadowRayStartOffset, 0.0f, 1.5f);
		ImGui::SliderFloat("影レイ距離###Shadow Ray Distance", &m_shadowRayDistance, 1.0f, 500.0f);
		ImGui::Checkbox("影 Multi サンプル###Shadow Multi Sample", &m_shadowUseMultiSample);
		ImGui::SliderFloat("影サンプル半径###Shadow Sample Radius", &m_shadowRaySampleRadius, 0.0f, 2.0f);
		ImGui::SliderFloat("必須 Blocked サンプル比率###Required Blocked Sample Ratio", &m_shadowRequiredBlockedSampleRatio, 0.2f, 1.0f, "%.2f");
		ImGui::TextDisabled("地形端の1本だけが遮蔽された場合を影扱いにしません。5点時は0.60で3点以上必要です。");
	}

	ImGui::Checkbox("影を落とす全ライトで判定する", &m_shadowConsiderAllLights);
	if (m_shadowConsiderAllLights)
	{
		ImGui::TextDisabled(
			"すべての影ライトから遮蔽されている場所だけが影になります。"
			"描画影がOFFのライトは判定にも入りません。");
		ImGui::Text(
			"判定ライト: %d 本 / 遮蔽: %d 本",
			m_shadowLightRayCount,
			m_shadowBlockedLightCount);
	}
	else
	{
		ImGui::TextDisabled("主平行光（太陽）1方向だけで判定します。");
	}

	ImGui::Checkbox("夜を影として扱う###Treat Night As Shadow", &m_shadowTreatNightAsShadow);
	ImGui::SliderFloat("太陽高度しきい値###Sun Height Threshold", &m_shadowSunHeightThreshold, -0.25f, 0.15f);

	if (ImGui::TreeNode("影レイフィルター###Shadow Ray Filter"))
	{
		auto drawGroupBit = [&](const char* label, Physics::CollisionGroup group)
			{
				const uint16_t bit = static_cast<uint16_t>(group);
				bool enabled = (m_shadowCollisionMask & bit) != 0;
				if (ImGui::Checkbox(label, &enabled))
				{
					if (enabled) m_shadowCollisionMask = static_cast<uint16_t>(m_shadowCollisionMask | bit);
					else         m_shadowCollisionMask = static_cast<uint16_t>(m_shadowCollisionMask & ~bit);
				}
			};

		ImGui::TextDisabled("影判定に使うColliderのGroup。Triggerも初期ONにしています。");
		drawGroupBit("Default", Physics::CollisionGroup::Default);
		drawGroupBit("Static", Physics::CollisionGroup::Static);
		drawGroupBit("Trigger", Physics::CollisionGroup::Trigger);
		ImGui::TreePop();
	}

}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_Player::ExposeToEditor()
{
	// 項目数が多いのでタブで分ける。1タブ=1関数にして、
	// どの設定がどのタブにあるかをファイル上でも辿れるようにする。
	ECS::EditorUi::ScopedTabBar tabs("##PlayerTabs");
	if (!tabs.open) return;

	if (ECS::EditorUi::ScopedTabItem tab{ "移動" }; tab.open) EditorSection_Move();
	if (ECS::EditorUi::ScopedTabItem tab{ "接地 / 当たり判定" }; tab.open) EditorSection_Collision();
	if (ECS::EditorUi::ScopedTabItem tab{ "日向 / ゲージ" }; tab.open) EditorSection_Hazard();
}

void ECS::cmp_Player::SaveData(Json& json) const
{
	json["moveSpeed"] = m_moveSpeed;
	json["jumpPower"] = m_jumpPower;
	json["jumpRiseGravityScale"] = m_jumpRiseGravityScale;
	json["jumpApexGravityScale"] = m_jumpApexGravityScale;
	json["jumpFallGravityScale"] = m_jumpFallGravityScale;
	json["jumpApexVelocityRange"] = m_jumpApexVelocityRange;
	json["jumpFallSpeedLimit"] = m_jumpFallSpeedLimit;
	json["characterControllerEnabled"] = m_characterControllerEnabled;
	json["inputMoveEnabled"] = m_inputMoveEnabled;
	json["cameraRelativeMove"] = m_cameraRelativeMove;
	json["rotateToMoveDirection"] = m_rotateToMoveDirection;
	json["smoothRotateToMoveDirection"] = m_smoothRotateToMoveDirection;
	json["rotateToMoveDirectionSpeedDeg"] = m_rotateToMoveDirectionSpeedDeg;
	json["rotateToMoveDirectionSnapAngleDeg"] = m_rotateToMoveDirectionSnapAngleDeg;
	json["modelForwardYawOffsetDeg"] = m_modelForwardYawOffsetDeg;
	json["useFootPositionAsOrigin"] = m_useFootPositionAsOrigin;
	json["capsuleRadius"] = m_capsuleRadius;
	json["capsuleHeight"] = m_capsuleHeight;
	json["capsuleSkinWidth"] = m_capsuleSkinWidth;
	json["registerNodeCollider"] = m_registerNodeCollider;
	json["nodeCollisionGroup"] = m_nodeCollisionGroup;
	json["nodeCollisionMask"] = m_nodeCollisionMask;
	json["nodeCollisionTypeMask"] = m_nodeCollisionTypeMask;
	json["stepHeight"] = m_stepHeight;
	json["groundSnapDistance"] = m_groundSnapDistance;
	json["groundRayUpOffset"] = m_groundRayUpOffset;
	json["waitForGroundColliderRuntime"] = m_waitForGroundColliderRuntime;
	json["initialGroundSearchDistance"] = m_initialGroundSearchDistance;
	json["groundRuntimeCheckIntervalSeconds"] = m_groundRuntimeCheckIntervalSeconds;
	json["stabilizeGroundSnap"] = m_stabilizeGroundSnap;
	json["groundSnapStableEpsilon"] = m_groundSnapStableEpsilon;
	json["maxSlopeAngleDeg"] = m_maxSlopeAngleDeg;
	json["gravity"] = m_gravity;
	json["terminalFallSpeed"] = m_terminalFallSpeed;
	json["airControl"] = m_airControl;
	json["floatEnabled"] = m_floatEnabled;
	json["floatApexVelocityRange"] = m_floatApexVelocityRange;
	json["floatApexGravityScale"] = m_floatApexGravityScale;
	json["floatFallGravityScale"] = m_floatFallGravityScale;
	json["floatFallSpeedLimit"] = m_floatFallSpeedLimit;
	json["floatGlideEnabled"] = m_floatGlideEnabled;
	json["floatGlideFallSpeed"] = m_floatGlideFallSpeed;
	json["floatGlideMaxSeconds"] = m_floatGlideMaxSeconds;
	json["floatGroundAccelSeconds"] = m_floatGroundAccelSeconds;
	json["floatGroundDecelSeconds"] = m_floatGroundDecelSeconds;
	json["floatAirAccelSeconds"] = m_floatAirAccelSeconds;
	json["floatAirDecelSeconds"] = m_floatAirDecelSeconds;
	json["actionStateNodeSignalEnabled"] = m_actionStateNodeSignalEnabled;
	json["characterCollisionMask"] = m_characterCollisionMask;
	json["characterBlockTypeMask"] = m_characterBlockTypeMask;
	json["groundTypeMask"] = m_groundTypeMask;
	json["shadowCheckEnabled"] = m_shadowCheckEnabled;
	json["shadowRayHeightOffset"] = m_shadowRayHeightOffset;
	json["shadowUseShadowMapQuery"] = m_shadowUseShadowMapQuery;
	json["shadowMapQueryLitThreshold"] = m_shadowMapQueryLitThreshold;
	json["shadowMarginSampleRadius"] = m_shadowMarginSampleRadius;
	json["shadowLitHysteresis"] = m_shadowLitHysteresis;
	json["shadowSafeZoneOverlayEnabled"] = m_shadowSafeZoneOverlayEnabled;
	json["shadowSafeZoneOverlayRadius"] = m_shadowSafeZoneOverlayRadius;
	json["shadowSafeZoneBandWidth"] = m_shadowSafeZoneBandWidth;
	json["shadowSafeZoneFarFillRatio"] = m_shadowSafeZoneFarFillRatio;
	json["shadowSafeZoneSafeColor"] = Json::array({ m_shadowSafeZoneSafeColor.x, m_shadowSafeZoneSafeColor.y, m_shadowSafeZoneSafeColor.z, m_shadowSafeZoneSafeColor.w });
	json["shadowSafeZoneDangerColor"] = Json::array({ m_shadowSafeZoneDangerColor.x, m_shadowSafeZoneDangerColor.y, m_shadowSafeZoneDangerColor.z, m_shadowSafeZoneDangerColor.w });
	json["shadowSafeZoneEdgeColor"] = Json::array({ m_shadowSafeZoneEdgeColor.x, m_shadowSafeZoneEdgeColor.y, m_shadowSafeZoneEdgeColor.z, m_shadowSafeZoneEdgeColor.w });
	json["shadowRayStartOffset"] = m_shadowRayStartOffset;
	json["shadowRayDistance"] = m_shadowRayDistance;
	json["shadowUseMultiSample"] = m_shadowUseMultiSample;
	json["shadowRaySampleRadius"] = m_shadowRaySampleRadius;
	json["shadowRequiredBlockedSampleRatio"] = m_shadowRequiredBlockedSampleRatio;
	json["shadowCollisionMask"] = m_shadowCollisionMask;
	json["shadowTypeMask"] = m_shadowTypeMask;
	json["shadowConsiderAllLights"] = m_shadowConsiderAllLights;
	json["shadowTreatNightAsShadow"] = m_shadowTreatNightAsShadow;
	json["shadowSunHeightThreshold"] = m_shadowSunHeightThreshold;
	json["gameplayLightingZonesEnabled"] = m_gameplayLightingZonesEnabled;
	json["disappearanceIncreaseSpeed"] = m_disappearanceIncreaseSpeed;
	json["disappearanceDecreaseSpeed"] = m_disappearanceDecreaseSpeed;
}

void ECS::cmp_Player::LoadData(const Json& json)
{
	m_moveSpeed = json.value("moveSpeed", m_moveSpeed);
	m_jumpPower = json.value("jumpPower", m_jumpPower);
	m_jumpRiseGravityScale = json.value("jumpRiseGravityScale", m_jumpRiseGravityScale);
	m_jumpApexGravityScale = json.value("jumpApexGravityScale", m_jumpApexGravityScale);
	m_jumpFallGravityScale = json.value("jumpFallGravityScale", m_jumpFallGravityScale);
	m_jumpApexVelocityRange = json.value("jumpApexVelocityRange", m_jumpApexVelocityRange);
	m_jumpFallSpeedLimit = json.value("jumpFallSpeedLimit", m_jumpFallSpeedLimit);
	m_characterControllerEnabled = json.value("characterControllerEnabled", m_characterControllerEnabled);
	m_inputMoveEnabled = json.value("inputMoveEnabled", m_inputMoveEnabled);
	m_cameraRelativeMove = json.value("cameraRelativeMove", m_cameraRelativeMove);
	m_rotateToMoveDirection = json.value("rotateToMoveDirection", m_rotateToMoveDirection);
	m_smoothRotateToMoveDirection = json.value("smoothRotateToMoveDirection", m_smoothRotateToMoveDirection);
	m_rotateToMoveDirectionSpeedDeg = json.value("rotateToMoveDirectionSpeedDeg", m_rotateToMoveDirectionSpeedDeg);
	m_rotateToMoveDirectionSnapAngleDeg = json.value("rotateToMoveDirectionSnapAngleDeg", m_rotateToMoveDirectionSnapAngleDeg);
	m_modelForwardYawOffsetDeg = json.value("modelForwardYawOffsetDeg", m_modelForwardYawOffsetDeg);
	m_useFootPositionAsOrigin = json.value("useFootPositionAsOrigin", m_useFootPositionAsOrigin);
	m_capsuleRadius = json.value("capsuleRadius", m_capsuleRadius);
	m_capsuleHeight = json.value("capsuleHeight", m_capsuleHeight);
	m_capsuleSkinWidth = json.value("capsuleSkinWidth", m_capsuleSkinWidth);
	m_registerNodeCollider = json.value("registerNodeCollider", m_registerNodeCollider);
	m_nodeCollisionGroup = static_cast<uint16_t>(json.value("nodeCollisionGroup", m_nodeCollisionGroup));
	m_nodeCollisionMask = static_cast<uint16_t>(json.value("nodeCollisionMask", m_nodeCollisionMask));
	m_nodeCollisionTypeMask = json.value("nodeCollisionTypeMask", m_nodeCollisionTypeMask);
	m_stepHeight = json.value("stepHeight", m_stepHeight);
	m_groundSnapDistance = json.value("groundSnapDistance", m_groundSnapDistance);
	m_groundRayUpOffset = json.value("groundRayUpOffset", m_groundRayUpOffset);
	m_waitForGroundColliderRuntime = json.value("waitForGroundColliderRuntime", m_waitForGroundColliderRuntime);
	m_initialGroundSearchDistance = json.value("initialGroundSearchDistance", m_initialGroundSearchDistance);
	m_groundRuntimeCheckIntervalSeconds = json.value("groundRuntimeCheckIntervalSeconds", m_groundRuntimeCheckIntervalSeconds);
	m_stabilizeGroundSnap = json.value("stabilizeGroundSnap", m_stabilizeGroundSnap);
	m_groundSnapStableEpsilon = json.value("groundSnapStableEpsilon", m_groundSnapStableEpsilon);
	m_maxSlopeAngleDeg = json.value("maxSlopeAngleDeg", m_maxSlopeAngleDeg);
	m_gravity = json.value("gravity", m_gravity);
	m_terminalFallSpeed = json.value("terminalFallSpeed", m_terminalFallSpeed);
	m_airControl = json.value("airControl", m_airControl);
	// 項目の無い既存ステージも浮遊感あり（既定値）で動く。
	m_floatEnabled = json.value("floatEnabled", m_floatEnabled);
	m_floatApexVelocityRange = json.value("floatApexVelocityRange", m_floatApexVelocityRange);
	m_floatApexGravityScale = json.value("floatApexGravityScale", m_floatApexGravityScale);
	m_floatFallGravityScale = json.value("floatFallGravityScale", m_floatFallGravityScale);
	m_floatFallSpeedLimit = json.value("floatFallSpeedLimit", m_floatFallSpeedLimit);
	m_floatGlideEnabled = json.value("floatGlideEnabled", m_floatGlideEnabled);
	m_floatGlideFallSpeed = json.value("floatGlideFallSpeed", m_floatGlideFallSpeed);
	m_floatGlideMaxSeconds = json.value("floatGlideMaxSeconds", m_floatGlideMaxSeconds);
	m_floatGroundAccelSeconds = json.value("floatGroundAccelSeconds", m_floatGroundAccelSeconds);
	m_floatGroundDecelSeconds = json.value("floatGroundDecelSeconds", m_floatGroundDecelSeconds);
	m_floatAirAccelSeconds = json.value("floatAirAccelSeconds", m_floatAirAccelSeconds);
	m_floatAirDecelSeconds = json.value("floatAirDecelSeconds", m_floatAirDecelSeconds);
	m_actionStateNodeSignalEnabled = json.value("actionStateNodeSignalEnabled", m_actionStateNodeSignalEnabled);
	m_characterCollisionMask = json.value("characterCollisionMask", m_characterCollisionMask);
	m_characterBlockTypeMask = json.value("characterBlockTypeMask", m_characterBlockTypeMask);
	m_groundTypeMask = json.value("groundTypeMask", m_groundTypeMask);
	m_shadowCheckEnabled = json.value("shadowCheckEnabled", m_shadowCheckEnabled);
	m_shadowRayHeightOffset = json.value("shadowRayHeightOffset", m_shadowRayHeightOffset);
	m_shadowUseShadowMapQuery = json.value("shadowUseShadowMapQuery", m_shadowUseShadowMapQuery);
	m_shadowMapQueryLitThreshold = json.value("shadowMapQueryLitThreshold", m_shadowMapQueryLitThreshold);
	m_shadowMarginSampleRadius = json.value("shadowMarginSampleRadius", m_shadowMarginSampleRadius);
	m_shadowLitHysteresis = json.value("shadowLitHysteresis", m_shadowLitHysteresis);
	m_shadowSafeZoneOverlayEnabled = json.value("shadowSafeZoneOverlayEnabled", m_shadowSafeZoneOverlayEnabled);
	m_shadowSafeZoneOverlayRadius = json.value("shadowSafeZoneOverlayRadius", m_shadowSafeZoneOverlayRadius);
	m_shadowSafeZoneBandWidth = json.value("shadowSafeZoneBandWidth", m_shadowSafeZoneBandWidth);
	m_shadowSafeZoneFarFillRatio = json.value("shadowSafeZoneFarFillRatio", m_shadowSafeZoneFarFillRatio);
	{
		auto loadColor4 = [&](const char* key, DirectX::XMFLOAT4& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 4) return;
			out.x = json[key][0].get<float>(); out.y = json[key][1].get<float>();
			out.z = json[key][2].get<float>(); out.w = json[key][3].get<float>();
		};
		loadColor4("shadowSafeZoneSafeColor", m_shadowSafeZoneSafeColor);
		loadColor4("shadowSafeZoneDangerColor", m_shadowSafeZoneDangerColor);
		loadColor4("shadowSafeZoneEdgeColor", m_shadowSafeZoneEdgeColor);
	}
	m_shadowRayStartOffset = json.value("shadowRayStartOffset", m_shadowRayStartOffset);
	m_shadowRayDistance = json.value("shadowRayDistance", m_shadowRayDistance);
	m_shadowUseMultiSample = json.value("shadowUseMultiSample", m_shadowUseMultiSample);
	m_shadowRaySampleRadius = json.value("shadowRaySampleRadius", m_shadowRaySampleRadius);
	m_shadowRequiredBlockedSampleRatio = std::clamp(
		json.value("shadowRequiredBlockedSampleRatio", m_shadowRequiredBlockedSampleRatio), 0.2f, 1.0f);
	m_shadowCollisionMask = json.value("shadowCollisionMask", m_shadowCollisionMask);
	m_shadowTypeMask = json.value("shadowTypeMask", m_shadowTypeMask);
	m_shadowConsiderAllLights = json.value("shadowConsiderAllLights", m_shadowConsiderAllLights);
	m_shadowTreatNightAsShadow = json.value("shadowTreatNightAsShadow", m_shadowTreatNightAsShadow);
	m_shadowSunHeightThreshold = json.value("shadowSunHeightThreshold", m_shadowSunHeightThreshold);
	m_gameplayLightingZonesEnabled = json.value("gameplayLightingZonesEnabled", m_gameplayLightingZonesEnabled);
	m_disappearanceIncreaseSpeed = json.value("disappearanceIncreaseSpeed", m_disappearanceIncreaseSpeed);
	m_disappearanceDecreaseSpeed = json.value("disappearanceDecreaseSpeed", m_disappearanceDecreaseSpeed);

	// 実行時状態をリセット
	m_grounded = false;
	m_groundInitialized = false;
	m_groundRuntimeReadyCached = false;
	m_groundRuntimeEverReady = false;
	m_groundRuntimePhysicsEpoch = 0;
	m_groundRuntimeCheckTimer = 0.0f;
	m_groundRuntimeBallisticFallbackActive = false;
	m_groundRuntimeBallisticStartFootY = 0.0f;
	m_groundRuntimeSpawnHoldSeconds = 0.0f;
	m_hitWall = false;
	m_groundNormal = { 0.0f, 1.0f, 0.0f };
	m_wallNormal = { 0.0f, 0.0f, 0.0f };
	m_wallContactTimer = 0.0f;
	m_verticalVelocity = 0.0f;
	m_jumpGravityProfileActive = false;
	m_jumpAirTimeSeconds = 0.0f;
	m_jumpDescendingTimeSeconds = 0.0f;
	m_lastGroundHitDistance = -1.0f;
	m_stableGroundYValid = false;
	m_stableGroundY = 0.0f;
	m_runtimeGroundUser = nullptr;
	m_runtimeMovedByMover = false;
	m_debugControllerFrameStartY = 0.0f;
	m_debugControllerFrameEndY = 0.0f;
	m_debugAuthorizedMinY = 0.0f;
	m_debugAirborneVerticalGuardTriggered = false;
	m_debugLastLandingMode = 0;
	m_actionState = PlayerActionState::Wait;
	m_lastActionState = PlayerActionState::Wait;
	m_actionStateInitialized = false;
	m_actionStateChanged = false;
	m_goal = false;
	m_runtimeClearSignalSent = false;
	m_shadow = false;
	m_shadowHitDistance = -1.0f;
	m_shadowBlockedSamples = 0;
	m_shadowTotalSamples = 0;
	m_inSafeZone = false;
	m_inDangerZone = false;
	m_prevInSafeZone = false;
	m_prevInDangerZone = false;
	m_activeGameLightCount = 0;
	m_blockedGameLightCount = 0;
	m_activeShadowZoneCount = 0;
	m_lightingZonePriority = 0;
	m_gameLightDamageSpeed = 0.0f;
	m_gameLightExposure = 0.0f;
	m_nightWarningActive = false;
	m_nightWarningProgress = 0.0f;
	m_nightDangerActive = false;
	m_nightDangerFactor = 0.0f;
	m_nightShadowVisibility = 1.0f;
	m_nightDamageSpeed = 0.0f;
	m_nightDamageAppliedThisFrame = false;
	m_lightingZoneStatus = "Zoneなし";
	m_disappearanceGauge = 0.0f;
	m_gameOver = false;
}

namespace HRGen_cmp_Player
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Player);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1000;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_Player>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<cmp_Player>(e)) w.Emplace<cmp_Player>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_Player>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_Player>(e)) c->ExposeToEditor();
	}
}

void Register_cmp_Player(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Player,
		HRGen_cmp_Player::kCategory,
		HRGen_cmp_Player::kOrder,
		&HRGen_cmp_Player::Has,
		&HRGen_cmp_Player::Add,
		&HRGen_cmp_Player::Remove,
		&HRGen_cmp_Player::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_Player, HRGen_cmp_Player::kOrder, ownerId);
	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Player::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Player::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
