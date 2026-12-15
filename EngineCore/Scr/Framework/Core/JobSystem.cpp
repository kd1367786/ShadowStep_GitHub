#include "Framework/Core/JobSystem.h"

#include <condition_variable>
#include <deque>

namespace
{
	struct Job
	{
		std::function<void()> fn;
		JobCounter* counter = nullptr;
	};

	// ワーカーのスタック予約サイズ。アニメーションのノード再帰などで深くなっても落ちないよう、
	// 既定の 1MB より多めに予約だけしておく（実際にコミットされるのは使った分だけ）。
	constexpr SIZE_T kWorkerStackReserveBytes = 16ull * 1024ull * 1024ull;
	constexpr uint32_t kMaxWorkers = 15;

	// バックグラウンドスレッドの本数。読み込み系は I/O 待ちが多く、コア数ほどは要らない。
	// 先頭の 1 本は High 専用なので、最低 2 本（High 専用 + 共用）にする。
	constexpr uint32_t kMinBackgroundWorkers = 2;
	constexpr uint32_t kMaxBackgroundWorkers = 4;
	constexpr uint32_t kHardwareThreadsPerBackgroundWorker = 4;

	struct BackgroundJob
	{
		const char* name = nullptr;
		std::function<void()> fn;
	};

	std::wstring MakeBackgroundThreadName(uint32_t workerIndex, const char* jobName)
	{
		std::wstring name = L"BackgroundWorker " + std::to_wstring(workerIndex);
		if (jobName && *jobName)
		{
			name += L": ";
			// ジョブ名は ASCII の静的文字列を想定している。
			for (const char* p = jobName; *p; ++p) name += static_cast<wchar_t>(static_cast<unsigned char>(*p));
		}
		return name;
	}
}

// 長時間ジョブ用のスレッド群。フレームジョブのキューとは完全に分けている。
struct BackgroundPool
{
	struct WorkerParam
	{
		BackgroundPool* pool = nullptr;
		uint32_t index = 0;
	};

	std::vector<HANDLE>      threads;
	std::vector<WorkerParam> params;

	mutable std::mutex      mutex;
	std::condition_variable cv;
	std::deque<BackgroundJob> highQueue;
	std::deque<BackgroundJob> lowQueue;
	uint32_t                running = 0;
	std::atomic<bool>       stopRequested{ false };

	// index 0 は High 専用。それ以外は High を優先し、無ければ Low を取る。
	bool TryPop(uint32_t workerIndex, BackgroundJob& out, BackgroundPriority& outPriority)
	{
		if (!highQueue.empty())
		{
			out = std::move(highQueue.front());
			highQueue.pop_front();
			outPriority = BackgroundPriority::High;
			return true;
		}
		if (workerIndex != 0 && !lowQueue.empty())
		{
			out = std::move(lowQueue.front());
			lowQueue.pop_front();
			outPriority = BackgroundPriority::Low;
			return true;
		}
		return false;
	}

	bool HasWorkFor(uint32_t workerIndex) const
	{
		return !highQueue.empty() || (workerIndex != 0 && !lowQueue.empty());
	}

	static DWORD WINAPI WorkerMain(LPVOID param)
	{
		const WorkerParam* wp = static_cast<const WorkerParam*>(param);
		BackgroundPool* self = wp->pool;
		const uint32_t index = wp->index;
		const std::wstring idleName = MakeBackgroundThreadName(index, nullptr);

		for (;;)
		{
			BackgroundJob job;
			BackgroundPriority priority = BackgroundPriority::High;
			{
				std::unique_lock<std::mutex> lock(self->mutex);
				self->cv.wait(lock, [&]() { return self->stopRequested.load() || self->HasWorkFor(index); });
				if (self->stopRequested.load()) return 0;
				self->TryPop(index, job, priority);
				++self->running;
			}

			::SetThreadDescription(::GetCurrentThread(), MakeBackgroundThreadName(index, job.name).c_str());
			// Low は先読みなので、CPU だけでなくディスク I/O・メモリ優先度もまとめて下げる。
			// （CPU 優先度だけ下げても、ストレージの取り合いで画面がカクつくことがある）
			const bool backgroundMode = (priority == BackgroundPriority::Low)
				&& ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

			// 例外は fn 内の packaged_task が future へ渡す。ここまで来るのは想定外なので握りつぶす。
			try { job.fn(); }
			catch (...)
			{
				// 意図的に回復: packaged_taskがfutureへ例外を通知する設計。想定外でもWorkerスレッドの継続を優先する。
			}
			job.fn = nullptr; // キャプチャしたものはロックの外で解放する。

			if (backgroundMode) ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
			::SetThreadDescription(::GetCurrentThread(), idleName.c_str());

			{
				std::lock_guard<std::mutex> lock(self->mutex);
				--self->running;
			}
			self->cv.notify_all(); // Stop 側が running == 0 を待っている。
		}
	}

