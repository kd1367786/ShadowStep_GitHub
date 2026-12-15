#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>

// ワーカースレッドで CPU ジョブを並列実行する、エンジン共通のジョブシステム。
//
// ジョブには 2 種類ある。
//
// 1. フレームジョブ（Run / Wait / ParallelFor）
//    1 フレームの中で終わる短い計算を、全ワーカーで並列に処理する。
//      JobSystem::Instance().ParallelFor(count, grain, [&](uint32_t begin, uint32_t end) { ... });
//    - ParallelFor / Wait は呼び出しスレッドもジョブを取りに行くので、ワーカー内から入れ子で呼んでも詰まらない。
//    - 無効時（SetEnabled(false)）やワーカー 0 本のときは、呼び出しスレッドでそのまま順に実行する。
//    - ジョブ内の例外は最初の 1 つだけ保持し、Wait / ParallelFor の呼び出し元で投げ直す。
//
// 2. バックグラウンドジョブ（RunBackground / RunBackgroundTask）
//    ファイル読み込み・キャッシュ生成・コライダー構築など、数百 ms〜数秒かかる処理を専用スレッドで動かす。
//      auto future = JobSystem::Instance().RunBackgroundTask("LoadScene", BackgroundPriority::High, [=]() { return Load(); });
//    - フレームジョブとはスレッドを分けている。長い処理がフレーム用ワーカーを塞ぐと ParallelFor が遅れるため。
//    - High: 誰かが結果を待っている処理（シーン読み込み、HDRI 読み込み）。通常優先度で動かす。
//    - Low : やっておくと速くなるだけの先読み。Windows のバックグラウンドモード（CPU / I/O 優先度を下げる）で動かす。
//    - 先頭の 1 本は High 専用。Low が全スレッドを塞いでいても、High は待たされない。
//    - 結果は std::future で受け取る。std::async と違い、future を捨てても完了を待たない。
//    - 終了時（StopBackground / Term）は、まだ始まっていないジョブを捨て、実行中のジョブの完了を待つ。
//      捨てられたジョブの future は get() で std::future_error（broken_promise）になる。
//    - 長いループや待機を含むジョブは IsBackgroundStopRequested() を見て早めに抜けること。
//
// どちらのジョブからも D3D12 コマンドリストや ECS World の構造（Entity 追加削除）を触らないこと。
// 並列化してよいのは、互いに別のデータだけを書き換える処理に限る。

enum class BackgroundPriority
{
	High,
	Low,
};

// 現在のスレッドを、スコープの間だけ Windows のバックグラウンドモード（CPU / I/O / メモリ優先度を下げる）にする。
// High のジョブで「待たされたくないが、描画スレッドとディスクを取り合いたくもない」処理に使う。
// Low のジョブは最初からこのモードで動くので不要。
class ENGINECORE_API ScopedBackgroundThreadMode
{
public:
	ScopedBackgroundThreadMode();
	~ScopedBackgroundThreadMode();
	ScopedBackgroundThreadMode(const ScopedBackgroundThreadMode&) = delete;
	ScopedBackgroundThreadMode& operator=(const ScopedBackgroundThreadMode&) = delete;

private:
	bool m_entered = false;
};

// 完了待ち用のカウンタ。Run に渡したジョブの数だけ増え、終わるたびに減る。
struct JobCounter
{
	std::atomic<uint32_t> pending{ 0 };

	// 最初に起きた例外。Wait 側で投げ直す。
	std::mutex         exceptionMutex;
	std::exception_ptr exception;
};

class ENGINECORE_API JobSystem
{
public:
	static JobSystem& Instance();

	// workerCount=0 なら「論理コア数 - 1」（最大 15）で起動する。呼び出しスレッドも実行に参加する。
	void Init(uint32_t workerCount = 0);
	void Term();

	bool IsRunning() const;
	uint32_t GetWorkerCount() const;

	// false にすると以降のジョブは呼び出しスレッドで逐次実行される（比較・切り分け用）。
	void SetEnabled(bool enabled);
	bool IsEnabled() const;

	// ジョブを 1 つ積む。counter は Wait に渡すまで生存させること。
	void Run(std::function<void()> job, JobCounter& counter);

	// counter のジョブが全部終わるまで待つ。待っている間も積まれたジョブを実行する。
	void Wait(JobCounter& counter);

	// [0, count) を grainSize ごとの区間に分けて fn(begin, end) を並列実行し、全部終わるまで待つ。
	void ParallelFor(uint32_t count, uint32_t grainSize, const std::function<void(uint32_t begin, uint32_t end)>& fn);

	// 起動からの累計ジョブ数（UI の動作確認用）。
	uint64_t GetExecutedJobCount() const;

	// ---- バックグラウンドジョブ ----

	// fn をバックグラウンドスレッドで実行する。name はデバッガのスレッド名に出る（静的な文字列を渡すこと）。
	// 例外は future 側へ渡す。Init 前に呼んだ場合は、呼び出しスレッドでその場で実行する。
	// StopBackground 後に呼んだ場合は実行せずに捨てる（future は broken_promise）。
	std::future<void> RunBackground(const char* name, BackgroundPriority priority, std::function<void()> fn);

	// 戻り値付き版。fn の戻り値を future で受け取る。
	template <class F>
	auto RunBackgroundTask(const char* name, BackgroundPriority priority, F&& fn)
		-> std::future<std::invoke_result_t<std::decay_t<F>>>
	{
		using R = std::invoke_result_t<std::decay_t<F>>;
		// std::function はコピーできる関数しか持てないので、packaged_task は shared_ptr で包む。
		auto task = std::make_shared<std::packaged_task<R()>>(std::forward<F>(fn));
		std::future<R> result = task->get_future();
		SubmitBackground(name, priority, [task]() { (*task)(); });
		return result;
	}

	// 未着手のバックグラウンドジョブを捨て、実行中のものが終わるまで待つ。以降の投入も捨てられる。
	// 物理やデバイスなど、ジョブが使うものを破棄する前に呼ぶ。Term からも呼ばれる。
	void StopBackground();

	// StopBackground / Term が始まったら true。長いジョブはこれを見て途中で抜ける。
	bool IsBackgroundStopRequested() const;

	uint32_t GetBackgroundWorkerCount() const;
	// 実行待ち + 実行中のバックグラウンドジョブ数（UI の動作確認用）。
	uint32_t GetBackgroundPendingCount() const;

private:
	JobSystem() = default;
	~JobSystem();
	JobSystem(const JobSystem&) = delete;
	JobSystem& operator=(const JobSystem&) = delete;

	// 例外は fn の中（packaged_task / promise）で future へ渡す前提。ここでは捕まえない。
	void SubmitBackground(const char* name, BackgroundPriority priority, std::function<void()> fn);

	struct Impl;
	Impl* m_impl = nullptr;
};
