#pragma once
#include "Framework/Core/AppMath.h"

// ゴール演出の状態(Runtime)・補間カーブ・Transform書き込み等の共通処理。

#include "framework.h"
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
#include <imgui.h>
#include <imgui_internal.h>
#include "Framework/Core/AssetsDX12.h"
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/ShaderManager.h"
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Render/sys_RenderString2D.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Camera/Camera.h"
#include "Framework/Core/Logger.h"
#include "Framework/Debug/FPSCounter.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Scene/SceneManager.h"
#include "Framework/Scene/BaseScene.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Stage/sys_GoalCelebration.h"

namespace GoalCelebrationRuntime
{
	using Vec3 = Math::Vector3;

	constexpr float kPi = kAppPi;


	// ---------------- 補間カーブ ----------------
	float Sat(float v);

	float SmoothStep(float t);

	float Smoother(float t);

	float EaseOutCubic(float t);

	float EaseInOutSine(float t);

	// 行き過ぎてから戻る。文字の「押印」に使う。
	float EaseOutBack(float t);

	float WrapPi(float a);

	float LerpAngle(float a, float b, float t);

	float Lerp(float a, float b, float t);


	struct Runtime
	{
		bool active = false;   // 演出を進めている
		bool finished = false; // 最後の構図で止めて、シーンが切り替わるまで文字を残している
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		ECS::Entity player{};
		ECS::Entity goal{};
		ECS::Entity camera{};
		GoalCelebration::Params params{};

		float t = 0.0f;
		Vec3 p0{};
		Vec3 landing{};
		Vec3 goalPos{};
		Vec3 chestEnd{};
		bool hopInPlace = false;
		// 空中でゴールに触れた。溜め（屈む）を飛ばし、すぐ着地点へ跳ぶ。
		bool startAirborne = false;

		float yawStart = 0.0f;
		float yawTravel = 0.0f;
		float yawEnd = 0.0f;

		float az0 = 0.0f;
		float azEnd = 0.0f;
		float r0 = 6.0f;
		float h0 = 2.0f;

		// プレイヤーの体の大きさ。原点から足元までのずれと身長（モデルの境界から求める）。
		float bodyHeight = 1.8f;
		float feetOffset = 0.0f;
		float chestOffset = 1.0f;
		float lookOffset = 1.1f;

		float fovBase = 60.0f;
		bool landed = false;

		std::string subtitle;
		ImFont* font = nullptr;
		bool fontFailed = false;

		// 「STAGE CLEAR」の文字 Entity（一文字ごとに縁取り 8 枚 + 本体）。
		static constexpr int kMaxGlyphs = 32;
		static constexpr int kOutlineDirs = 8;
		int glyphCount = 0;
		std::string glyphText[kMaxGlyphs];
		unsigned int glyphCodepoints[kMaxGlyphs] = {};
		float glyphAdvance[kMaxGlyphs] = {};
		ECS::Entity glyphFill[kMaxGlyphs]{};
		ECS::Entity glyphOutline[kMaxGlyphs][kOutlineDirs]{};
		ECS::Entity subtitleEntity{};
		bool bannerCreated = false;
		bool titleMeasured = false;

		// ゴールの箱（ワールド）。着地点とカメラがめり込まないようにする。
		bool goalBoxValid = false;
		Vec3 goalMin{};
		Vec3 goalMax{};
		// 回転を含んだゴールの箱（モデル空間の境界 + ワールド行列）。斜めに置いた棺でも形どおりに扱う。
		Math::Matrix goalBoxInv{};
		Vec3 goalLocalMin{};
		Vec3 goalLocalMax{};
		float eyeLift = 0.0f; // ゴールや壁に遮られる時だけカメラを持ち上げる量（なめらかに追う）
		float arm = 1.0f;     // 持ち上げても遮られる時に、プレイヤーへ寄せる割合（1 = 予定どおりの距離）
		void* playerCollider = nullptr; // 視線の判定で無視する、プレイヤー自身の当たり判定

		// 終わりの構図（Start で、地形や壁に遮られない向き・距離・高さを選んで決める）。
		float endDist = 4.0f;  // 胸からの水平距離（m）
		float endEyeH = 0.0f;  // 胸からの高さ（m）
		Vec3 lastEye{};       // 最後に置いたカメラの位置（演出が終わった後もここからプレイヤーを映し続ける）
		Vec3 lastLook{};
		bool lastEyeValid = false;

