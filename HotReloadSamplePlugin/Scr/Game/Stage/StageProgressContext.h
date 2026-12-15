#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "Framework/Data/CsvDatabase.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include <cstdio>
#include "Framework/Scene/SceneFactory.h"
#include "Framework/Scene/SceneManager.h"

namespace StageProgress
{
	// 進行の書き込み・判定を AssetCache/StageProgressLog.txt へ残す（クリアが記録されない不具合を追うため）。
	inline void AppendLog(const char* text)
	{
		std::error_code ec;
		std::filesystem::create_directories("AssetCache", ec);
		std::ofstream out("AssetCache/StageProgressLog.txt", std::ios::app | std::ios::binary);
		if (out) out << text << std::endl;
	}

	struct Context
	{
		int worldIndex = 0;
		int stageIndex = 0;
		std::string source;
		// チュートリアル（scn_Tutorial）。進行には数えないが、開始演出・HUD・ゲームオーバーはステージと同じにする。
		bool tutorial = false;

		bool HasWorld() const noexcept { return worldIndex > 0; }
		bool IsStage() const noexcept { return worldIndex > 0 && stageIndex > 0; }
		bool IsPlayable() const noexcept { return IsStage() || tutorial; }
	};

	struct State
	{
		bool cleared = false;
		bool firstClearPending = false;
	};


	// CSVの「初回クリア」が残っているだけなのか、このStage実行中に本当に
	// Clear 0->1 が発生したのかを区別する一時状態。
	// 既クリアStageを再プレイして戻った時に、残っていた「初回クリア」を消費する判断に使う。
	struct FreshClearRuntimeState
	{
		bool active = false;
		int worldIndex = 0;
		int stageIndex = 0;
		uint64_t sceneSerial = 0;
	};

	inline FreshClearRuntimeState& MutableFreshClearRuntimeState()
	{
		static FreshClearRuntimeState state{};
		return state;
	}

	inline void SetFreshClearRuntimeState(int worldIndex, int stageIndex)
	{
		auto& state = MutableFreshClearRuntimeState();
		state.active = worldIndex > 0 && stageIndex > 0;
		state.worldIndex = state.active ? worldIndex : 0;
		state.stageIndex = state.active ? stageIndex : 0;
		state.sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
	}

	inline void ClearFreshClearRuntimeState()
	{
		MutableFreshClearRuntimeState() = {};
	}

	inline FreshClearRuntimeState GetFreshClearRuntimeState()
	{
		return MutableFreshClearRuntimeState();
	}

	inline std::string NormalizeSlashes(std::string value)
	{
		std::replace(value.begin(), value.end(), '\\', '/');
		return value;
	}

	inline std::string FileStem(std::string path)
	{
		path = NormalizeSlashes(std::move(path));
		const size_t slash = path.find_last_of('/');
		if (slash != std::string::npos) path.erase(0, slash + 1);
		const size_t dot = path.find_last_of('.');
		if (dot != std::string::npos) path.erase(dot);
		return path;
	}

