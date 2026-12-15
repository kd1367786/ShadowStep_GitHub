#include "Application/Benchmark/AppBenchmark.h"
#include "Application/Application.h"

#include "Framework/Runtime/GamePauseState.h"
#include "HotReloadSamplePlugin/Scr/Game/Shared/GameSharedState.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include <ctime>

namespace
{
	std::string GetEnvUtf8(const wchar_t* name)
	{
		wchar_t buf[1024]{};
		const DWORD len = ::GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
		if (len == 0 || len >= std::size(buf)) return {};
		const int bytes = ::WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
		std::string out(static_cast<size_t>(bytes), '\0');
		::WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(), bytes, nullptr, nullptr);
		return out;
	}

	double Percentile(std::vector<double> values, double p)
	{
		if (values.empty()) return 0.0;
		std::sort(values.begin(), values.end());
		const size_t idx = static_cast<size_t>(std::clamp(p, 0.0, 1.0) * static_cast<double>(values.size() - 1));
		return values[idx];
	}
}

// PROJECT1_BENCH=hitch の台本。PROJECT1_BENCH_TOUR の値ごとに1関数。
struct AppBenchmark::TourScripts
{
	using Step = AppBenchmark::TourStep;

	// 台本を組み立てるための小さな道具。label は見出しだけ、press はキー入力。
	struct Builder
	{
		std::vector<Step> steps;
		void Label(const char* text, int wait) { steps.push_back(Step{ text, 0, 0, wait }); }
		void Press(int key, int wait, int hold = 2) { steps.push_back(Step{ nullptr, key, hold, wait }); }
		void Action(int action, int wait) { steps.push_back(Step{ nullptr, action, 0, wait }); }
	};

