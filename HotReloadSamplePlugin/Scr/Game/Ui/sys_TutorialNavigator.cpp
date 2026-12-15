#include "Pch.h"
#include "Scr/Game/Ui/sys_TutorialNavigator.h"

#include <chrono>

#include "Scr/Common/Puppet2D/cmp_Puppet2D.h"
#include "Scr/Game/Ui/GameMenuShared.h"
#include "Scr/Game/Ui/TutorialNavigatorCue.h"

// =====================================================================
// sys_TutorialNavigator
//
// 案内役はプレイヤーと同じ姿のゴースト（Asset/Puppet2D/Ghost/ghost.puppet.json）。
// ここではチュートリアルの様子から「しゃべる・喜ぶ・指さす・慌てる・見送る」を決めるだけで、
// 決めた結果（表情・モーション・視線・口パク・出し入れ）を cmp_Puppet2D へ書く。
// 読み込み・変形・枠つきの描画は sys_Puppet2D が受け持つ。
//
// シーンに role = "TutorialNavigator" の cmp_Puppet2D があればそれを使う（エディタで位置や枠を調整できる）。
// 無ければ、実行中だけの Entity を作って付ける。
// =====================================================================
namespace
{
	constexpr const char* kRole = "TutorialNavigator";
	// Rive 版のゴースト（make_ghost_riv.py が ghost.puppet.json から作る）。
	// Puppet2D 版に戻す時は "Asset/Puppet2D/Ghost/ghost.puppet.json" にし、映す範囲を (0, -6) / 500 にする。
	constexpr const char* kPuppetPath = "Asset/Puppet2D/Ghost/ghost.riv";
	// Rive のアートボードは 1024x1024（キャンバス 1 単位 = 2 ピクセル）。Puppet2D 版と同じ範囲を映す。
	constexpr float kViewCenterX = 0.0f;
	constexpr float kViewCenterY = -12.0f;
	constexpr float kViewSize = 1000.0f;

	// 案内役の気持ち（表情）。
	enum class Mood { Normal, Proud, Happy, Worried, Surprised, Thinking };
	// 案内役の動き（モーション）。
	enum class Action { Appear, Explain, Happy, PointLeft, PointRight, Panic, Complete };

	const char* ExpressionName(Mood mood)
	{
		switch (mood)
		{
		case Mood::Proud: return "proud";
		case Mood::Happy: return "happy";
		case Mood::Worried: return "worried";
		case Mood::Surprised: return "surprised";
		case Mood::Thinking: return "thinking";
		default: return "";
		}
	}

	const char* MotionName(Action action)
	{
		switch (action)
		{
		case Action::Appear: return "appear";
		case Action::Explain: return "nod";
		case Action::Happy: return "happy";
		case Action::PointLeft: return "point_left";
		case Action::PointRight: return "point_right";
		case Action::Panic: return "panic";
		case Action::Complete: return "bye";
		}
		return "";
	}
}

struct ECS::sys_TutorialNavigator::Runtime
{
	std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();

	ECS::World* world = nullptr;
	uint64_t sceneSerial = 0;
	ECS::Entity puppet{};
	float time = 0.0f;

	int lastStep = -1;
	bool lastDone = false;
	float talkUntil = 0.0f;
	float idleTime = 0.0f;      // しゃべり終わってから、何も起きていない秒
	float nextPointAt = 6.0f;
	float pointUntil = 0.0f;    // 指さし中（この時刻まで）
	bool byePlayed = false;
	float completeTime = 0.0f;
	bool panicking = false;
	Mood mood = Mood::Normal;

	void ResetStory()
	{
		lastStep = -1;
		lastDone = false;
		byePlayed = false;
		panicking = false;
		idleTime = 0.0f;
		completeTime = 0.0f;
		mood = Mood::Normal;
	}

	// 案内役のパペットを探す（無ければ作る）。ポインターは毎フレーム取り直す（Storage が動くため）。
	ECS::cmp_Puppet2D* FindPuppet(ECS::World& w, bool create)
	{
		if (auto* c = w.Get<ECS::cmp_Puppet2D>(puppet)) return c;
		puppet = {};
		ECS::cmp_Puppet2D* found = nullptr;
		w.ViewAll<ECS::cmp_Puppet2D>([&](ECS::Entity e, ECS::cmp_Puppet2D& c)
			{
				if (!found && c.role == kRole) { found = &c; puppet = e; }
			});
		if (found || !create) return found;

		puppet = w.Create();
		auto* c = w.Emplace<ECS::cmp_Puppet2D>(puppet);
		if (!c)
		{
			w.Destroy(puppet);
			puppet = {};
			return nullptr;
		}
		c->role = kRole;
		c->puppetPath = kPuppetPath;
		c->viewCenterX = kViewCenterX;
		c->viewCenterY = kViewCenterY;
		c->viewSize = kViewSize;
		c->startVisible = false;
		c->Show(false);
		return c;
	}

	void SetMood(ECS::cmp_Puppet2D& c, Mood next)
	{
		mood = next;
		c.SetExpression(ExpressionName(next));
	}
};

ECS::sys_TutorialNavigator::sys_TutorialNavigator() : m_runtime(std::make_unique<Runtime>()) {}
ECS::sys_TutorialNavigator::~sys_TutorialNavigator() = default;