	void Start(uint32_t count)
	{
		params.resize(count);
		for (uint32_t i = 0; i < count; ++i)
		{
			params[i] = WorkerParam{ this, i };
			HANDLE h = ::CreateThread(nullptr, kWorkerStackReserveBytes, &WorkerMain, &params[i],
				STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
			if (!h)
			{
				Debug::Logger::Instance().Warn("JobSystem", "CreateThread failed for background worker %u (err=%lu)", i, ::GetLastError());
				break;
			}
			::SetThreadDescription(h, MakeBackgroundThreadName(i, nullptr).c_str());
			threads.push_back(h);
		}
	}

	void Stop()
	{
		std::deque<BackgroundJob> dropped;
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopRequested.store(true);
			dropped.swap(highQueue);
			for (auto& job : lowQueue) dropped.push_back(std::move(job));
			lowQueue.clear();
		}
		cv.notify_all();

		if (!dropped.empty())
		{
			Debug::Logger::Instance().Info("JobSystem", "Dropped %u pending background job(s) on shutdown", (unsigned)dropped.size());
		}
		// 捨てたジョブの packaged_task はここで破棄され、future 側は broken_promise になる。
		dropped.clear();

		for (HANDLE h : threads)
		{
			::WaitForSingleObject(h, INFINITE);
			::CloseHandle(h);
		}
		threads.clear();
	}

	bool IsAccepting() const
	{
		return !threads.empty() && !stopRequested.load();
	}
};

struct JobSystem::Impl
{
	std::vector<HANDLE> threads;

	std::mutex              mutex;
	std::condition_variable workCv; // ワーカー起床用。
	std::condition_variable doneCv; // Wait 側の起床用（完了、または手伝えるジョブが積まれた）。
	std::deque<Job>         queue;
	bool                    stop = false;

	std::atomic<bool>     enabled{ true };
	std::atomic<uint64_t> executed{ 0 };

	BackgroundPool background;

	bool TryPop(Job& out)
	{
		if (queue.empty()) return false;
		out = std::move(queue.front());
		queue.pop_front();
		return true;
	}

	void Execute(Job& job)
	{
		try
		{
			job.fn();
		}
		catch (...)
		{
			std::lock_guard<std::mutex> lock(job.counter->exceptionMutex);
			if (!job.counter->exception)
				job.counter->exception = std::current_exception();
		}
		executed.fetch_add(1, std::memory_order_relaxed);

		if (job.counter->pending.fetch_sub(1, std::memory_order_acq_rel) == 1)
		{
			// Wait 側は mutex 下で pending を見てから眠るので、ここも mutex 下で通知して起こし損ねを防ぐ。
			std::lock_guard<std::mutex> lock(mutex);
			doneCv.notify_all();
		}
	}

	static DWORD WINAPI WorkerMain(LPVOID param)
	{
		Impl* self = static_cast<Impl*>(param);
		for (;;)
		{
			Job job;
			{
				std::unique_lock<std::mutex> lock(self->mutex);
				self->workCv.wait(lock, [self]() { return self->stop || !self->queue.empty(); });
				// 停止要求が来ても、積まれているジョブは最後まで流してから抜ける。
				if (!self->TryPop(job))
					return 0;
			}
			self->Execute(job);
		}
	}
};

JobSystem& JobSystem::Instance()
{
	static JobSystem instance;
	return instance;
}