	static int ToUpperKey(char c)
	{
		return static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(c)));
	}

	// settings: 設定画面で画質・画面の全項目を順に切り替え続けてから、タイトル → ステージで遊ぶ。
	static void Settings(AppBenchmark& bench)
	{
		Builder t;
		t.Label("settings: idle", 240);
		t.Label("graphics tab", 0); t.Press('E', 60);
		t.Label("preset cycle", 0); for (int i = 0; i < 5; ++i) t.Press(VK_LEFT, 120);
		t.Label("upscaling cycle", 0); t.Press(VK_DOWN, 20); for (int i = 0; i < 6; ++i) t.Press(VK_RIGHT, 120);
		t.Label("frame generation", 0); t.Press(VK_DOWN, 20); t.Press(VK_RIGHT, 180); t.Press(VK_LEFT, 180);
		t.Label("shadow cycle", 0); t.Press(VK_DOWN, 20); for (int i = 0; i < 4; ++i) t.Press(VK_LEFT, 90);
		t.Label("ao / gi / fog / rt toggles", 0);
		for (int r = 0; r < 4; ++r) { t.Press(VK_DOWN, 20); t.Press(VK_RIGHT, 120); t.Press(VK_LEFT, 120); }
		t.Label("preset low", 0); for (int i = 0; i < 8; ++i) t.Press(VK_UP, 15);
		for (int i = 0; i < 4; ++i) t.Press(VK_LEFT, 90);
		t.Label("display tab", 0); t.Press('Q', 60);
		t.Label("window mode toggle", 0); t.Press(VK_RIGHT, 240); t.Press(VK_LEFT, 240);
		t.Label("window size", 0); t.Press(VK_DOWN, 20); t.Press(VK_RIGHT, 150); t.Press(VK_RIGHT, 150); t.Press(VK_LEFT, 150); t.Press(VK_LEFT, 150);
		t.Label("frame rate", 0); t.Press(VK_DOWN, 20); for (int i = 0; i < 5; ++i) t.Press(VK_RIGHT, 90);
		t.Label("vsync", 0); t.Press(VK_DOWN, 20); t.Press(VK_LEFT, 120); t.Press(VK_RIGHT, 120);
		t.Label("brightness", 0); t.Press(VK_DOWN, 20); t.Press(VK_LEFT, 40); t.Press(VK_LEFT, 40); t.Press(VK_RIGHT, 40);
		t.Label("settings -> title", 0); t.Press(VK_ESCAPE, 360);
		t.Label("title -> stage select", 0); t.Press(VK_UP, 30); t.Press(VK_RETURN, 420);
		t.Label("stage select -> stage", 0); t.Press(VK_LEFT, 60); t.Press(VK_RETURN, 1000);
		t.Label("stage: play", 0); t.Press('W', 20, 120); t.Press('D', 20, 60);
		t.Press(VK_SPACE, 60); t.Press('A', 60, 90);
		t.Label("end", 60);
		bench.steps = std::move(t.steps);
	}

	// idle: 開始シーンで何もせず待ち、フレーム時間だけを測る（画質・フレーム生成の比較用）。
	static void Idle(AppBenchmark& bench)
	{
		bench.steps = { Step{ "idle", 0, 0, 900 }, Step{ "end", 0, 0, 10 } };
	}

	// gameover: ステージへ入る道 (下の EnterStageForGameOver) → ゲームオーバー → リトライを2周して、演出中のカクつきを測る。
	// key = kTourForceGameOver の手順で GameSharedState::RequestDebugPlayerGameOver() を呼ぶ。
	static void GameOver(AppBenchmark& bench)
	{
		Builder t;
		EnterStageForGameOver(bench, t);
		t.Label("stage: move", 0); t.Press('W', 30, 60);
		// PROJECT1_BENCH_GAMEOVER_PREKEY（例: "E"）: 死ぬ直前にそのキーを押す。時間操作の途中で死んだ時のリトライを確かめる。
		const std::string preKey = GetEnvUtf8(L"PROJECT1_BENCH_GAMEOVER_PREKEY");
		for (int round = 0; round < 2; ++round)
		{
			const bool first = round == 0;
			if (!preKey.empty())
			{
				t.Label(first ? "time op before gameover #1" : "time op before gameover #2", 0);
				t.Press(ToUpperKey(preKey[0]), 40);
			}
			t.Label(first ? "gameover #1 (dissolve -> reload)" : "gameover #2 (dissolve -> reload)", 0);
			t.Action(AppBenchmark::kTourForceGameOver, 260);
			t.Label(first ? "retry #1 (card -> reveal)" : "retry #2 (card -> reveal)", 360);
			t.Label("retry: move", 0); t.Press('W', 30, 60);
		}
		t.Label("end", 30);
		bench.steps = std::move(t.steps);
	}

	// PROJECT1_BENCH_SCENE（例: Data/Stage/scn_Stage1-1.json, SCENE_ID=2）があれば、タイトルを飛ばしてそのステージから始める。
	static void EnterStageForGameOver(AppBenchmark& bench, Builder& t)
	{
		if (GetEnvUtf8(L"PROJECT1_BENCH_SCENE").empty())
		{
			t.Label("title: idle (warmup)", 720);
			t.Label("title: press any button", 0); t.Press(VK_RETURN, 90);
			t.Label("title: start", 0); t.Press(VK_UP, 30); t.Press(VK_RETURN, 360);
			t.Label("stage select -> stage (intro)", 0); t.Press(VK_RETURN, 1000);
			return;
		}
		// 本番と同じく、起動時の先読み（タイトルが待つ分）を済ませてから、演出つきの切り替えでステージへ入る。
		// PROJECT1_BENCH_EDITOR_PLAY=1: エディタでステージを開いて F5 で Play した時と同じく、
		// Edit でステージを読み込んでから Play を始める。
		const bool editorPlay = GetEnvUtf8(L"PROJECT1_BENCH_EDITOR_PLAY") == "1";
		bench.deferSceneLoad = !editorPlay;
		t.Label(editorPlay ? "editor F5 play (intro)" : "title: idle (warmup)", 1200);
		if (editorPlay) return;
		if (GetEnvUtf8(L"PROJECT1_BENCH_VIA_STAGESELECT") == "1")
		{
			// PROJECT1_BENCH_SCENE をステージセレクトにして、本番と同じドーム演出つきの遷移でステージへ入る。
			t.Label("stage select", 0);
			t.Action(AppBenchmark::kTourLoadBenchScene, 360);
			// PROJECT1_BENCH_STAGESELECT_KEYS（例: "EEQ"）: ステージを決める前に、ステージセレクトでそのキーを順に押す。
			for (const char c : GetEnvUtf8(L"PROJECT1_BENCH_STAGESELECT_KEYS"))
			{
				t.Label("stage select: key", 0);
				t.Press(ToUpperKey(c), 120);
			}
			t.Label("stage select -> stage (intro)", 0); t.Press(VK_RETURN, 1200);
			return;
		}
		t.Label("stage (intro)", 0);
		t.Action(AppBenchmark::kTourLoadBenchScene, 1000);
	}

	// growth: PROJECT1_BENCH_SCENE のステージで、開始演出の後にPlayerを PROJECT1_BENCH_TELEPORT（"x,y,z"）へ置き、
	// そのまま時間を流す。成長床のように時刻で動くギミックへ乗せて、運ばれるか・日陰で消えないかを確かめる。
	static void Growth(AppBenchmark& bench)
	{
		bench.deferSceneLoad = true;
		bench.steps = {
			Step{ "title: idle (warmup)", 0, 0, 900 },
			Step{ "stage (intro)", AppBenchmark::kTourLoadBenchScene, 0, 520 },
			Step{ "on gimmick: time passes", AppBenchmark::kTourTeleportPlayer, 0, 2700 },
			Step{ "end", 0, 0, 30 },
		};
	}

	// ffretry: ステージセレクトから入り、開始演出の後に加速（E）を2秒 → ゲームオーバー → リトライ後も同じく加速を2秒。
	// 初回とリトライで、時計と木の進み方が同じかを PROJECT1_BENCH_PROBE=TreeGrowth/ で比べる。
	// PROJECT1_BENCH_SCENE はステージセレクト（SCENE_ID=1）、行き先は PROJECT1_BENCH_STAGESELECT_TARGET。
	static void FastForwardRetry(AppBenchmark& bench)
	{
		bench.deferSceneLoad = true;
		bench.steps = {
			Step{ "title: idle (warmup)", 0, 0, 1200 },
			Step{ "stage select", AppBenchmark::kTourLoadBenchScene, 0, 360 },
			Step{ "first: enter + intro", VK_RETURN, 2, 1050 },
			Step{ "first: fast forward", 'E', 3, 120 },
			Step{ "first: normal", 'E', 3, 120 },
			Step{ "gameover", AppBenchmark::kTourForceGameOver, 0, 700 },
			Step{ "retry: fast forward", 'E', 3, 120 },
			Step{ "retry: normal", 'E', 3, 120 },
			Step{ "end", 0, 0, 30 },
		};
	}

	// f5retry: エディタでステージを開いて F5（PROJECT1_BENCH_EDITOR_PLAY=1 と一緒に使う）→ しばらく遊ぶ →
	// Stop → もう一度 F5 → ゲームオーバー → リトライ。2回目の F5 とリトライで時計と木が同じかを見る。
	static void F5Retry(AppBenchmark& bench)
	{
		bench.steps = {
			Step{ "F5 #1 (intro + play)", 0, 0, 900 },
			Step{ "stop", AppBenchmark::kTourStopPlay, 0, 180 },
			Step{ "F5 #2 (intro + play)", AppBenchmark::kTourStartPlay, 0, 800 },
			Step{ "gameover", AppBenchmark::kTourForceGameOver, 0, 700 },
			Step{ "retry: play", 0, 0, 400 },
			Step{ "end", 0, 0, 30 },
		};
	}

	// f5ops: エディタで F5（PROJECT1_BENCH_EDITOR_PLAY=1）→ 加速（E）・巻き戻し（Q）→ ゲームオーバー →
	// リトライ後にも加速・巻き戻し。能力はセーブデータのまま（解放しない）。
	static void F5TimeOps(AppBenchmark& bench)
	{
		bench.steps = {
			Step{ "F5: intro", 0, 0, 560 },
			Step{ "F5: play", 0, 0, 60 },
			Step{ "F5: fast forward (E)", 'E', 3, 90 },
			Step{ "F5: stop ff (E)", 'E', 3, 60 },
			Step{ "F5: rewind (Q)", 'Q', 3, 90 },
			Step{ "F5: stop rewind (Q)", 'Q', 3, 60 },
			Step{ "gameover", AppBenchmark::kTourForceGameOver, 0, 500 },
			Step{ "retry: play", 0, 0, 60 },
			Step{ "retry: fast forward (E)", 'E', 3, 90 },
			Step{ "retry: stop ff (E)", 'E', 3, 60 },
			Step{ "retry: rewind (Q)", 'Q', 3, 90 },
			Step{ "retry: stop rewind (Q)", 'Q', 3, 60 },
			Step{ "end", 0, 0, 30 },
		};
	}

	// timeops: 自動加速（E）と自動巻き戻し（Q）を何度か切り替える。
	// 成長する木の姿が時計の時刻からずれないかを PROJECT1_BENCH_PROBE=TreeGrowth/ で見る。
	static void TimeOps(AppBenchmark& bench)
	{
		bench.deferSceneLoad = true;
		std::vector<Step> st;
		st.push_back(Step{ "title: idle (warmup)", 0, 0, 900 });
		st.push_back(Step{ "stage (intro)", AppBenchmark::kTourLoadBenchScene, 0, 700 });
		// PROJECT1_BENCH_TELEPORT があれば、開始演出の後に Player をそこへ置く（時の風車の影の中など）。
		if (!GetEnvUtf8(L"PROJECT1_BENCH_TELEPORT").empty())
			st.push_back(Step{ "teleport", AppBenchmark::kTourTeleportPlayer, 0, 120 });
		for (int round = 0; round < 3; ++round)
		{
			st.push_back(Step{ "fast forward (E)", 'E', 3, 180 });
			st.push_back(Step{ "stop fast forward (E)", 'E', 3, 120 });
			st.push_back(Step{ "rewind (Q)", 'Q', 3, 150 });
			st.push_back(Step{ "stop rewind (Q)", 'Q', 3, 120 });
		}
		st.push_back(Step{ "normal time", 0, 0, 300 });
		st.push_back(Step{ "end", 0, 0, 30 });
		bench.steps = std::move(st);
	}

	// route: ステージへ入り、開始演出の後に PROJECT1_BENCH_ROUTE の道順を自動操縦で進める
	// （最長 PROJECT1_BENCH_ROUTE_SECONDS 秒、既定 180）。
	static void Route(AppBenchmark& bench)
	{
		bench.deferSceneLoad = true;
		const std::string sec = GetEnvUtf8(L"PROJECT1_BENCH_ROUTE_SECONDS");
		const int frames = (sec.empty() ? 180 : std::clamp(std::atoi(sec.c_str()), 10, 3600)) * 60;
		bench.steps = {
			Step{ "title: idle (warmup)", 0, 0, 600 },
			Step{ "stage (intro)", AppBenchmark::kTourLoadBenchScene, 0, 60 },
			Step{ "autopilot", AppBenchmark::kTourAutopilot, 0, frames },
			Step{ "after route", 0, 0, 240 },
			Step{ "end", 0, 0, 30 },
		};
	}

	// idleplay: ステージへ入ったら何もせず待つ。日向で倒れる → リトライ を自然に何度も繰り返させ、
	// リトライ後に固まらないか（読み込み直しが止まらない / 開始直後に倒れる）を PROJECT1_BENCH_PROBE=Event/ で追う。
	static void IdlePlay(AppBenchmark& bench)
	{
		bench.deferSceneLoad = true;
		// PROJECT1_BENCH_IDLE_FRAMES: 待つフレーム数（既定 5400）。
		int idleFrames = 5400;
		if (const std::string fr = GetEnvUtf8(L"PROJECT1_BENCH_IDLE_FRAMES"); !fr.empty())
			idleFrames = std::clamp(std::atoi(fr.c_str()), 1, 100000);

		const bool teleport = !GetEnvUtf8(L"PROJECT1_BENCH_TELEPORT").empty();
		std::vector<Step> st;
		st.push_back(Step{ "title: idle (warmup)", 0, 0, 900 });
		st.push_back(Step{ "stage (intro)", AppBenchmark::kTourLoadBenchScene, 0, teleport ? 120 : 520 });
		// PROJECT1_BENCH_TELEPORT があれば、読み込みの少し後に Player をそこへ置いてから待つ（チュートリアルで日なたに立たせるなど）。
		if (teleport)
		{
			st.push_back(Step{ "teleport", AppBenchmark::kTourTeleportPlayer, 0, 400 });
			// _TELEPORT2 / _TELEPORT3 があれば、続けてそこへも置く（影の判定を何か所かまとめて見る）。
			// _TELEPORT3 は _TELEPORT2 の有無に関わらず、元の手順と同じく 5 番目の位置へ入る。
			const bool teleport2 = !GetEnvUtf8(L"PROJECT1_BENCH_TELEPORT2").empty();
			const bool teleport3 = !GetEnvUtf8(L"PROJECT1_BENCH_TELEPORT3").empty();
			if (teleport2) st.push_back(Step{ "teleport 2", AppBenchmark::kTourTeleportPlayer, 0, 400 });
			if (teleport3 && teleport2) st.push_back(Step{ "teleport 3", AppBenchmark::kTourTeleportPlayer, 0, 400 });
			st.push_back(Step{ "idle play (natural deaths)", 0, 0, idleFrames });
			if (teleport3 && !teleport2) st.push_back(Step{ "teleport 3", AppBenchmark::kTourTeleportPlayer, 0, 400 });
		}
		else
		{
			st.push_back(Step{ "idle play (natural deaths)", 0, 0, idleFrames });
		}
		st.push_back(Step{ "end", 0, 0, 30 });
		bench.steps = std::move(st);
	}

	// chain: 開始演出の後、PROJECT1_BENCH_TELEPORT（鍵の位置）→ _TELEPORT2（鎖の前）→ _TELEPORT3 の順に Player を置く。
	// 鍵を拾って鎖を外し、その後ギミックが動くかを PROJECT1_BENCH_PROBE で記録する。
	static void Chain(AppBenchmark& bench)
	{
		bench.deferSceneLoad = true;
		bench.steps = {
			Step{ "title: idle (warmup)", 0, 0, 900 },
			Step{ "stage (intro)", AppBenchmark::kTourLoadBenchScene, 0, 520 },
			Step{ "pick up key", AppBenchmark::kTourTeleportPlayer, 0, 120 },
			Step{ "at chain", AppBenchmark::kTourTeleportPlayer, 0, 600 },
			Step{ "after unlock", AppBenchmark::kTourTeleportPlayer, 0, 900 },
			Step{ "end", 0, 0, 30 },
		};
	}

	// stageselect: ステージセレクトだけを操作する短い台本（PROJECT1_BENCH_SCENE で開始シーンを指定）。
	static void StageSelect(AppBenchmark& bench)
	{
		bench.steps = {
			Step{ "stage select: idle", 0, 0, 240 },
			Step{ "stage select: right", VK_RIGHT, 2, 90 },
			Step{ "stage select: world next", 'E', 2, 150 },
			Step{ "stage select: right", VK_RIGHT, 2, 90 },
			Step{ "stage select: world next", 'E', 2, 150 },
			Step{ "stage select: world prev", 'Q', 2, 150 },
			Step{ "end", 0, 0, 60 },
		};
	}

	// 名前に合う台本で bench.steps を置き換える。合わなければ既定の巡回台本 (BuildTourSteps) のまま。
	static void Apply(AppBenchmark& bench, const std::string& name)
	{
		using ScriptFn = void (*)(AppBenchmark&);
		static const std::pair<const char*, ScriptFn> kScripts[] = {
			{ "settings", &Settings }, { "idle", &Idle }, { "gameover", &GameOver }, { "growth", &Growth },
			{ "ffretry", &FastForwardRetry }, { "f5retry", &F5Retry }, { "f5ops", &F5TimeOps }, { "timeops", &TimeOps },
			{ "route", &Route }, { "idleplay", &IdlePlay }, { "chain", &Chain }, { "stageselect", &StageSelect },
		};
		for (const auto& [scriptName, build] : kScripts)
		{
			if (name == scriptName)
			{
				build(bench);
				return;
			}
		}
	}
};