		// 演出が終わった後、シーンが切り替わるまでプレイヤーを留めておく姿勢。
		Vec3 holdPos{};
		float holdYaw = 0.0f;
		float holdScale = 1.0f;
		Vec3 baseScale{ 1.0f, 1.0f, 1.0f };
		float baseRoll = 0.0f;

		// ---- 喜びの動き・花火 ----
		static constexpr int kJoyBounces = 2;
		static constexpr int kFireworks = 4;
		bool joyLanded[kJoyBounces] = {};
		float trailTimer = 0.0f;      // 跳躍の軌跡（光の玉）を置く間隔
		bool haloStarted = false;
		bool fireworkDone[kFireworks] = {};
		// 画面側の柔らかい光の粒（sys_GimmickFx の GoalCelebrationFx）。
		bool showerOn = false;        // 決めポーズ中の紙吹雪・光の噴水
		bool finaleFx = false;        // 決めポーズの締めのきらめき
		bool pillarDone = false;      // 着地後に立ちのぼる光の柱（3D）
		float sparkleTimer = 0.0f;    // 決めポーズ中、体のまわりで瞬く結晶（3D）
		Vec3 fwForward{ 0.0f, 0.0f, 1.0f }; // カメラから見た奥（花火はプレイヤーの後ろの空に上げる）
		Vec3 fwRight{ 1.0f, 0.0f, 0.0f };

		// ---- 棺桶に入る ----
		bool coffinEnabled = false;  // ふたのアニメーションを取り込めた
		bool coffinBegun = false;
		// 棺の場面に入った瞬間の、見た目だけの浮き（sys_MovementFeel の浮遊・漂い）。
		// 棺の場面はここから体を動かし始める。足さないと浮いていた分だけ体がガクッと下がる。
		Vec3 coffinStartLift{};
		int lidClipPX = -1;          // +X 側を蝶番にして開くクリップ
		int lidClipNX = -1;
		int lidClip = -1;            // 今回使うクリップ（カメラの反対側を蝶番にする）
		bool lidClosed = false;
		Vec3 coffinCenter{};         // 上面の中心
		float coffinTopY = 0.0f;
		float coffinGroundY = 0.0f;
		float coffinRadius = 1.0f;
		Vec3 coffinFrom{};           // 跳び始める位置（着地点）
		Vec3 coffinAbove{};          // 棺桶の真上（足が縁を越える高さ）
		Vec3 coffinInside{};         // 沈みきった位置
		float coffinYawFrom = 0.0f;
		float coffinYawHop = 0.0f;
		float coffinYawEnd = 0.0f;
		Vec3 coffinEyeFrom{};

		Vec3 coffinEye{};
		Vec3 coffinLookFrom{};
		Vec3 coffinLook{};
		float coffinFovFrom = 60.0f;
		bool coffinOpenFx = false;
		bool coffinHopCue = false;
		bool coffinCloseFx = false;
		bool coffinCloseSe = false;
		float coffinStreakTimer = 0.0f;
		float coffinSoulTimer = 0.0f;

		// ---- 構図（Start と棺の区間の始めに、壁に遮られない固定のショットを選ぶ） ----
		Vec3 camStartEye{};
		Vec3 camStartLook{};
		Vec3 shotEye{};
		Vec3 shotLook{};
		float shotFov = 50.0f;
		Vec3 coffinShotEye{};
		Vec3 coffinShotLook{};
		float coffinShotFov = 50.0f;

		// ---- 棺の中へ仰向けに横たわる ----
		Math::Matrix goalWorld{};
		Vec3 innerMinL{};            // 棺の内側（ゴールのモデル空間）。y の min が底、max が縁
		Vec3 innerMaxL{};
		Vec3 bodyCenterL{};          // プレイヤーのモデルの境界（モデル空間）
		Vec3 bodyHalfL{ 0.0f, 0.0f, 0.0f };
		float bodyScale = 1.0f;      // Transform のスケール（演出前）
		float lieScale = 0.8f;       // 棺に収まる大きさ
		Math::Quaternion qUpright{};
		Math::Quaternion qFace{};
		Math::Quaternion qLie{};
		Vec3 startCenter{};          // 区間を始めた時の体の中心
		Vec3 riseCenter{};           // 着地点の真上（体が縁より上に出る高さ）
		Vec3 hoverCenter{};          // 棺の口の真上
		Vec3 restCenter{};           // 横たわった時の体の中心
		bool holdMatrixValid = false;
		Math::Matrix holdMatrix{};

