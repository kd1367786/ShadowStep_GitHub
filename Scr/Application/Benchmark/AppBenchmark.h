#pragma once
#include "Framework/Scene/SceneId.h"

#include <chrono>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include "HotReloadSamplePlugin/Scr/Game/Shared/GameSharedState.h"

class Application;

// 自動ベンチマーク。
//
//   PROJECT1_BENCH=1                       … 有効化
//   PROJECT1_BENCH_SCENE=Data/Scene/xxx.json … 計測するシーン（省略時は起動シーンのまま）
//   PROJECT1_BENCH_SCENE_ID=2              … 上記 JSON を読む SceneId（省略時 scn_Game）
//
// 起動後、FPS 上限を外して「FSR3 OFF / Quality / Balanced / Performance / ジョブ OFF」を順に切り替え、
// それぞれのフレーム時間と CPU / GPU の内訳を AssetCache/Benchmark/ へ書き出して終了する。
namespace GamePauseState { struct DebugPlayerState; }

class AppBenchmark
{
public:
	// PROJECT1_BENCH が設定されていなければ nullptr を返す。
	static std::shared_ptr<AppBenchmark> CreateFromEnvironment();
	// 毎フレーム先頭で呼ぶ。true を返したらベンチ終了なのでアプリを閉じる。
	bool Update(Application& app);

private:
	struct Config
	{
		std::string label;
		bool  fsr3 = false;
		float renderScale = 1.0f;
		bool  jobs = true;
		bool  cpuBreakdown = false; // CPU スコープ別の内訳も出す
	};

	struct Accum
	{
		std::vector<double> frameMs;
		double sceneUpdateMs = 0.0;
		double sceneDrawMs = 0.0;
		double physicsMs = 0.0;
		double motionVectorMs = 0.0;
		double gpuTotalMs = 0.0;
		double fenceWaitMs = 0.0;
		double latencyWaitMs = 0.0;
		double presentMs = 0.0;
		std::map<std::string, double> gpuSections;
		uint32_t samples = 0;
	};

	std::vector<Config> configs;
	size_t   configIndex = 0;
	uint32_t phaseFrame = 0;
	uint32_t startupFrames = 0;
	bool     sceneReady = false;
	std::string scenePath;
	SceneId  sceneId = SceneId::scn_Game;
	bool     loadOnly = false;
	double   sceneLoadMs = 0.0;

	static constexpr uint32_t kStartupWaitFrames = 180;
	static constexpr uint32_t kSceneSettleFrames = 240;
	static constexpr uint32_t kWarmupFrames = 90;
	static constexpr uint32_t kMeasureFrames = 400;

	Accum accum;
	std::ostringstream report;