std::shared_ptr<AppBenchmark> AppBenchmark::CreateFromEnvironment()
{
	const std::string enabled = GetEnvUtf8(L"PROJECT1_BENCH");
	if (enabled.empty() || enabled == "0")
		return nullptr;

	auto bench = std::make_shared<AppBenchmark>();
	// PROJECT1_BENCH=load: シーンを読んで Play を始めるだけ（計測も終了もしない）。演出の確認・撮影用。
	bench->loadOnly = (enabled == "load");
	// PROJECT1_BENCH=hitch: 自動で遊んで回り、固まったフレームの内訳を書き出して終了する。
	// PROJECT1_BENCH_TOUR で台本を選ぶ (TourScripts)。
	bench->tour = (enabled == "hitch");
	if (bench->tour)
	{
		bench->steps = AppBenchmark::BuildTourSteps();
		TourScripts::Apply(*bench, GetEnvUtf8(L"PROJECT1_BENCH_TOUR"));
		// PROJECT1_BENCH_SUN_PAUSED=1: 太陽の時刻だけ止める（早送りしても影が動かないので、影の中に立ち続けられる）。どの台本でも使える。
		if (GetEnvUtf8(L"PROJECT1_BENCH_SUN_PAUSED") == "1")
			GamePauseState::SetDebugSunTimePaused(true);
	}

	bench->scenePath = GetEnvUtf8(L"PROJECT1_BENCH_SCENE");
	const std::string idText = GetEnvUtf8(L"PROJECT1_BENCH_SCENE_ID");
	if (!idText.empty())
		bench->sceneId = static_cast<SceneId>(std::stoul(idText));

	bench->configs = {
		{ "FSR3 OFF  (native 1.00)",        false, 1.0f,        true,  true },
		{ "FSR3 Quality     (0.67)",        true,  1.0f / 1.5f, true,  false },
		{ "FSR3 Balanced    (0.59)",        true,  1.0f / 1.7f, true,  false },
		{ "FSR3 Performance (0.50)",        true,  0.5f,        true,  false },
		{ "FSR3 Quality + Jobs OFF (0.67)", true,  1.0f / 1.5f, false, true },
	};

	Debug::Logger::Instance().Info("Bench", "Benchmark mode enabled (scene=%s)",
		bench->scenePath.empty() ? "<startup>" : bench->scenePath.c_str());
	return bench;
}