		// 構図に必ず入れる点。カメラが壁で押し戻された時も、毎フレームこの点で画角を合わせ直す。
		Vec3 posePts[4]{};
		Vec3 coffinPts[8]{};

		// 当たり判定の無い飾り（墓石・木・柱など）の箱。物理のレイでは見えないので、構図を選ぶ時に別に避ける。
		std::vector<std::pair<Vec3, Vec3>> decorBoxes;
	};


	constexpr float kHopStart = 0.14f;

	constexpr float kHopEnd = 0.86f;

	constexpr float kBannerStart = 1.0f;

	constexpr float kBannerFadeOut = 0.30f;


	// 喜びの小ジャンプ（着地の後）。開始時刻・長さ・高さ（身長比）・回る向き。
	inline constexpr float kJoyStart[2] = { 1.30f, 2.05f };

	constexpr float kJoyDuration = 0.46f;

	inline constexpr float kJoyHeight[2] = { 0.40f, 0.50f };

	inline constexpr float kJoySpinDir[2] = { 1.0f, -1.0f };

	// 花火（プレイヤーの後ろの空）。時刻・横（身長比、+ が右）・高さ（身長比）。
	// プレイヤーと重ならないよう、横へ大きく離して高めに上げる。
	inline constexpr float kFireworkTime[4] = { 1.05f, 1.75f, 2.45f, 3.10f };

	inline constexpr float kFireworkSide[4] = { -2.6f, 2.8f, -3.0f, 2.5f };

	inline constexpr float kFireworkHeight[4] = { 2.9f, 3.3f, 3.0f, 3.5f };

	constexpr float kTwoPi = 6.28318530717958647692f;


	// 体積を保ったまま縦に伸ばす（+）・つぶす（-）。
	Math::Vector3 SquashScale(float amount);


	// 着地のばね。着地からの経過秒 x で「つぶれる → 少し伸びる → 戻る」。
	float LandSpring(float x, float strength);

	inline constexpr const char* kLidAnimationPath = "Asset/Model/MyGame/オブジェクト/棺桶/Coffin_LidOpen.gltf";

	inline constexpr const char* kLidNodeName = "CoffinT";


	float CoffinTimeScale(const Runtime& s);

	float CoffinSeconds(const Runtime& s);


	// 体の大きさと、原点から足元までのずれ。
	// 足元はキャラクターコントローラーの決まり（原点＝足元か、カプセルの中心か）をそのまま使う。
	// 描画モデルの境界は、フォーム（人化など）やモデルの作り方によってずれていることがあり、
	// それで着地の高さを決めると、プレイヤーとカメラが地面の下へ潜って何も映らなくなる。
	// 身長（構図の大きさ）だけは見た目に合わせたいので、境界がカプセルと大きく食い違わない時に限り使う。
	Runtime& State();


	bool IsAlive(ECS::World& world, ECS::Entity e);


	// このシステムの状態は1つだけなので、今のシーンの World でだけ動かす。
	// リトライの読み込み中は、古いステージと新しいステージの World が交互に更新される。両方で動くと、
	// 毎フレーム「別のシーンになった」と判断して作り直し、岩や光の粒が大量に生まれ続けていた。
	bool IsCurrentSceneWorld(ECS::World& world);


	void WritePositionYaw(ECS::World& world, ECS::TransformComponent& tr, const Vec3& worldPos, float yaw);


	void WriteWorldMatrix(ECS::World& world, ECS::TransformComponent& tr, const Math::Matrix& worldMatrix);


	Math::Matrix LookAtWorld(const Vec3& eye, const Vec3& target);


	// FaceTransformMoveDirection（NodeGraph）と同じ規約で、向きたい方向からモデルの Yaw を作る。
	float YawFacing(ECS::World& world, ECS::Entity player, const Vec3& direction, float fallback);


	float ElapsedSeconds();

}