	// ---- 巡回モード（PROJECT1_BENCH=hitch）----
	// タイトル → 設定 → ステージセレクト → ステージ（移動・ポーズ・設定）と自動で操作し、
	// 固まったフレーム（スパイク）ごとに CPU スコープの内訳を書き出す。
	struct TourStep
	{
		const char* label;   // 記録の見出し（nullptr なら前の見出しのまま）
		int key;             // 押すキー（0 なら押さない）
		int holdFrames;      // 押し続けるフレーム数
		int waitFrames;      // 離してから待つフレーム数（シーン切り替え中は数えない）
	};
	// key にこの値を入れた手順は、キーを押す代わりにプレイヤーをゲームオーバーにする。
	static constexpr int kTourForceGameOver = -1;
	// key にこの値を入れた手順は、PROJECT1_BENCH_SCENE へ通常のシーン切り替え（演出つき）で移る。
	static constexpr int kTourLoadBenchScene = -2;
	// key にこの値を入れた手順は、Playerを PROJECT1_BENCH_TELEPORT（"x,y,z"）へ移す。
	static constexpr int kTourTeleportPlayer = -3;
	// エディタの Stop（F5 で Play を止める）/ もう一度 Play。
	static constexpr int kTourStopPlay = -4;
	static constexpr int kTourStartPlay = -5;
	// key にこの値を入れた手順は、PROJECT1_BENCH_ROUTE の道順を自動操縦で最後まで（または失敗まで）進める。
	static constexpr int kTourAutopilot = -6;
	// ---- 自動操縦（PROJECT1_BENCH_TOUR=route）----
	// 道順ファイルの1行が1命令。Playerを実際に歩かせ・跳ばせ・時間を操作し、ゴールまで行けるかを確かめる。
	//   go X Z [_ 誤差] … (X,Z) へ歩く（まっすぐ）。2.5秒ほとんど進まなければ「詰まった」で失敗
	//   jump            … ジャンプを1回押す（次の go と組み合わせて段に跳び乗る）
	//   wait 秒         … 何もしないで待つ（実時間）
	//   until 時        … 時計がその時刻になるまで待つ（untilback は巻き戻しで、その時刻まで戻るのを待つ）
	//   ffon [時] / ffoff / rwon [時] / rwoff … 早送り / 巻き戻しを始める / 止める（その間に go で歩ける。時の足場を渡る時）。
	//                     時を書くと、その時刻に届いた所で（歩いている途中でも）自動で止める
	//   ff 時 / rw 時   … E / Q で早送り / 巻き戻しを始め、時計がその時刻になったら止める
	//   y 高さ          … Playerがその高さより上へ行くまで待つ（昇降台・成長床に乗っている時）
	//   goal            … ゴールに触れたことを確かめる
	// 命令ごとに events へ「時刻・位置・日なたゲージ」を書く。日なたで消えたらそこで終わる。
	struct AutopilotCmd { std::string op; float a = 0.0f, b = 0.0f, c = 0.0f; int line = 0; std::string text; };
	struct Autopilot
	{
		bool loaded = false;
		std::vector<AutopilotCmd> cmds;
		size_t index = 0;
		bool cmdStarted = false;
		int cmdFrames = 0;
		float lastHour = -1.0f;
		double clock = 0.0;           // 巻き戻し・日またぎも続けて数える時刻
		float progressX = 0.0f, progressZ = 0.0f;
		int noProgressFrames = 0;
		int timeKey = 0;              // 押している時間操作のキー（E / Q）
		int timeKeyFrames = 0;
		bool timeOpRunning = false;
		int autoStopMode = 0;         // 1 早送り / 2 巻き戻し を、autoStopHour で自動で止める
		double autoStopHour = 0.0;
		int scenesSeen = 0;
		uint64_t sceneSerial = 0;
		bool finished = false;
		bool success = false;
		int startDelayFrames = 0;
	};
	Autopilot autopilot;
	bool UpdateAutopilot();
	// UpdateAutopilot の段階。
	void LogAutopilotEvent(const char* what, const AutopilotCmd* cmd);
	bool FinishAutopilot(const char* why, const AutopilotCmd* cmd, bool success);
	void LoadAutopilotRoute();
	void UpdateAutopilotTime();
	void UpdateAutopilotAutoStop();
	void PressAutopilotTimeKey(bool forward);
	bool StepAutopilotCommand(const AutopilotCmd& cmd, const GameSharedState::DebugPlayerState& ps, const char*& failure);
	// true なら開始時に PROJECT1_BENCH_SCENE を即読みせず、kTourLoadBenchScene の手順まで起動シーンのままにする。
	bool deferSceneLoad = false;
	struct Spike
	{
		uint64_t frame = 0;
		double ms = 0.0;
		bool switching = false;
		int transitionPhase = 0;
		std::string label;
		std::string scopes;
	};
	bool tour = false;
	std::vector<TourStep> steps;
	size_t stepIndex = 0;
	int stepFrame = 0;
	uint64_t tourFrame = 0;
	std::string currentLabel;
	std::vector<double> tourFrameMs;
	std::vector<Spike> spikes;
	// 手順ごとのフレーム時間と、シーン切り替えの始まり/終わり。どの演出でカクついたかを後から追えるようにする。
	struct LabelStat { std::string label; uint64_t firstFrame = 0; uint32_t frames = 0; uint32_t over20 = 0; uint32_t over34 = 0; uint32_t over17 = 0; double maxMs = 0.0; double sumMs = 0.0; };
	std::vector<LabelStat> labelStats;
	std::vector<std::string> events;
	// 30フレームごとに、内訳のうち「値」を記録しているもの（PROJECT1_BENCH_PROBE で指定した名前を含む行）を並べる。
	std::vector<std::string> probes;
	bool prevSwitching = false;
	double spikeThresholdMs = 34.0;
	bool tourStarted = false;
	std::chrono::steady_clock::time_point lastTourCall{};

	// Update (設定ごとの計測) の段階。
	void UpdateStartupWait(Application& app);
	void AccumulateFrameSample(const Application& app);
	void WriteConfigResult(Application& app, const Config& cfg);
	void SaveReport();
	bool UpdateTour(Application& app);
	// UpdateTour の段階。
	void StartTourWhenReady(Application& app);
	void RecordTourFrame(Application& app, bool switching);
	void AdvanceTourStep(bool switching);
	void RunTourAction(int action);
	void WriteTourReport();
	static std::vector<TourStep> BuildTourSteps();
	// PROJECT1_BENCH_TOUR ごとの台本 (AppBenchmark.cpp で定義)。
	struct TourScripts;
};