bool AppBenchmark::Update(Application& app)
{
	if (tour) return UpdateTour(app);

	// 計測中は FPS 上限と VSync を外して、素の処理時間を見る（load は演出確認用なので設定どおりにする）。
	if (!loadOnly) app.m_framePacingMode = FramePacingMode::Unlimited;

	if (!sceneReady)
	{
		UpdateStartupWait(app);
		return false;
	}
	if (loadOnly) return false;
	if (configIndex >= configs.size()) return true;

	const Config& cfg = configs[configIndex];

	// --- 設定の切り替え ---
	if (phaseFrame == 0)
	{
		app.m_renderer.SetFSR3Enabled(cfg.fsr3);
		app.m_renderer.SetRenderScaleAndRecreate(cfg.renderScale);
		JobSystem::Instance().SetEnabled(cfg.jobs);
		accum = {};
	}

	// --- 計測 ---（前フレームの結果を集計する）
	if (phaseFrame == kWarmupFrames)
	{
		Debug::CpuScopeProfiler::Reset();
		Debug::CpuScopeProfiler::SetEnabled(cfg.cpuBreakdown);
	}
	if (phaseFrame > kWarmupFrames) AccumulateFrameSample(app);

	++phaseFrame;
	if (phaseFrame <= kWarmupFrames + kMeasureFrames) return false;

	WriteConfigResult(app, cfg);
	++configIndex;
	phaseFrame = 0;
	if (configIndex < configs.size()) return false;

	// --- 全部終わったら保存して終了 ---
	JobSystem::Instance().SetEnabled(true);
	SaveReport();
	return true;
}

// 起動直後のロードが落ち着くまで待ち、計測するシーンを開いて Play を始める。準備ができたら見出しを書く。
void AppBenchmark::UpdateStartupWait(Application& app)
{
	++startupFrames;
	if (startupFrames == kStartupWaitFrames)
	{
		if (!scenePath.empty())
		{
			const auto t0 = std::chrono::steady_clock::now();
			SceneManager::Instance().ChangeSceneImmediateWithJson(sceneId, scenePath);
			sceneLoadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		}
		ImGuiManager::Instance().StartPlayMode();
		ImGuiManager::Instance().SetEditorUiVisible(false);
	}
	if (startupFrames < kStartupWaitFrames + kSceneSettleFrames || SceneManager::Instance().IsSwitching()) return;

	sceneReady = true;
	phaseFrame = 0;
	// GPU タイムスタンプは既定で無効なので、計測中だけ有効にする。
	Dx12Device::Instance().GetGpuProfiler().SetEnabled(true);

	const auto& dev = Dx12Device::Instance();
	report << "Project1 benchmark\n";
	report << "scene: " << (scenePath.empty() ? std::string("<startup scene>") : scenePath) << "\n";
	report << "output: " << app.m_width << "x" << app.m_height
		<< "  HDR10=" << (dev.IsHDR10OutputEnabled() ? 1 : 0)
		<< "  job workers=" << JobSystem::Instance().GetWorkerCount() << "\n";
#if defined(_DEBUG)
	report << "build: _DEBUG defined (unoptimized CRT); absolute numbers are pessimistic\n";
#endif
	char timing[160];
	std::snprintf(timing, sizeof(timing), "startup (Application::Init): %.1f ms   bench scene load: %.1f ms\n",
		app.m_startupTotalMs, sceneLoadMs);
	report << timing;
	report << "frames per config: warmup " << kWarmupFrames << ", measured " << kMeasureFrames << "\n\n";
}

// 前フレームの CPU/GPU の時間を足し込む。
void AppBenchmark::AccumulateFrameSample(const Application& app)
{
	const auto& p = app.m_lastCpuFrameProfile;
	accum.frameMs.push_back(FpsCounter::Instance().GetRawDeltaSeconds() * 1000.0);
	accum.sceneUpdateMs += p.sceneUpdateMs;
	accum.sceneDrawMs += p.sceneDrawMs;
	accum.physicsMs += p.physicsStepMs;
	accum.motionVectorMs += p.motionVectorMs;
	accum.gpuTotalMs += p.gpuTotalMs;
	accum.fenceWaitMs += p.fenceWaitMs;
	accum.latencyWaitMs += p.dxgiFrameLatencyWaitMs;
	accum.presentMs += p.presentMs;
	for (const auto& s : Dx12Device::Instance().GetGpuProfiler().GetLastResults()) accum.gpuSections[s.name] += s.ms;
	++accum.samples;
}

// 1 設定ぶんの平均・p95・内訳を書く。
void AppBenchmark::WriteConfigResult(Application& app, const Config& cfg)
{
	const auto& a = accum;
	const double n = (std::max)(1.0, static_cast<double>(a.samples));
	double avgFrame = 0.0;
	for (double v : a.frameMs) avgFrame += v;
	avgFrame /= n;

	char line[512];
	std::snprintf(line, sizeof(line),
		"[%s] internal=%ux%u  upscaling=%s\n"
		"  frame avg %.2f ms (%.1f fps)  p95 %.2f ms\n"
		"  CPU: sceneUpdate %.2f  physics %.2f  sceneDraw %.2f  motionVec %.2f ms\n"
		"  CPU waits: GPU fence %.2f  DXGI latency %.2f  Present %.2f ms  -> main thread busy ~%.2f ms\n"
		"  GPU: FrameRender %.2f ms\n",
		cfg.label.c_str(), app.m_renderer.GetInternalWidth(), app.m_renderer.GetInternalHeight(), app.m_renderer.IsFsr3PassActive() ? "yes" : "no",
		avgFrame, avgFrame > 0.0 ? 1000.0 / avgFrame : 0.0, Percentile(a.frameMs, 0.95),
		a.sceneUpdateMs / n, a.physicsMs / n, a.sceneDrawMs / n, a.motionVectorMs / n,
		a.fenceWaitMs / n, a.latencyWaitMs / n, a.presentMs / n,
		avgFrame - (a.fenceWaitMs + a.latencyWaitMs + a.presentMs) / n,
		a.gpuTotalMs / n);
	report << line;

	// 重い順に最大16区間 (全体の FrameRender は上で出しているので除く)。
	std::vector<std::pair<std::string, double>> sections(a.gpuSections.begin(), a.gpuSections.end());
	std::sort(sections.begin(), sections.end(), [](const auto& l, const auto& r) { return l.second > r.second; });
	report << "  GPU sections:";
	int shown = 0;
	for (const auto& [name, total] : sections)
	{
		if (name == "FrameRender") continue;
		if (shown++ >= 16) break;
		std::snprintf(line, sizeof(line), " %s=%.2f", name.c_str(), total / n);
		report << line;
	}
	report << "\n";
	if (cfg.cpuBreakdown)
	{
		Debug::CpuScopeProfiler::SetEnabled(false);
		report << "  CPU scopes (main thread, top 80):\n";
		report << Debug::CpuScopeProfiler::BuildReport(a.samples, 80);
	}
	report << "\n";
}

// AssetCache/Benchmark/bench_日時.txt へ保存し、デバッガ出力にも流す。
void AppBenchmark::SaveReport()
{
	std::error_code ec;
	std::filesystem::create_directories("AssetCache/Benchmark", ec);
	const std::time_t now = std::time(nullptr);
	std::tm tmNow{};
	localtime_s(&tmNow, &now);
	char fileName[128];
	std::strftime(fileName, sizeof(fileName), "AssetCache/Benchmark/bench_%Y%m%d_%H%M%S.txt", &tmNow);
	const std::string text = report.str();
	std::ofstream(fileName, std::ios::binary) << text;
	OutputDebugStringA(text.c_str());
	Debug::Logger::Instance().Info("Bench", "Benchmark finished: %s", fileName);
}