JobSystem::~JobSystem()
{
	// DLL アンロード時（ローダーロック中）にスレッドを join するとデッドロックするため、
	// ここでは止めない。Term() はアプリ終了処理で明示的に呼ぶこと。
	if (m_impl && m_impl->threads.empty())
	{
		delete m_impl;
		m_impl = nullptr;
	}
}

void JobSystem::Init(uint32_t workerCount)
{
	Term();

	if (workerCount == 0)
	{
		const uint32_t hw = (std::max)(1u, std::thread::hardware_concurrency());
		workerCount = (hw > 1) ? (hw - 1) : 0;
	}
	workerCount = (std::min)(workerCount, kMaxWorkers);

	m_impl = new Impl();
	for (uint32_t i = 0; i < workerCount; ++i)
	{
		HANDLE h = ::CreateThread(nullptr, kWorkerStackReserveBytes, &Impl::WorkerMain, m_impl,
			STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
		if (!h)
		{
			Debug::Logger::Instance().Warn("JobSystem", "CreateThread failed for worker %u (err=%lu)", i, ::GetLastError());
			break;
		}
		const std::wstring name = L"JobWorker " + std::to_wstring(i);
		::SetThreadDescription(h, name.c_str());
		m_impl->threads.push_back(h);
	}

	const uint32_t hardwareThreads = (std::max)(1u, std::thread::hardware_concurrency());
	const uint32_t backgroundCount = (std::clamp)(hardwareThreads / kHardwareThreadsPerBackgroundWorker,
		kMinBackgroundWorkers, kMaxBackgroundWorkers);
	m_impl->background.Start(backgroundCount);

	Debug::Logger::Instance().Info("JobSystem", "Started %u worker thread(s) + %u background thread(s) (hardware threads=%u)",
		(unsigned)m_impl->threads.size(), (unsigned)m_impl->background.threads.size(), hardwareThreads);
}

void JobSystem::Term()
{
	if (!m_impl) return;

	m_impl->background.Stop();

	{
		std::lock_guard<std::mutex> lock(m_impl->mutex);
		m_impl->stop = true;
	}
	m_impl->workCv.notify_all();

	for (HANDLE h : m_impl->threads)
	{
		::WaitForSingleObject(h, INFINITE);
		::CloseHandle(h);
	}
	m_impl->threads.clear();

	delete m_impl;
	m_impl = nullptr;
}

bool JobSystem::IsRunning() const
{
	return m_impl && !m_impl->threads.empty();
}

uint32_t JobSystem::GetWorkerCount() const
{
	return m_impl ? static_cast<uint32_t>(m_impl->threads.size()) : 0u;
}

void JobSystem::SetEnabled(bool enabled)
{
	if (m_impl) m_impl->enabled.store(enabled);
}

bool JobSystem::IsEnabled() const
{
	return m_impl && m_impl->enabled.load();
}

uint64_t JobSystem::GetExecutedJobCount() const
{
	return m_impl ? m_impl->executed.load(std::memory_order_relaxed) : 0ull;
}

ScopedBackgroundThreadMode::ScopedBackgroundThreadMode()
	// すでにバックグラウンドモードのスレッドで BEGIN すると失敗する（Low ジョブ内など）。その時は何もしない。
	: m_entered(::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != FALSE)
{
}

ScopedBackgroundThreadMode::~ScopedBackgroundThreadMode()
{
	if (m_entered) ::SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
}

std::future<void> JobSystem::RunBackground(const char* name, BackgroundPriority priority, std::function<void()> fn)
{
	return RunBackgroundTask(name, priority, std::move(fn));
}

void JobSystem::SubmitBackground(const char* name, BackgroundPriority priority, std::function<void()> fn)
{
	if (!fn) return;

	if (m_impl)
	{
		std::unique_lock<std::mutex> lock(m_impl->background.mutex);
		if (m_impl->background.IsAccepting())
		{
			auto& queue = (priority == BackgroundPriority::High) ? m_impl->background.highQueue : m_impl->background.lowQueue;
			queue.push_back(BackgroundJob{ name, std::move(fn) });
			lock.unlock();
			// index 0 は Low を取らないので、1 本だけ起こすと取れないスレッドを起こすことがある。
			m_impl->background.cv.notify_all();
			return;
		}
		if (m_impl->background.stopRequested.load())
		{
			// 終了処理中。ここで実行すると終了が遅れるうえ、使うもの（物理・デバイス）が破棄済みかもしれない。
			// fn をそのまま捨て、future 側を broken_promise にする。
			return;
		}
	}

	// スレッドが無い（Init 前・起動失敗）ときは、その場で実行して future を必ず完了させる。
	fn();
}

void JobSystem::StopBackground()
{
	if (m_impl) m_impl->background.Stop();
}

bool JobSystem::IsBackgroundStopRequested() const
{
	return m_impl && m_impl->background.stopRequested.load(std::memory_order_relaxed);
}

uint32_t JobSystem::GetBackgroundWorkerCount() const
{
	return m_impl ? static_cast<uint32_t>(m_impl->background.threads.size()) : 0u;
}

uint32_t JobSystem::GetBackgroundPendingCount() const
{
	if (!m_impl) return 0u;
	std::lock_guard<std::mutex> lock(m_impl->background.mutex);
	return static_cast<uint32_t>(m_impl->background.highQueue.size() + m_impl->background.lowQueue.size())
		+ m_impl->background.running;
}

void JobSystem::Run(std::function<void()> job, JobCounter& counter)
{
	counter.pending.fetch_add(1, std::memory_order_acq_rel);

	if (!IsRunning() || !m_impl->enabled.load())
	{
		// 並列化しない構成では、その場で実行する（Wait の意味は変わらない）。
		Job inlineJob{ std::move(job), &counter };
		if (m_impl)
		{
			m_impl->Execute(inlineJob);
		}
		else
		{
			try { inlineJob.fn(); }
			catch (...)
			{
				std::lock_guard<std::mutex> lock(counter.exceptionMutex);
				if (!counter.exception) counter.exception = std::current_exception();
			}
			counter.pending.fetch_sub(1, std::memory_order_acq_rel);
		}
		return;
	}

	{
		std::lock_guard<std::mutex> lock(m_impl->mutex);
		m_impl->queue.push_back(Job{ std::move(job), &counter });
		// 待機中の呼び出し元にも「手伝えるジョブがある」ことを知らせる。
		m_impl->doneCv.notify_all();
	}
	m_impl->workCv.notify_one();
}

void JobSystem::Wait(JobCounter& counter)
{
	if (m_impl)
	{
		while (counter.pending.load(std::memory_order_acquire) != 0)
		{
			Job job;
			{
				std::unique_lock<std::mutex> lock(m_impl->mutex);
				if (!m_impl->TryPop(job))
				{
					m_impl->doneCv.wait(lock, [&]()
						{
							return counter.pending.load(std::memory_order_acquire) == 0 || !m_impl->queue.empty();
						});
					continue;
				}
			}
			m_impl->Execute(job);
		}
	}

	std::exception_ptr ex;
	{
		std::lock_guard<std::mutex> lock(counter.exceptionMutex);
		ex = counter.exception;
		counter.exception = nullptr;
	}
	if (ex) std::rethrow_exception(ex);
}

void JobSystem::ParallelFor(uint32_t count, uint32_t grainSize, const std::function<void(uint32_t, uint32_t)>& fn)
{
	if (count == 0 || !fn) return;
	grainSize = (std::max)(1u, grainSize);
	const uint32_t chunkCount = (count + grainSize - 1) / grainSize;

	if (chunkCount <= 1 || !IsRunning() || !m_impl->enabled.load())
	{
		fn(0, count);
		return;
	}

	JobCounter counter;
	// 先頭の区間は呼び出しスレッドで実行するので、残りだけ積む。
	for (uint32_t chunk = 1; chunk < chunkCount; ++chunk)
	{
		const uint32_t begin = chunk * grainSize;
		const uint32_t end = (std::min)(count, begin + grainSize);
		Run([&fn, begin, end]() { fn(begin, end); }, counter);
	}

	std::exception_ptr firstChunkException;
	try
	{
		fn(0, (std::min)(count, grainSize));
	}
	catch (...)
	{
		firstChunkException = std::current_exception();
	}

	// 呼び出しスレッドの区間で例外が出ても、fn を参照している残りのジョブが終わるまでは戻れない。
	Wait(counter);
	if (firstChunkException) std::rethrow_exception(firstChunkException);
}