void ECS::sys_TutorialNavigator::Update(ECS::World& world, float dt)
{
	(void)dt;
	if (world.IsInitializationPass() || !GameMenuUi::IsCurrentSceneWorld(world)) return;
	Runtime& r = *m_runtime;
	const TutorialNavigatorCue& cue = GetTutorialNavigatorCue();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	const bool ours = cue.active && cue.world == &world && cue.sceneSerial == serial;

	// シーンが変わったら、最初からやり直す。
	if (r.world != &world || r.sceneSerial != serial)
	{
		r.world = &world;
		r.sceneSerial = serial;
		r.puppet = {};
		r.ResetStory();
	}

	// 時間停止・巻き戻し中もなめらかに動かすため、実時間で進める。
	const float step = GameMenuUi::RealDeltaSeconds(r.last);

	ECS::cmp_Puppet2D* puppet = r.FindPuppet(world, ours);
	if (!puppet) return;
	ECS::cmp_Puppet2D& c = *puppet;
	if (!ours || !cue.visible)
	{
		c.Show(false);
		if (!ours) return;
	}
	else
	{
		c.Show(true);
	}

	r.time += step;
	if (!cue.visible) return;

	// 枠の中心（sys_Puppet2D が前のフレームで決めた、止まる位置）
	const float screenX = c.runtimeScreenX, screenY = c.runtimeScreenY;

	// ---- 段階が変わった: 出てきて（または、うなずいて）説明をしゃべる ----
	if (cue.step != r.lastStep)
	{
		c.PlayMotion(MotionName(r.lastStep < 0 ? Action::Appear : Action::Explain));
		r.SetMood(c, cue.step == 0 ? Mood::Proud : Mood::Normal);
		r.talkUntil = r.time + std::clamp(static_cast<float>(cue.bodyChars) * 0.075f, 1.2f, 4.8f);
		r.idleTime = 0.0f;
		r.nextPointAt = 5.0f;
		r.lastStep = cue.step;
		r.lastDone = false;
		r.completeTime = 0.0f;
	}

	// ---- やり終えた: 喜ぶ ----
	const bool done = cue.doneTime >= 0.0f;
	if (done && !r.lastDone)
	{
		r.SetMood(c, Mood::Happy);
		c.PlayMotion(MotionName(Action::Happy));
		c.StopMotion(MotionName(Action::Panic));
		r.panicking = false;
		r.talkUntil = r.time + 0.7f; // 「やった！」くらい
		c.Flash(1.0f);
	}
	r.lastDone = done;

	// ---- 完了: 喜んでから見送る ----
	if (cue.complete)
	{
		r.completeTime += step;
		if (r.mood != Mood::Happy) r.SetMood(c, Mood::Happy);
		if (!r.byePlayed && r.completeTime > 1.4f)
		{
			c.PlayMotion(MotionName(Action::Complete));
			r.byePlayed = true;
		}
	}

	// ---- 日なたで消えかけている: 慌てる ----
	const bool danger = !done && !cue.complete && !cue.inShadow && cue.gauge > 0.3f;
	const bool panic = danger && cue.gauge > 0.62f;
	if (!done && !cue.complete)
	{
		if (panic) { if (r.mood != Mood::Surprised) r.SetMood(c, Mood::Surprised); }
		else if (danger) { if (r.mood != Mood::Worried) r.SetMood(c, Mood::Worried); }
		else if (r.mood == Mood::Worried || r.mood == Mood::Surprised || r.mood == Mood::Happy) r.SetMood(c, Mood::Normal);
	}
	if (panic && !r.panicking) { c.PlayMotion(MotionName(Action::Panic)); r.panicking = true; }
	if (!panic && r.panicking) { c.StopMotion(MotionName(Action::Panic)); r.panicking = false; }

	// ---- 進まない時は、行き先を指さす ----
	const bool talking = r.time < r.talkUntil;
	if (!talking && !done && !danger) r.idleTime += step; else r.idleTime = 0.0f;
	const bool pointing = r.time < r.pointUntil;
	if (cue.hasMarker && r.idleTime > r.nextPointAt && !pointing)
	{
		c.PlayMotion(MotionName(cue.markerX >= screenX ? Action::PointRight : Action::PointLeft));
		r.SetMood(c, Mood::Thinking);
		r.pointUntil = r.time + 1.9f;
		r.idleTime = 0.0f;
		r.nextPointAt = 8.0f;
	}
	if (!pointing && r.mood == Mood::Thinking && r.idleTime > 1.0f) r.SetMood(c, Mood::Normal);

	// ---- 口パク ----
	c.SetTalking(talking);

	// ---- 視線 ----
	// しゃべっている間は説明の札（画面の上の中央）を、指さす時と危ない時は行き先・プレイヤーを見る。
	// 何も無い時は指示しない（cmp_Puppet2D の autoLook で、ゆっくり見回す）。
	const auto lookAt = [&](float x, float y, float strength)
		{
			const float dx = x - screenX, dy = y - screenY;
			const float len = (std::max)(std::sqrt(dx * dx + dy * dy), 1.0f);
			c.SetLook(dx / len * strength, dy / len * strength);
		};
	if (danger) lookAt(0.0f, -60.0f, 0.9f);                      // 画面の中央（プレイヤー）
	else if (pointing && cue.hasMarker) lookAt(cue.markerX, cue.markerY, 1.0f);
	else if (talking || done) lookAt(0.0f, 382.0f, 0.75f);       // 説明の札
	else if (cue.hasMarker) lookAt(cue.markerX, cue.markerY, 0.6f);
}

namespace HRGen_sys_TutorialNavigator
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TutorialNavigator);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_TutorialNavigator>(); }
}

void Register_sys_TutorialNavigator(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	// 描画（sys_Puppet2D: 519）より先に、表情・モーションを決めておく。
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TutorialNavigator, 518, &HRGen_sys_TutorialNavigator::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TutorialNavigator::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TutorialNavigator::kTypeKey);
		host.Log(message.c_str());
	}
}