// =====================================================================
// 巡回モード
// =====================================================================
std::vector<AppBenchmark::TourStep> AppBenchmark::BuildTourSteps()
{
	{
		std::vector<TourStep> steps;
		auto label = [&](const char* text, int wait) { steps.push_back({ text, 0, 0, wait }); };
		auto press = [&](int key, int wait, int hold = 2) { steps.push_back({ nullptr, key, hold, wait }); };

		label("title: idle (warmup)", 720);
		label("title: press any button", 0);   press(VK_RETURN, 90);
		label("title: select settings", 0);    press(VK_DOWN, 30);
		label("title -> settings scene", 0);   press(VK_RETURN, 240);
		label("settings: switch tabs", 0);
		for (int i = 0; i < 5; ++i) press('E', 45);
		label("settings: move rows", 0);
		for (int i = 0; i < 6; ++i) press(VK_DOWN, 20);
		for (int i = 0; i < 4; ++i) press('Q', 45);
		label("settings -> title", 0);         press(VK_ESCAPE, 240);
		label("title: start", 0);              press(VK_UP, 30); press(VK_RETURN, 360);
		label("stage select: browse", 0);      press(VK_RIGHT, 50); press(VK_LEFT, 50);
		label("stage select -> stage 1-1 (intro)", 0); press(VK_RETURN, 1000);
		label("stage: move", 0);
		press('W', 20, 90); press('D', 20, 60); press(VK_SPACE, 40); press('A', 20, 60); press('S', 30, 40);
		label("stage: pause", 0);              press(VK_ESCAPE, 60);
		for (int i = 0; i < 3; ++i) press(VK_DOWN, 15);
		label("stage: settings overlay", 0);   press(VK_RETURN, 90);
		for (int i = 0; i < 5; ++i) press('E', 45);
		label("stage: close settings / resume", 0); press(VK_ESCAPE, 60); press(VK_ESCAPE, 60);
		label("stage: move again", 0);         press('W', 60, 120); press(VK_SPACE, 60);
		label("stage: pause -> title", 0);     press(VK_ESCAPE, 60);
		for (int i = 0; i < 4; ++i) press(VK_DOWN, 15);
		press(VK_RETURN, 30); press(VK_LEFT, 20); press(VK_RETURN, 360);
		label("end", 30);
		return steps;
	}
}

void AppBenchmark::LogAutopilotEvent(const char* what, const AutopilotCmd* cmd)
{
	const GameSharedState::DebugPlayerState ps = GameSharedState::GetDebugPlayerState();
	char line[512];
	std::snprintf(line, sizeof(line), "[autopilot] frame %llu  hour %.2f  pos (%.2f, %.2f, %.2f)  gauge %.2f %s  %s  %s\n",
		static_cast<unsigned long long>(tourFrame), autopilot.clock, ps.x, ps.y, ps.z, ps.gauge, ps.shadow ? "shade" : "SUN",
		what, cmd ? cmd->text.c_str() : "");
	events.push_back(line);
}

// 自動操縦を終える。歩きを止めて理由を残す。
bool AppBenchmark::FinishAutopilot(const char* why, const AutopilotCmd* cmd, bool success)
{
	GameSharedState::SetDebugAutopilotMove(false, 0.0f, 0.0f);
	LogAutopilotEvent(why, cmd);
	autopilot.finished = true;
	autopilot.success = success;
	return true;
}

// PROJECT1_BENCH_ROUTE の道順ファイル ("go x z [tol]" など1行1命令、# 以降はコメント) を読む。
void AppBenchmark::LoadAutopilotRoute()
{
	Autopilot& ap = autopilot;
	ap.loaded = true;
	const std::string path = GetEnvUtf8(L"PROJECT1_BENCH_ROUTE");
	std::ifstream f(std::filesystem::path(std::u8string(path.begin(), path.end())));
	std::string s;
	int lineNo = 0;
	while (std::getline(f, s))
	{
		++lineNo;
		if (const size_t hash = s.find('#'); hash != std::string::npos) s.resize(hash);
		while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
		std::istringstream in(s);
		AutopilotCmd cmd;
		if (!(in >> cmd.op)) continue;
		in >> cmd.a >> cmd.b >> cmd.c;
		cmd.line = lineNo;
		cmd.text = s;
		ap.cmds.push_back(cmd);
	}
	char head[512];
	std::snprintf(head, sizeof(head), "[autopilot] route %s : %zu commands\n", path.c_str(), ap.cmds.size());
	events.push_back(head);
	if (ap.cmds.empty()) ap.finished = true;
}

// 時刻を続けて数え (日またぎ・巻き戻しも)、時間操作キーの押下と早送り/巻き戻しの自動停止を進める。
void AppBenchmark::UpdateAutopilotTime()
{
	Autopilot& ap = autopilot;
	const float hour = GamePauseState::GetTimeOfDayHour();
	if (ap.lastHour < 0.0f)
	{
		ap.clock = hour;
	}
	else
	{
		float d = hour - ap.lastHour;
		if (d > 12.0f) d -= 24.0f;
		if (d < -12.0f) d += 24.0f;
		ap.clock += d;
	}
	ap.lastHour = hour;

	// 時間操作のキーは数フレーム押して離す（切り替え式）。
	if (ap.timeKey != 0)
	{
		C_Key::GetInstance().SetInjectedKey(ap.timeKey, ap.timeKeyFrames < 3);
		if (++ap.timeKeyFrames >= 5) { C_Key::GetInstance().SetInjectedKey(ap.timeKey, false); ap.timeKey = 0; }
	}
}

// 早送り / 巻き戻しの自動停止（ffon 時 / rwon 時）。
void AppBenchmark::UpdateAutopilotAutoStop()
{
	Autopilot& ap = autopilot;
	if (ap.autoStopMode == 0) return;
	const bool forward = ap.autoStopMode == 1;
	const bool running = forward ? GamePauseState::IsTimeFastForwarding() : GamePauseState::IsTimeRewinding();
	const bool reached = forward ? ap.clock >= ap.autoStopHour : ap.clock <= ap.autoStopHour;
	if (!running && ap.timeKey == 0 && ap.timeOpRunning)
	{
		ap.autoStopMode = 0;
	}
	else if (running && reached && ap.timeKey == 0)
	{
		PressAutopilotTimeKey(forward);
		LogAutopilotEvent("auto stop time op", nullptr);
		ap.autoStopMode = 0;
	}
}

void AppBenchmark::PressAutopilotTimeKey(bool forward)
{
	autopilot.timeKey = forward ? 'E' : 'Q';
	autopilot.timeKeyFrames = 0;
}

