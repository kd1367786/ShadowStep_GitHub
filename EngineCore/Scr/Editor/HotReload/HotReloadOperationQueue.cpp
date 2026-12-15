#include "Editor/HotReload/HotReloadOperationQueue.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"

namespace HotReloadTools
{
	namespace
	{

	const char* GetHotReloadUiOperationLabel(HotReloadUiOperation op)
	{
		switch (op)
		{
		case HotReloadUiOperation::Load: return "Load";
		case HotReloadUiOperation::Reload: return "Reload";
		case HotReloadUiOperation::Unload: return "Unload";
		case HotReloadUiOperation::ApplyBuildResult: return "ApplyBuildResult";
		default: return "None";
		}
	}

	struct HotReloadUiOperationState
	{
		HotReloadUiOperation op = HotReloadUiOperation::None;
		std::wstring dllPath;
		uint64_t requestId = 0;
		uint64_t requestStartTickMs = 0;
		uint64_t lastWaitLogTickMs = 0;
		uint32_t gpuWaitRetryCount = 0;
	};

	HotReloadUiOperationState& PendingHotReloadUiOperation()
	{
		static HotReloadUiOperationState s;
		return s;
	}
	}

	bool HasPendingHotReloadUiOperation()
	{
		return PendingHotReloadUiOperation().op != HotReloadUiOperation::None;
	}
	void RequestHotReloadUiOperation(HotReloadUiOperation op, const std::wstring& dllPath)
	{
		auto& st = PendingHotReloadUiOperation();
		if (st.op != HotReloadUiOperation::None)
		{
			std::ostringstream skip;
			skip << "HotReload request ignored: already pending " << GetHotReloadUiOperationLabel(st.op);
			HotReloadMgr().AddLogLine(skip.str());
			return;
		}

		st.op = op;
		st.dllPath = dllPath;
		st.requestId++;
		st.requestStartTickMs = static_cast<uint64_t>(::GetTickCount64());
		st.lastWaitLogTickMs = 0;
		st.gpuWaitRetryCount = 0;
		std::ostringstream oss;
		oss << "HotReload request queued: " << GetHotReloadUiOperationLabel(op);
		HotReloadMgr().AddLogLine(oss.str());
	}
	bool IsHotReloadGpuIdleForSceneMutation(std::string& outReason)
	{
		auto& dev = Dx12Device::Instance();
		const UINT64 lastFrameFence = dev.GetLastSignaledFenceValue();
		const UINT64 completedFrameFence = dev.GetCompletedFenceValue();
		if (completedFrameFence < lastFrameFence)
		{
			std::ostringstream oss;
			oss << "GPU frame fence is still in flight: completed=" << completedFrameFence << " last=" << lastFrameFence;
			outReason = oss.str();
			return false;
		}

		const UINT64 lastUploadFence = dev.GetLastSignaledUploadFenceValue();
		const UINT64 completedUploadFence = dev.GetCompletedUploadFenceValue();
		if (completedUploadFence < lastUploadFence)
		{
			std::ostringstream oss;
			oss << "GPU upload fence is still in flight: completed=" << completedUploadFence << " last=" << lastUploadFence;
			outReason = oss.str();
			return false;
		}

		if (dev.IsUploadBatchActive())
		{
			outReason = "upload batch is active";
			return false;
		}

		outReason.clear();
		return true;
	}
	namespace
	{


	bool DrainHotReloadGpuForSceneMutation(std::string& outReason)
	{
		if (IsHotReloadGpuIdleForSceneMutation(outReason))
			return true;

		auto& dev = Dx12Device::Instance();
		const uint64_t drainStart = static_cast<uint64_t>(::GetTickCount64());
		for (int guard = 0; guard < 8 && dev.IsUploadBatchActive(); ++guard)
		{
			const UINT64 uploadFence = dev.EndUploadBatch();
			if (uploadFence != 0)
			{
				while (dev.GetCompletedUploadFenceValue() < uploadFence)
				{
					if (static_cast<uint64_t>(::GetTickCount64()) - drainStart > 1500ull)
					{
						outReason = "upload batch timeout";
						return false;
					}
					::Sleep(1);
				}
			}
		}

		if (dev.GetUploadCmdListIfOpen())
		{
			const UINT64 uploadFence = dev.EndUploadCommands();
			if (uploadFence != 0)
			{
				while (dev.GetCompletedUploadFenceValue() < uploadFence)
				{
					if (static_cast<uint64_t>(::GetTickCount64()) - drainStart > 1500ull)
					{
						outReason = "upload command timeout";
						return false;
					}
					::Sleep(1);
				}
			}
		}

		const UINT64 frameLastBefore = dev.GetLastSignaledFenceValue();
		if (dev.GetCompletedFenceValue() < frameLastBefore)
		{
			// 反映ボタンを押した時だけ、ここで最大1.5秒だけGPUを排水する。
			// BeginFrame前のRuntimeUpdateでだけ待つため、DrawUI内で待つより安全。
			if (!dev.WaitForGpu(1500))
			{
				std::ostringstream oss;
				oss << "GPU frame fence timeout: completed=" << dev.GetCompletedFenceValue()
					<< " last=" << frameLastBefore;
				outReason = oss.str();
				return false;
			}
		}

		const UINT64 uploadLast = dev.GetLastSignaledUploadFenceValue();
		if (dev.GetCompletedUploadFenceValue() < uploadLast)
		{
			const uint64_t start = static_cast<uint64_t>(::GetTickCount64());
			while (dev.GetCompletedUploadFenceValue() < uploadLast)
			{
				if (static_cast<uint64_t>(::GetTickCount64()) - start > 1500ull)
				{
					std::ostringstream oss;
					oss << "GPU upload fence timeout: completed=" << dev.GetCompletedUploadFenceValue()
						<< " last=" << uploadLast;
					outReason = oss.str();
					return false;
				}
				::Sleep(1);
			}
		}

		return IsHotReloadGpuIdleForSceneMutation(outReason);
	}

