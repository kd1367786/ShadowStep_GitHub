#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

// CPU 側の処理時間を名前ごとに集計する軽量プロファイラ。
// 無効時（既定）は IsEnabled() の atomic 読み取り 1 回だけで、計測コストはほぼゼロ。
// ECS の System 実行（ECSWorld::RunSystemPhase）とメインループの大きなブロックから使う。
// EngineCore / Project1 / HotReload プラグインで同じ集計先を共有するため、実体は EngineCore.dll に置く。
namespace Debug
{
	class ENGINECORE_API CpuScopeProfiler
	{
	public:
		static bool IsEnabled();
		static void SetEnabled(bool enabled);

		// name は呼び出し側で寿命を持つ文字列（型名や文字列リテラル）。内部でコピーする。
		static void Record(const char* name, double ms, const char* suffix = nullptr);

		static void Reset();

		// 1 フレームあたりの平均 ms が大きい順に topN 件を返す（改行区切りテキスト）。
		static std::string BuildReport(uint32_t frameCount, uint32_t topN);

		// 1フレームごとの記録（固まったフレームの内訳を調べる用）。有効な間、Record を今のフレームにも積む。
		// TakeFrameReport は今のフレームの記録を大きい順に topN 件返し、記録を空にする。
		static void SetFrameCaptureEnabled(bool enabled);
		static std::string TakeFrameReport(uint32_t topN, double minMs = 0.5);
	};

	// スコープを抜けるまでの時間を Record する。
	class CpuScope
	{
	public:
		explicit CpuScope(const char* name, const char* suffix = nullptr)
			: m_name(name), m_suffix(suffix), m_active(CpuScopeProfiler::IsEnabled())
		{
			if (m_active) m_start = std::chrono::steady_clock::now();
		}
		~CpuScope()
		{
			if (!m_active) return;
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_start).count();
			CpuScopeProfiler::Record(m_name, ms, m_suffix);
		}
		CpuScope(const CpuScope&) = delete;
		CpuScope& operator=(const CpuScope&) = delete;

	private:
		const char* m_name;
		const char* m_suffix;
		bool m_active;
		std::chrono::steady_clock::time_point m_start{};
	};
}