bool AppBenchmark::UpdateAutopilot()
{
	Autopilot& ap = autopilot;
	if (!ap.loaded) LoadAutopilotRoute();
	if (ap.finished) return true;

	const GameSharedState::DebugPlayerState ps = GameSharedState::GetDebugPlayerState();
	UpdateAutopilotTime();
	const AutopilotCmd* currentCmd = ap.index < ap.cmds.size() ? &ap.cmds[ap.index] : nullptr;
	if (ps.valid && ps.gameOver && ap.startDelayFrames >= 20) return FinishAutopilot("FAILED: game over (sun)", currentCmd, false);
	UpdateAutopilotAutoStop();

	// 開始演出の間は待つ（操作できるようになってから少し置く）。
	if (!ps.valid || !GameSharedState::IsTimeManipulationInputAllowed())
	{
		ap.startDelayFrames = 0;
		return false;
	}
	if (ap.startDelayFrames < 20)
	{
		++ap.startDelayFrames;
		return false;
	}
	if (ps.goal) return FinishAutopilot("GOAL reached", currentCmd, true);
	if (!currentCmd) return FinishAutopilot("route ended (goal not reached)", nullptr, false);

	// PROJECT1_BENCH_ROUTE_TRACE=1: 10フレームごとに位置・日なたゲージ・影かを記録する（どこで日に当たったかを見る）
	static const bool trace = GetEnvUtf8(L"PROJECT1_BENCH_ROUTE_TRACE") == "1";
	if (trace && (tourFrame % 10) == 0)
	{
		char line[200];
		std::snprintf(line, sizeof(line), "[trace] %.2f h  (%.1f, %.1f, %.1f)  gauge %.2f %s\n", ap.clock, ps.x, ps.y, ps.z, ps.gauge, ps.shadow ? "shade" : "SUN");
		events.push_back(line);
	}

	AutopilotCmd& cmd = ap.cmds[ap.index];
	if (!ap.cmdStarted)
	{
		ap.cmdStarted = true;
		ap.cmdFrames = 0;
		ap.progressX = ps.x;
		ap.progressZ = ps.z;
		ap.noProgressFrames = 0;
		ap.timeOpRunning = false;
		LogAutopilotEvent("begin", &cmd);
	}
	++ap.cmdFrames;

	const char* failure = nullptr;
	if (!StepAutopilotCommand(cmd, ps, failure))
	{
		if (failure) return FinishAutopilot(failure, &cmd, false);
		return false;
	}
	LogAutopilotEvent("done", &cmd);
	++ap.index;
	ap.cmdStarted = false;
	return false;
}

// 命令を1フレーム進める。終わったら true、失敗したら false で failure に理由を入れる。
bool AppBenchmark::StepAutopilotCommand(const AutopilotCmd& cmd, const GameSharedState::DebugPlayerState& ps, const char*& failure)
{
	Autopilot& ap = autopilot;
	const auto timeout = [&](int frames, const char* why)
	{
		if (ap.cmdFrames > frames) failure = why;
		return false;
	};
	// 歩かずにその場で待つ (go 以外の命令の既定)。
	const auto standStill = []() { GameSharedState::SetDebugAutopilotMove(true, 0.0f, 0.0f); };

	if (cmd.op == "go")
	{
		const float tol = cmd.c > 0.0f ? cmd.c : 0.3f;
		const float dx = cmd.a - ps.x, dz = cmd.b - ps.z;
		const float dist = std::sqrt(dx * dx + dz * dz);
		if (dist <= tol)
		{
			standStill();
			return true;
		}
		// 近づいたら少しゆっくり（行き過ぎない）
		const float scale = std::clamp(dist / 0.6f, 0.35f, 1.0f);
		GameSharedState::SetDebugAutopilotMove(true, dx / dist * scale, dz / dist * scale);
		const float mx = ps.x - ap.progressX, mz = ps.z - ap.progressZ;
		if (mx * mx + mz * mz > 0.25f * 0.25f)
		{
			ap.progressX = ps.x;
			ap.progressZ = ps.z;
			ap.noProgressFrames = 0;
		}
		else if (++ap.noProgressFrames > 150)
		{
			failure = "FAILED: stuck (cannot reach)";
		}
		return false;
	}
	if (cmd.op == "jump")
	{
		GameSharedState::RequestDebugPlayerJump();
		return true;
	}
	if (cmd.op == "wait")
	{
		standStill();
		return ap.cmdFrames >= static_cast<int>(cmd.a * 60.0f);
	}
	if (cmd.op == "until" || cmd.op == "untilback")
	{
		standStill();
		const bool done = cmd.op == "until" ? ap.clock >= cmd.a - 0.02 : ap.clock <= cmd.a + 0.02;
		return done || timeout(60 * 120, "FAILED: until timeout");
	}
	if (cmd.op == "ffon" || cmd.op == "rwon" || cmd.op == "ffoff" || cmd.op == "rwoff")
	{
		// 切り替えだけ。歩きは止めない（直前の go の向きは go が終わった時点で 0 になっている）。
		const bool forward = cmd.op[0] == 'f';
		const bool wantOn = cmd.op.size() == 4;
		const bool running = forward ? GamePauseState::IsTimeFastForwarding() : GamePauseState::IsTimeRewinding();
		if (running == wantOn)
		{
			if (wantOn && cmd.a > 0.0f)
			{
				ap.autoStopMode = forward ? 1 : 2;
				ap.autoStopHour = cmd.a;
				ap.timeOpRunning = true;
			}
			if (!wantOn) ap.autoStopMode = 0;
			return true;
		}
		if (ap.timeKey == 0 && (ap.cmdFrames % 20) == 1) PressAutopilotTimeKey(forward);
		return timeout(60 * 5, "FAILED: time op toggle");
	}
	if (cmd.op == "ff" || cmd.op == "rw")
	{
		standStill();
		const bool forward = cmd.op == "ff";
		const bool reached = forward ? ap.clock >= cmd.a : ap.clock <= cmd.a;
		const bool running = forward ? GamePauseState::IsTimeFastForwarding() : GamePauseState::IsTimeRewinding();
		if (!ap.timeOpRunning)
		{
			if (reached) return true;
			if (running) ap.timeOpRunning = true;
			else if (ap.timeKey == 0 && (ap.cmdFrames % 30) == 1) PressAutopilotTimeKey(forward);
			if (ap.cmdFrames > 60 * 6 && !running)
			{
				failure = forward ? "FAILED: fast forward did not start" : "FAILED: rewind did not start";
				return false;
			}
		}
		else if (reached || !running)
		{
			// 目標に届いたらキーをもう一度押して止める。止まったら終わり。
			if (!running) return true;
			if (ap.timeKey == 0) PressAutopilotTimeKey(forward);
		}
		return timeout(60 * 60, "FAILED: time op timeout");
	}
	if (cmd.op == "y")
	{
		standStill();
		return ps.y >= cmd.a || timeout(60 * 30, "FAILED: did not rise");
	}
	if (cmd.op == "goal")
	{
		standStill();
		return timeout(60 * 5, "FAILED: goal not reached");
	}
	failure = "FAILED: unknown command";
	return false;
}

namespace
{
	// PROJECT1_BENCH_PROBE は "A|B|C" のように '|' 区切りで複数指定できる。
	std::vector<std::string> SplitProbeKeys(const std::string& probeKey)
	{
		std::vector<std::string> keys;
		size_t start = 0;
		while (start <= probeKey.size())
		{
			const size_t pos = probeKey.find('|', start);
			std::string key = probeKey.substr(start, pos == std::string::npos ? std::string::npos : pos - start);
			if (!key.empty()) keys.push_back(std::move(key));
			if (pos == std::string::npos) break;
			start = pos + 1;
		}
		return keys;
	}

	const char* TransitionPhaseNote(bool switching, int transitionPhase)
	{
		if (!switching) return "";
		switch (transitionPhase)
		{
		case 1: return "(switching: FadeOut, visible)";
		case 4: return "(switching: FadeIn, visible)";
		case 2:
		case 3: return "(switching: covered)";
		default: return "(scene switching)";
		}
	}
}

bool AppBenchmark::UpdateTour(Application& app)
{
	// 保存設定を使う検証（PROJECT1_BENCH_USE_SETTINGS）では、フレームレートも設定どおりにする。
	static const bool usesSettings = []() { const std::string v = GetEnvUtf8(L"PROJECT1_BENCH_USE_SETTINGS"); return !v.empty() && v != "0"; }();
	if (!usesSettings) app.m_framePacingMode = FramePacingMode::Fixed60;

	if (!tourStarted)
	{
		StartTourWhenReady(app);
		return false;
	}

	const bool switching = SceneManager::Instance().IsSwitching();
	RecordTourFrame(app, switching);
	if (stepIndex < steps.size())
	{
		AdvanceTourStep(switching);
		return false;
	}
	WriteTourReport();
	return true;
}