	inline int ParsePositiveInt(std::string_view text, size_t begin, size_t* outEnd = nullptr)
	{
		if (begin >= text.size() || !std::isdigit(static_cast<unsigned char>(text[begin]))) return 0;
		int value = 0;
		size_t i = begin;
		for (; i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])); ++i)
		{
			const int digit = text[i] - '0';
			if (value > 100000) return 0;
			value = value * 10 + digit;
		}
		if (outEnd) *outEnd = i;
		return value;
	}

	inline Context ResolveFromNameOrPath(const std::string& nameOrPath)
	{
		Context out{};
		out.source = NormalizeSlashes(nameOrPath);
		const std::string stem = FileStem(out.source);

		if (stem == "scn_Tutorial")
		{
			out.tutorial = true;
			return out;
		}

		constexpr std::string_view kSelect = "scn_StageSelect";
		if (stem.rfind(kSelect.data(), 0) == 0)
		{
			const size_t suffix = kSelect.size();
			out.worldIndex = (suffix >= stem.size()) ? 1 : ParsePositiveInt(stem, suffix);
			return out;
		}

		constexpr std::string_view kWorld = "scn_World";
		if (stem.rfind(kWorld.data(), 0) == 0)
		{
			out.worldIndex = ParsePositiveInt(stem, kWorld.size());
			return out;
		}

		constexpr std::string_view kStage = "scn_Stage";
		if (stem.rfind(kStage.data(), 0) == 0)
		{
			size_t endWorld = 0;
			out.worldIndex = ParsePositiveInt(stem, kStage.size(), &endWorld);
			if (out.worldIndex <= 0 || endWorld >= stem.size() || stem[endWorld] != '-')
			{
				out.worldIndex = 0;
				return out;
			}
			out.stageIndex = ParsePositiveInt(stem, endWorld + 1);
			if (out.stageIndex <= 0)
			{
				out.worldIndex = 0;
				out.stageIndex = 0;
			}
			return out;
		}

		return out;
	}

	inline Context ResolveCurrent()
	{
		SceneManager& manager = SceneManager::Instance();
		Context out = ResolveFromNameOrPath(manager.GetCurrentSceneJsonPath());
		if (out.HasWorld() || out.tutorial) return out;

		if (const SceneEntry* entry = SceneFactory::Instance().Find(manager.GetCurrentSceneId()))
		{
			out = ResolveFromNameOrPath(entry->key);
			if (out.source.empty()) out.source = entry->key;
		}
		return out;
	}

	inline std::string ProgressCsvPath(int worldIndex)
	{
		if (worldIndex <= 0) return {};
		return "Data/CSV/World" + std::to_string(worldIndex) + "_Clear.csv";
	}

	inline std::string StageKey(int stageIndex)
	{
		if (stageIndex <= 0) return {};
		return "Stage" + std::to_string(stageIndex);
	}

	// ステージセレクトは scn_StageSelect（Data/Scene/scn_StageSelect.json の水晶ドーム）1つ。
	inline std::string StageSelectSceneKey(int worldIndex)
	{
		if (worldIndex <= 0) return {};
		return std::string("scn_StageSelect");
	}

	// 旧データ互換: 以前は World ごとに scn_StageSelect2 / scn_StageSelect3 というSceneを使っていた。
	// 保存済みJSONに残っている旧キーは scn_StageSelect に読み替える。
	inline std::string NormalizeSceneKey(const std::string& key)
	{
		constexpr std::string_view kSelect = "scn_StageSelect";
		if (key.size() > kSelect.size() && key.rfind(kSelect.data(), 0) == 0 &&
			ParsePositiveInt(key, kSelect.size()) > 0)
		{
			return std::string(kSelect);
		}
		return key;
	}

	// タイトル・ステージクリア・ポーズから戻るステージセレクト（水晶ドームのカルーセル）。
	inline std::string StageSelectJsonPath(int worldIndex = 1)
	{
		if (worldIndex <= 0) return {};
		return "Data/Scene/scn_StageSelect.json";
	}

	// ステージセレクトへ戻った時に、直前に遊んだステージのドームへカーソルを合わせるための一回きりの記録。
	struct LastPlayedStage
	{
		int worldIndex = 0;
		int stageIndex = 0;
		bool pending = false;
	};

	inline LastPlayedStage& MutableLastPlayedStage()
	{
		static LastPlayedStage state;
		return state;
	}

	inline void SetLastPlayedStage(int worldIndex, int stageIndex)
	{
		MutableLastPlayedStage() = { worldIndex, stageIndex, worldIndex > 0 && stageIndex > 0 };
	}

	inline bool ConsumeLastPlayedStage(LastPlayedStage& out)
	{
		LastPlayedStage& state = MutableLastPlayedStage();
		if (!state.pending) return false;
		out = state;
		state = {};
		return true;
	}

	inline std::string WorldJsonPath(int worldIndex)
	{
		if (worldIndex <= 0) return {};
		return "Data/World/scn_World" + std::to_string(worldIndex) + ".json";
	}

	inline std::string StageJsonPath(int worldIndex, int stageIndex)
	{
		if (worldIndex <= 0 || stageIndex <= 0) return {};
		return "Data/Stage/scn_Stage" + std::to_string(worldIndex) + "-" + std::to_string(stageIndex) + ".json";
	}

	inline std::string StagePointName(int stageIndex, const std::string& prefix = "ステージポイント")
	{
		if (stageIndex <= 0) return {};
		return prefix + std::to_string(stageIndex);
	}

	inline int DetectStageCountUncached(int worldIndex, int maxStages);

	// Stage 数はファイルの有無で数えるため、毎回 std::filesystem::exists を最大 maxStages+1 回呼ぶ。
	// 1 フレームに何度も呼ばれうるので、Scene 切替までか 2 秒間は結果を使い回す
	// （エディタで Stage JSON を追加した場合も 2 秒以内に反映される）。
	inline int DetectStageCount(int worldIndex, int maxStages = 32)
	{
		if (worldIndex <= 0) return 0;
		maxStages = std::clamp(maxStages, 1, 128);

		struct CacheEntry
		{
			int worldIndex = 0;
			int maxStages = 0;
			int count = 0;
			uint64_t sceneSerial = 0;
			std::chrono::steady_clock::time_point time{};
			bool valid = false;
		};
		static CacheEntry s_cache[8];

		const uint64_t sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
		const auto now = std::chrono::steady_clock::now();
		CacheEntry& entry = s_cache[static_cast<size_t>(worldIndex) % std::size(s_cache)];
		if (entry.valid && entry.worldIndex == worldIndex && entry.maxStages == maxStages &&
			entry.sceneSerial == sceneSerial && now - entry.time < std::chrono::seconds(2))
		{
			return entry.count;
		}

		entry.count = DetectStageCountUncached(worldIndex, maxStages);
		entry.worldIndex = worldIndex;
		entry.maxStages = maxStages;
		entry.sceneSerial = sceneSerial;
		entry.time = now;
		entry.valid = true;
		return entry.count;
	}

	inline int DetectStageCountUncached(int worldIndex, int maxStages)
	{
		if (worldIndex <= 0) return 0;
		maxStages = std::clamp(maxStages, 1, 128);

		int countFromFiles = 0;
		for (int stage = 1; stage <= maxStages; ++stage)
		{
			std::error_code ec;
			const bool exists = std::filesystem::exists(StageJsonPath(worldIndex, stage), ec);
			if (ec || !exists) break;
			countFromFiles = stage;
		}
		if (countFromFiles > 0) return countFromFiles;

		auto& database = GameData::CsvDatabase::Instance();
		const std::string csv = ProgressCsvPath(worldIndex);
		int countFromCsv = 0;
		constexpr const char* kMissing = "__STAGE_PROGRESS_MISSING__";
		for (int stage = 1; stage <= maxStages; ++stage)
		{
			const std::string value = database.GetByKey(csv, "Stage", StageKey(stage), "Clear 0:1", kMissing);
			if (value == kMissing) break;
			countFromCsv = stage;
		}
		return countFromCsv;
	}

	inline State ReadState(int worldIndex, int stageIndex)
	{
		State out{};
		if (worldIndex <= 0 || stageIndex <= 0) return out;
		auto& database = GameData::CsvDatabase::Instance();
		const std::string csv = ProgressCsvPath(worldIndex);
		const std::string key = StageKey(stageIndex);
		out.cleared = database.GetBoolByKey(csv, "Stage", key, "Clear 0:1", false);
		out.firstClearPending = database.GetBoolByKey(csv, "Stage", key, "初回クリア", false);
		return out;
	}

	inline bool WriteState(int worldIndex, int stageIndex, bool cleared, bool firstClearPending)
	{
		if (worldIndex <= 0 || stageIndex <= 0) return false;
		auto& database = GameData::CsvDatabase::Instance();
		const std::string csv = ProgressCsvPath(worldIndex);
		const std::string key = StageKey(stageIndex);
		const bool clearOk = database.SetByKey(csv, "Stage", key, "Clear 0:1", cleared ? "1" : "0");
		const bool firstOk = database.SetByKey(csv, "Stage", key, "初回クリア", firstClearPending ? "1" : "0");
		const bool saved = clearOk && firstOk && database.Save(csv);
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			char info[128];
			std::snprintf(info, sizeof(info), "world=%d stage=%d clear=%d first=%d saved=%d", worldIndex, stageIndex, cleared ? 1 : 0, firstClearPending ? 1 : 0, saved ? 1 : 0);
			Debug::CpuScopeProfiler::Record("Event/StageProgress write", 1.0, info);
		}
		{
			char line[160];
			std::snprintf(line, sizeof(line), "write world=%d stage=%d clear=%d first=%d saved=%d", worldIndex, stageIndex, cleared ? 1 : 0, firstClearPending ? 1 : 0, saved ? 1 : 0);
			AppendLog(line);
		}
		return saved;
	}

	inline bool SetCleared(int worldIndex, int stageIndex, bool cleared)
	{
		const State current = ReadState(worldIndex, stageIndex);
		return WriteState(worldIndex, stageIndex, cleared, cleared ? current.firstClearPending : false);
	}

	inline bool SetFirstClearPending(int worldIndex, int stageIndex, bool pending)
	{
		const State current = ReadState(worldIndex, stageIndex);
		return WriteState(worldIndex, stageIndex, current.cleared, pending);
	}

	inline bool MarkStageCleared(const Context& context)
	{
		if (!context.IsStage()) return false;

		const State current = ReadState(context.worldIndex, context.stageIndex);
		if (current.cleared)
		{
			// 同じStage Scene内でMarkStageClearedが重複発火しても、最初の0->1で
			// 作ったfresh状態は保持する。別実行で既にClear済みならfreshにはしない。
			const FreshClearRuntimeState fresh = GetFreshClearRuntimeState();
			const bool sameFreshClear =
				fresh.active &&
				fresh.worldIndex == context.worldIndex &&
				fresh.stageIndex == context.stageIndex &&
				fresh.sceneSerial == SceneManager::Instance().GetSceneChangeSerial();
			if (!sameFreshClear) ClearFreshClearRuntimeState();
			return true;
		}

		ClearFreshClearRuntimeState();
		if (!WriteState(context.worldIndex, context.stageIndex, true, true)) return false;
		SetFreshClearRuntimeState(context.worldIndex, context.stageIndex);
		return true;
	}
}