	void CancelPendingHotReloadUiOperation(const std::string& reason)
	{
		auto& st = PendingHotReloadUiOperation();
		if (st.op == HotReloadUiOperation::None)
			return;
		HotReloadMgr().AddLogLine(std::string("HotReload request canceled: ") + reason);
		st.op = HotReloadUiOperation::None;
		st.dllPath.clear();
		st.requestStartTickMs = 0;
		st.lastWaitLogTickMs = 0;
		st.gpuWaitRetryCount = 0;
	}
	}

	bool ProcessPendingHotReloadUiOperation(BaseScene* scene)
	{
		auto& st = PendingHotReloadUiOperation();
		if (st.op == HotReloadUiOperation::None)
			return false;

		auto& task = PluginBuildTask();
		auto& hr = HotReloadMgr();
		if (task.running.load(std::memory_order_relaxed))
		{
			const uint64_t now = static_cast<uint64_t>(::GetTickCount64());
			if (now - st.lastWaitLogTickMs > 1000ull)
			{
				hr.AddLogLine("HotReload request wait: build task is still running");
				st.lastWaitLogTickMs = now;
			}
			return true;
		}

		if (SceneManager::Instance().IsSwitching())
		{
			const uint64_t now = static_cast<uint64_t>(::GetTickCount64());
			if (now - st.lastWaitLogTickMs > 1000ull)
			{
				hr.AddLogLine("HotReload request wait: scene switching is still running");
				st.lastWaitLogTickMs = now;
			}
			return true;
		}

		std::string waitReason;
		if (!DrainHotReloadGpuForSceneMutation(waitReason))
		{
			const uint64_t now = static_cast<uint64_t>(::GetTickCount64());
			++st.gpuWaitRetryCount;
			if (now - st.lastWaitLogTickMs > 1000ull)
			{
				std::ostringstream wait;
				wait << "HotReload request wait: " << waitReason
					 << " (retry=" << st.gpuWaitRetryCount << ")";
				hr.AddLogLine(wait.str());
				st.lastWaitLogTickMs = now;
			}

			// 以前はここで永遠に待ち続けるため、UI上は「再読込で固まった」状態になっていた。
			// GPU/Uploadが一定時間抜けない場合は、処理をキャンセルしてゲームループを戻す。
			if (st.requestStartTickMs != 0 && now - st.requestStartTickMs > 8000ull)
			{
				CancelPendingHotReloadUiOperation(waitReason.empty() ? std::string("GPU wait timeout") : waitReason);
			}
			return true;
		}

		const HotReloadUiOperation op = st.op;
		const std::wstring dllPath = st.dllPath;
		st.op = HotReloadUiOperation::None;
		st.dllPath.clear();
		st.requestStartTickMs = 0;
		st.lastWaitLogTickMs = 0;
		st.gpuWaitRetryCount = 0;

		// SceneManager 側で切り替わっている可能性があるため、実行直前に取り直す。
		scene = SceneManager::Instance().GetCurrentScene();
		std::ostringstream oss;
		oss << "HotReload request execute: " << GetHotReloadUiOperationLabel(op);
		hr.AddLogLine(oss.str());

		switch (op)
		{
		case HotReloadUiOperation::Load:
			if (!dllPath.empty()) hr.Load(dllPath, scene);
			else hr.AddLogLine("HotReload Load skipped: dll path is empty");
			break;
		case HotReloadUiOperation::Reload:
			hr.Reload(scene);
			break;
		case HotReloadUiOperation::Unload:
			hr.Unload(scene);
			break;
		case HotReloadUiOperation::ApplyBuildResult:
			if (hr.IsLoaded())
			{
				hr.Reload(scene);
			}
			else if (!dllPath.empty())
			{
				hr.Load(dllPath, scene);
			}
			else
			{
				hr.AddLogLine("HotReload ApplyBuildResult skipped: dll path is empty");
			}
			break;
		default:
			break;
		}
		return true;
	}
}