// 起動直後は待ってから、Play にしてエディタ画面を隠す。
void AppBenchmark::StartTourWhenReady(Application& app)
{
	if (++startupFrames < kStartupWaitFrames) return;
	// エディタで開いてから F5 する流れ（PROJECT1_BENCH_EDITOR_PLAY=1）は、Edit のまま読み込んで少し待ってから Play にする。
	static const bool editorPlayFlow = GetEnvUtf8(L"PROJECT1_BENCH_EDITOR_PLAY") == "1";
	if (editorPlayFlow && !scenePath.empty() && !deferSceneLoad)
	{
		if (startupFrames == kStartupWaitFrames) SceneManager::Instance().ChangeSceneImmediateWithJson(sceneId, scenePath);
		if (startupFrames < kStartupWaitFrames + 240u || SceneManager::Instance().IsSwitching()) return;
	}
	else if (!scenePath.empty() && !deferSceneLoad)
	{
		SceneManager::Instance().ChangeSceneImmediateWithJson(sceneId, scenePath);
	}
	// PROJECT1_BENCH_EDIT_HOUR（例: 12）: Play を始める前に、エディタで時刻を動かした状態を作る。
	if (const std::string editHour = GetEnvUtf8(L"PROJECT1_BENCH_EDIT_HOUR"); !editHour.empty())
	{
		app.m_renderer.Environment().SetTimeOfDayHour(std::clamp(std::stof(editHour), 0.0f, 23.99f));
		GamePauseState::SetTimeOfDayHour(app.m_renderer.Environment().GetTimeOfDayHour());
	}
	// PROJECT1_BENCH_INVINCIBLE=1: 日向で消えないようにして、ギミックの動きだけを確かめる。
	if (GetEnvUtf8(L"PROJECT1_BENCH_INVINCIBLE") == "1") GameSharedState::SetDebugPlayerInvincible(true);
	ImGuiManager::Instance().StartPlayMode();
	ImGuiManager::Instance().SetEditorUiVisible(false);
	Debug::CpuScopeProfiler::Reset();
	Debug::CpuScopeProfiler::SetEnabled(true);
	Debug::CpuScopeProfiler::SetFrameCaptureEnabled(true);
	tourStarted = true;
	// PROJECT1_BENCH_SPIKE_MS: 内訳を書き出すフレーム時間の下限。60fpsで1フレーム落ちを拾うなら 20 前後。
	const std::string spikeText = GetEnvUtf8(L"PROJECT1_BENCH_SPIKE_MS");
	if (!spikeText.empty()) spikeThresholdMs = (std::max)(1.0, std::atof(spikeText.c_str()));
	// PROJECT1_BENCH_GPU=1: GPU タイムスタンプも取り、内訳の gpu 欄と区間別の時間を出す（計測自体のコストが少し乗る）。
	if (GetEnvUtf8(L"PROJECT1_BENCH_GPU") == "1") Dx12Device::Instance().GetGpuProfiler().SetEnabled(true);
	lastTourCall = std::chrono::steady_clock::now();
}

// 前のフレームを記録する。前の呼び出しから今までが、ちょうど記録を取り出す1フレーム分（スコープの記録と同じフレーム）。
void AppBenchmark::RecordTourFrame(Application& app, bool switching)
{
	const auto nowCall = std::chrono::steady_clock::now();
	const double ms = std::chrono::duration<double, std::milli>(nowCall - lastTourCall).count();
	lastTourCall = nowCall;
	tourFrameMs.push_back(ms);

	static const std::string probeKey = GetEnvUtf8(L"PROJECT1_BENCH_PROBE");
	static const std::vector<std::string> probeKeys = SplitProbeKeys(probeKey);
	// PROJECT1_BENCH_PROBE_EVERY: 何フレームごとに記録するか（既定 30）。
	static const uint32_t probeEvery = []() { const std::string t = GetEnvUtf8(L"PROJECT1_BENCH_PROBE_EVERY"); const int v = t.empty() ? 30 : std::atoi(t.c_str()); return static_cast<uint32_t>(std::clamp(v, 1, 600)); }();
	// プローブ中は小さい値も拾えるよう、全部の内訳を取り出す（スパイクの書き出しは上位だけ使う）。
	const std::string scopes = probeKey.empty()
		? Debug::CpuScopeProfiler::TakeFrameReport(14, 1.0)
		: Debug::CpuScopeProfiler::TakeFrameReport(200, 0.0);
	if (!probeKey.empty())
	{
		// プローブ: probeEvery フレームおきに、キーを含む行だけを残す。
		// "Event/" で始まる記録は一度きりの出来事（ゲームオーバーの原因・読み込み直しの要求など）。
		// プローブの間隔では取りこぼすので、起きたフレームで events へ残す。
		const bool probeFrame = (tourFrame % probeEvery) == 0u;
		std::string probeLine = "[frame " + std::to_string(tourFrame) + "] <" + currentLabel + ">";
		std::istringstream lines(scopes);
		std::string row;
		while (std::getline(lines, row))
		{
			if (probeFrame && std::any_of(probeKeys.begin(), probeKeys.end(), [&](const std::string& key) { return row.find(key) != std::string::npos; }))
				probeLine += " |" + row;
			if (const size_t at = row.find("Event/"); at != std::string::npos)
				events.push_back("[frame " + std::to_string(tourFrame) + "] " + row.substr(at) + "  <" + currentLabel + ">\n");
		}
		if (probeFrame) probes.push_back(probeLine + "\n");
	}

	if (labelStats.empty() || labelStats.back().label != currentLabel)
	{
		LabelStat st;
		st.label = currentLabel;
		st.firstFrame = tourFrame;
		labelStats.push_back(st);
	}
	LabelStat& stat = labelStats.back();
	++stat.frames;
	if (ms >= 20.0) ++stat.over20;
	if (ms >= 17.5) ++stat.over17;
	stat.sumMs += ms;
	if (ms >= 34.0) ++stat.over34;
	stat.maxMs = (std::max)(stat.maxMs, ms);

	// 遷移の段（FadeOut / Loading / FadeIn など）とシーンの入れ替わりも残す。どこで止まったか・何回読み込んだかを追うため。
	static int prevPhase = -1;
	static uint64_t prevSerial = 0;
	const int phase = SceneManager::Instance().GetTransitionPhaseIndex();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (phase != prevPhase || serial != prevSerial)
	{
		char ev[512];
		std::snprintf(ev, sizeof(ev), "[frame %llu] transition phase %d  scene serial %llu  scene %s  <%s>\n",
			static_cast<unsigned long long>(tourFrame), phase, static_cast<unsigned long long>(serial),
			SceneManager::Instance().GetCurrentSceneJsonPath().c_str(), currentLabel.c_str());
		events.push_back(ev);
		prevPhase = phase;
		prevSerial = serial;
	}
	if (switching != prevSwitching)
	{
		char ev[160];
		std::snprintf(ev, sizeof(ev), "[frame %llu] scene switching %s  <%s>\n", static_cast<unsigned long long>(tourFrame), switching ? "begin" : "end", currentLabel.c_str());
		events.push_back(ev);
		prevSwitching = switching;
	}
	if (ms >= spikeThresholdMs)
	{
		Spike spike;
		spike.frame = tourFrame;
		spike.ms = ms;
		spike.switching = switching;
		spike.transitionPhase = phase;
		spike.label = currentLabel;
		const auto& fp = app.m_lastCpuFrameProfile;
		char waits[320];
		std::snprintf(waits, sizeof(waits),
			"      waits: limiter %.1f  beginFrame %.1f  dxgiLatency %.1f  gpuFence %.1f  present %.1f | sceneUpdate %.1f  sceneDraw %.1f  gpu %.1f\n",
			fp.limiterWaitMs, fp.beginFrameMs, fp.dxgiFrameLatencyWaitMs, fp.fenceWaitMs, fp.presentMs,
			fp.sceneUpdateMs, fp.sceneDrawMs, fp.gpuTotalMs);
		spike.scopes = std::string(waits);
		// GPU プロファイラが有効なら、重い GPU 区間も並べる（どの描画が律速かを見る）。
		std::string gpuLine;
		for (const auto& s : Dx12Device::Instance().GetGpuProfiler().GetLastResults())
		{
			if (s.ms < 0.3) continue;
			char item[96];
			std::snprintf(item, sizeof(item), " %s=%.2f", s.name.c_str(), s.ms);
			gpuLine += item;
		}
		if (!gpuLine.empty()) spike.scopes += "      gpu:" + gpuLine + "\n";
		spike.scopes += scopes;
		spikes.push_back(std::move(spike));
	}
	++tourFrame;
}

// 台本の今の手順を1フレーム進める。
void AppBenchmark::AdvanceTourStep(bool switching)
{
	const TourStep& step = steps[stepIndex];
	if (stepFrame == 0 && step.label) currentLabel = step.label;
	const auto nextStep = [&]() { ++stepIndex; stepFrame = 0; };

	if (step.key == kTourAutopilot)
	{
		if (switching) return;
		if (UpdateAutopilot() || ++stepFrame >= step.waitFrames)
		{
			GameSharedState::SetDebugAutopilotMove(false, 0.0f, 0.0f);
			C_Key::GetInstance().ClearInjectedKeys();
			if (!autopilot.finished) events.push_back("[autopilot] TIMEOUT\n");
			nextStep();
		}
		return;
	}
	if (step.key < 0)
	{
		// キー入力ではなく特別な操作 (kTour*)。最初のフレームで1回だけ行い、シーン切り替え中は待ち時間を数えない。
		if (stepFrame == 0) RunTourAction(step.key);
		if (!switching) ++stepFrame;
		if (stepFrame >= step.waitFrames) nextStep();
		return;
	}

	if (step.key != 0) C_Key::GetInstance().SetInjectedKey(step.key, stepFrame < step.holdFrames);
	// 押している間と、シーン切り替え中は待ち時間を数えない。
	if (stepFrame < step.holdFrames || !switching) ++stepFrame;
	else if (step.key != 0) C_Key::GetInstance().SetInjectedKey(step.key, false);
	if (stepFrame >= step.holdFrames + step.waitFrames)
	{
		if (step.key != 0) C_Key::GetInstance().SetInjectedKey(step.key, false);
		nextStep();
	}
}

void AppBenchmark::RunTourAction(int action)
{
	switch (action)
	{
	case kTourForceGameOver: GameSharedState::RequestDebugPlayerGameOver(); break;
	case kTourStopPlay: ImGuiManager::Instance().StopPlayMode(); break;
	case kTourStartPlay: ImGuiManager::Instance().StartPlayMode(); break;
	case kTourLoadBenchScene:
		if (!scenePath.empty()) SceneManager::Instance().RequestChangeSceneWithJson(sceneId, scenePath);
		break;
	case kTourTeleportPlayer:
	{
		// 何回目のテレポートかで PROJECT1_BENCH_TELEPORT / _TELEPORT2 / _TELEPORT3 を使い分ける。
		// 鍵を拾ってから鎖の前へ移る、のように順番に置き直す台本で使う。
		const auto teleportIndex = std::count_if(steps.begin(), steps.begin() + static_cast<std::ptrdiff_t>(stepIndex),
			[](const TourStep& s) { return s.key == kTourTeleportPlayer; });
		const wchar_t* envName = teleportIndex == 0 ? L"PROJECT1_BENCH_TELEPORT"
			: teleportIndex == 1 ? L"PROJECT1_BENCH_TELEPORT2" : L"PROJECT1_BENCH_TELEPORT3";
		float x = 0.0f, y = 0.0f, z = 0.0f;
		if (sscanf_s(GetEnvUtf8(envName).c_str(), "%f,%f,%f", &x, &y, &z) == 3)
			GameSharedState::RequestDebugPlayerTeleport(x, y, z);
		break;
	}
	default: break;
	}
}

// 終わり: 集計を AssetCache/Benchmark/hitch_*.txt へ書き出す。
void AppBenchmark::WriteTourReport()
{
	C_Key::GetInstance().ClearInjectedKeys();
	Debug::CpuScopeProfiler::SetFrameCaptureEnabled(false);
	std::ostringstream out;
	out << "Project1 hitch tour\n";
#if defined(_DEBUG)
	out << "build: Debug (_DEBUG)\n";
#else
	out << "build: Release\n";
#endif
	out << "frames: " << tourFrameMs.size() << "\n";
	char line[256];
	std::snprintf(line, sizeof(line), "frame ms: median %.2f  p95 %.2f  p99 %.2f  max %.2f\n",
		Percentile(tourFrameMs, 0.5), Percentile(tourFrameMs, 0.95), Percentile(tourFrameMs, 0.99), Percentile(tourFrameMs, 1.0));
	out << line;
	const auto gameplaySpikes = std::count_if(spikes.begin(), spikes.end(), [](const Spike& sp) { return !sp.switching; });
	std::snprintf(line, sizeof(line), "spikes >= %.0f ms: %zu (outside scene switching: %d)\n\n", spikeThresholdMs, spikes.size(), static_cast<int>(gameplaySpikes));
	out << line;
	out << "per step (first frame / frames / avg ms (fps) / >=17.5ms / >=20ms / >=34ms / max):\n";
	for (const auto& st : labelStats)
	{
		const double avgMs = st.frames > 0 ? st.sumMs / st.frames : 0.0;
		std::snprintf(line, sizeof(line), "  [frame %6llu] %5u  %6.2f (%5.1f)  %4u  %4u  %4u  %7.1f ms  %s\n",
			static_cast<unsigned long long>(st.firstFrame), st.frames, avgMs, avgMs > 0.0 ? 1000.0 / avgMs : 0.0,
			st.over17, st.over20, st.over34, st.maxMs, st.label.c_str());
		out << line;
	}
	if (!probes.empty())
	{
		out << "\nprobes:\n";
		for (const auto& p : probes) out << "  " << p;
	}
	out << "\nevents:\n";
	for (const auto& ev : events) out << "  " << ev;
	out << "\n";
	for (const auto& sp : spikes)
	{
		std::snprintf(line, sizeof(line), "[frame %llu] %.1f ms  %s  <%s>\n",
			static_cast<unsigned long long>(sp.frame), sp.ms, TransitionPhaseNote(sp.switching, sp.transitionPhase), sp.label.c_str());
		out << line << sp.scopes;
	}
	out << "\nCPU scopes over the whole tour (avg per frame):\n";
	out << Debug::CpuScopeProfiler::BuildReport(static_cast<uint32_t>(tourFrameMs.size()), 80);
	Debug::CpuScopeProfiler::SetEnabled(false);

	std::error_code ec;
	std::filesystem::create_directories("AssetCache/Benchmark", ec);
	const std::time_t now = std::time(nullptr);
	std::tm tmNow{};
	localtime_s(&tmNow, &now);
	char fileName[128];
	std::strftime(fileName, sizeof(fileName), "AssetCache/Benchmark/hitch_%Y%m%d_%H%M%S.txt", &tmNow);
	std::ofstream ofs(fileName, std::ios::binary);
	ofs << out.str();
	ofs.close();
	Debug::Logger::Instance().Info("Bench", "Hitch tour finished: %s", fileName);
}
